/* Multi-thread TLS 4-slot reclaim & Darwin unified-cache stress test for MACOS_ARM64. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

static const char kWorkload[] = "(() => {\n"
                                "  const arr = [1, 2, 3, 4, 5, 6, 7, 8];\n"
                                "  const reTest = /^[a-z0-9_]+$/i;\n"
                                "  const reRep = /foo/g;\n"
                                "  const obj = { a: 1, b: 2, c: 3, d: 4 };\n"
                                "  const dt = new Date(1700000000000);\n"
                                "  let acc = 0;\n"
                                "  for (let i = 0; i < 64; i++) {\n"
                                "    acc += arr.slice(1, 5).length;\n"
                                "    for (const x of arr) acc += x;\n"
                                "    if (reTest.test('abc_123')) acc += 1;\n"
                                "    acc += 'foo bar foo'.replace(reRep, 'baz').length;\n"
                                "    for (const k in obj) acc += obj[k];\n"
                                "    if ('c' in obj) acc += 1;\n"
                                "    acc += dt.getUTCFullYear() + dt.getUTCMonth();\n"
                                "    acc += JSON.stringify({ id: i, ok: true }).length;\n"
                                "  }\n"
                                "  return acc;\n"
                                "})()";

typedef struct WorkerArg {
    int id;
    int ok;
    int64_t val;
} WorkerArg;

static void *worker_main(void *arg)
{
    WorkerArg *wa = (WorkerArg *)arg;
    wa->ok = 0;
    wa->val = 0;

    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return NULL;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return NULL;
    }

    JSValue rv = JS_Eval(ctx, kWorkload, strlen(kWorkload), "<tls_mt>", JS_EVAL_TYPE_GLOBAL);
    int64_t out = 0;
    if (!JS_IsException(rv) && JS_ToInt64(ctx, &out, rv) == 0) {
        wa->val = out;
        wa->ok = 1;
    }
    JS_FreeValue(ctx, rv);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return NULL;
}

int main(void)
{
    WorkerArg ref = {0, 0, 0};
    worker_main(&ref);
    if (!ref.ok || ref.val <= 0) {
        fprintf(stderr, "MACOS_ARM64_TLS_MT_FAIL: main thread eval failed\n");
        return 1;
    }

    /* Phase 1: 12 sequential threads (> 4 TSD slots) to exercise slot retirement & reuse. */
    for (int i = 0; i < 12; i++) {
        WorkerArg wa = {i + 1, 0, 0};
        pthread_t th;
        if (pthread_create(&th, NULL, worker_main, &wa) != 0) {
            fprintf(stderr, "MACOS_ARM64_TLS_MT_FAIL: pthread_create seq %d\n", i);
            return 1;
        }
        if (pthread_join(th, NULL) != 0 || !wa.ok || wa.val != ref.val) {
            fprintf(stderr, "MACOS_ARM64_TLS_MT_FAIL: seq %d ok=%d val=%lld exp=%lld\n", i, wa.ok,
                    (long long)wa.val, (long long)ref.val);
            return 1;
        }
    }

    /* Phase 2: 8 concurrent threads (> 4 TSD slots simultaneously) to verify contention + fallback. */
    pthread_t ths[8];
    WorkerArg args[8];
    for (int i = 0; i < 8; i++) {
        args[i].id = 100 + i;
        args[i].ok = 0;
        args[i].val = 0;
        if (pthread_create(&ths[i], NULL, worker_main, &args[i]) != 0) {
            fprintf(stderr, "MACOS_ARM64_TLS_MT_FAIL: pthread_create par %d\n", i);
            return 1;
        }
    }
    for (int i = 0; i < 8; i++) {
        if (pthread_join(ths[i], NULL) != 0 || !args[i].ok || args[i].val != ref.val) {
            fprintf(stderr, "MACOS_ARM64_TLS_MT_FAIL: par %d ok=%d val=%lld exp=%lld\n", i,
                    args[i].ok, (long long)args[i].val, (long long)ref.val);
            return 1;
        }
    }

    /* Phase 3: Re-verify main thread after 20 worker threads exited. */
    WorkerArg post = {999, 0, 0};
    worker_main(&post);
    if (!post.ok || post.val != ref.val) {
        fprintf(stderr, "MACOS_ARM64_TLS_MT_FAIL: post-main ok=%d val=%lld exp=%lld\n", post.ok,
                (long long)post.val, (long long)ref.val);
        return 1;
    }

    printf("MACOS_ARM64_TLS_MT_OK ref=%lld seq=12 par=8\n", (long long)ref.val);
    return 0;
}
