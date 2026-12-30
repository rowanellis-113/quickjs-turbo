/* Multi-threaded isolated JSRuntime concurrency stress test for QuickJS-Turbo.
 * Spawns N OS threads each owning an independent JSRuntime and tracking allocator,
 * concurrently running hot loops, classes/#private, JSON/Date, RegExp, GC, and IC purge.
 * Designed for both Release and ThreadSanitizer (TSan) runs. MIT. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#elif !defined(__wasi__)
#include <pthread.h>
#endif

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "../native_oom_allocator.h"
#include "stability_check.h"

static const char kSharedRoSource[] = "function sharedLazy(n) {\n"
                                      "  function inner(k) { return (k * 3 + 7) | 0; }\n"
                                      "  return inner(n);\n"
                                      "}\n"
                                      "sharedLazy(11);\n";

typedef struct {
    int tid;
    int rounds;
    const uint8_t *shared_qbc;
    size_t shared_qbc_len;
    uint32_t shared_entry_id;
    uint64_t checksum;
    int ok;
} WorkerArg;

static void run_worker(WorkerArg *w)
{
    Allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    STAB_CHECK(rt != NULL);
    if ((w->tid & 1) == 0) {
        QJSTurboOptions topts;
        QJS_TurboOptionsInit(&topts);
        topts.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        STAB_CHECK(JS_SetRuntimeTurboOptions(rt, &topts) == 0);
    }
    QJS_SetImmutableSource(rt, kSharedRoSource, sizeof(kSharedRoSource) - 1);
    JSContext *ctx = JS_NewContext(rt);
    STAB_CHECK(ctx != NULL);

    static const char worker_src[] =
        "'use strict';\n"
        "class Counter { #x = 0; add(v) { this.#x += v; return this.#x; } }\n"
        "function work(seed, iter) {\n"
        "  const c = new Counter();\n"
        "  let acc = 0;\n"
        "  const arr = [1, 2, 3, 4, 5, 6, 7, 8];\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    const v = c.add((i + seed + iter) & 15);\n"
        "    acc = (acc + v + arr[i & 7]) | 0;\n"
        "  }\n"
        "  const d = new Date(1700000000000 + iter * 1000);\n"
        "  const j = JSON.stringify({ seed, iter, acc, d });\n"
        "  const m = /\"acc\":(-?\\d+)/.exec(j);\n"
        "  if (!m || Number(m[1]) !== acc) throw new Error('mt mismatch');\n"
        "  return acc;\n"
        "}\n";

    JSValue init = JS_Eval(ctx, worker_src, sizeof(worker_src) - 1, "mt.js", JS_EVAL_TYPE_GLOBAL);
    STAB_CHECK(!JS_IsException(init));
    JS_FreeValue(ctx, init);

    uint64_t sum = 0;
    for (int r = 0; r < w->rounds; ++r) {
        char call[64];
        snprintf(call, sizeof(call), "work(%d, %d);", w->tid, r);
        JSValue v = JS_Eval(ctx, call, strlen(call), "mt_step.js", JS_EVAL_TYPE_GLOBAL);
        STAB_CHECK(!JS_IsException(v));
        int32_t out = 0;
        STAB_CHECK(JS_ToInt32(ctx, &out, v) == 0);
        JS_FreeValue(ctx, v);
        sum = (sum * 1315423911ULL) ^ (uint64_t)(uint32_t)out;

        if ((r % 16) == 15) {
            JS_RunGC(rt);
            (void)JS_PurgePropertyIC(rt);
        }

        /* Concurrently exercise shared read-only QBC v2 + QJS_SetImmutableSource + atomic defaults. */
        if (w->shared_qbc && (r % 8) == 0) {
            JSValue loaded =
                QJS_ReadLazyBytecode(ctx, w->shared_qbc, w->shared_qbc_len, NULL, NULL, 0);
            STAB_CHECK(!JS_IsException(loaded));
            QJSLazyImage *img = QJS_RetainLazyImage(ctx, loaded);
            if (img) {
                JSValue cl = QJS_NewLazyClosure(ctx, img, w->shared_entry_id);
                STAB_CHECK(!JS_IsException(cl));
                JSValue s = JS_ToString(ctx, cl);
                STAB_CHECK(!JS_IsException(s));
                JS_FreeValue(ctx, s);
                JSValue r2 = JS_Call(ctx, cl, JS_UNDEFINED, 0, NULL);
                STAB_CHECK(!JS_IsException(r2));
                int32_t v2 = 0;
                STAB_CHECK(JS_ToInt32(ctx, &v2, r2) == 0 && v2 == 42);
                JS_FreeValue(ctx, r2);
                JS_FreeValue(ctx, cl);
                QJS_ReleaseLazyImage(rt, img);
            }
            JSValue r1 = JS_EvalFunction(ctx, loaded);
            STAB_CHECK(!JS_IsException(r1));
            int32_t v1 = 0;
            STAB_CHECK(JS_ToInt32(ctx, &v1, r1) == 0 && v1 == 40);
            JS_FreeValue(ctx, r1);
            sum ^= (uint64_t)(uint32_t)v1;

            QJSTurboOptions cur_def;
            QJS_TurboOptionsInit(&cur_def);
            QJS_GetTurboDefaults(&cur_def);
            STAB_CHECK(QJS_SetTurboDefaults(&cur_def) == 0);
            QJSTurboInfo proc_info;
            memset(&proc_info, 0, sizeof(proc_info));
            proc_info.struct_size = sizeof(proc_info);
            STAB_CHECK(QJS_GetTurboInfo(NULL, &proc_info) == 0);
        }
    }

    QJSTurboInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    STAB_CHECK(QJS_GetTurboInfo(rt, &info) == 0);

    JS_FreeContext(ctx);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeRuntime(rt);

    STAB_CHECK(alloc.live == 0);
    STAB_CHECK(alloc.bytes == 0);
    w->checksum = sum;
    w->ok = 1;
}

#if defined(_WIN32)
static unsigned __stdcall win_thread_entry(void *arg)
{
    run_worker((WorkerArg *)arg);
    return 0;
}
#elif !defined(__wasi__)
static void *posix_thread_entry(void *arg)
{
    run_worker((WorkerArg *)arg);
    return NULL;
}
#endif

#if !defined(__wasi__)
typedef struct {
    JSRuntime *rt;
    JSContext *ctx;
    QJSLazyImage *img;
    uint32_t entry_id;
    int ok;
} MigrateArg;

static void run_migrate_consumer(MigrateArg *m)
{
    JS_UpdateStackTop(m->rt);
    static const char call_src[] =
        "let acc = 0; for (let i = 0; i < 30; i++) acc += migHot(i); acc;";
    JSValue rv = JS_Eval(m->ctx, call_src, sizeof(call_src) - 1, "mig_b.js", JS_EVAL_TYPE_GLOBAL);
    STAB_CHECK(!JS_IsException(rv));
    int32_t got = 0;
    STAB_CHECK(JS_ToInt32(m->ctx, &got, rv) == 0 && got == 2070);
    JS_FreeValue(m->ctx, rv);

    if (m->img) {
        JSValue cl = QJS_NewLazyClosure(m->ctx, m->img, m->entry_id);
        STAB_CHECK(!JS_IsException(cl));
        JSValue cr = JS_Call(m->ctx, cl, JS_UNDEFINED, 0, NULL);
        STAB_CHECK(!JS_IsException(cr));
        int32_t cv = 0;
        STAB_CHECK(JS_ToInt32(m->ctx, &cv, cr) == 0 && cv == 42);
        JS_FreeValue(m->ctx, cr);
        JS_FreeValue(m->ctx, cl);
        QJS_ReleaseLazyImage(m->rt, m->img);
        m->img = NULL;
    }
    JS_RunGC(m->rt);
    m->ok = 1;
}

#if defined(_WIN32)
static unsigned __stdcall win_migrate_entry(void *arg)
{
    run_migrate_consumer((MigrateArg *)arg);
    return 0;
}
#else
static void *posix_migrate_entry(void *arg)
{
    run_migrate_consumer((MigrateArg *)arg);
    return NULL;
}
#endif

static void run_cross_thread_migration_test(const uint8_t *shared_qbc, size_t shared_qbc_len,
                                            uint32_t shared_entry_id)
{
    Allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    STAB_CHECK(rt != NULL);
    QJS_SetImmutableSource(rt, kSharedRoSource, sizeof(kSharedRoSource) - 1);
    JSContext *ctx = JS_NewContext(rt);
    STAB_CHECK(ctx != NULL);

    static const char warm_src[] = "const __mre = /v=(\\d+)/;\n"
                                   "function migHot(x) {\n"
                                   "  const m = __mre.exec('v=' + x);\n"
                                   "  return (m ? Number(m[1]) : 0) * 4 + 11;\n"
                                   "}\n"
                                   "let w = 0; for (let i = 0; i < 40; i++) w += migHot(i); w;\n";
    JSValue wv = JS_Eval(ctx, warm_src, sizeof(warm_src) - 1, "mig_a.js", JS_EVAL_TYPE_GLOBAL);
    STAB_CHECK(!JS_IsException(wv));
    JS_FreeValue(ctx, wv);

    QJSLazyImage *img = NULL;
    if (shared_qbc && shared_qbc_len > 0) {
        JSValue loaded = QJS_ReadLazyBytecode(ctx, shared_qbc, shared_qbc_len, NULL, NULL, 0);
        STAB_CHECK(!JS_IsException(loaded));
        img = QJS_RetainLazyImage(ctx, loaded);
        JS_FreeValue(ctx, loaded);
    }

    MigrateArg marg;
    marg.rt = rt;
    marg.ctx = ctx;
    marg.img = img;
    marg.entry_id = shared_entry_id;
    marg.ok = 0;
#if defined(_WIN32)
    HANDLE th = (HANDLE)_beginthreadex(NULL, 0, win_migrate_entry, &marg, 0, NULL);
    STAB_CHECK(th != NULL);
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
#else
    pthread_t th;
    STAB_CHECK(pthread_create(&th, NULL, posix_migrate_entry, &marg) == 0);
    STAB_CHECK(pthread_join(th, NULL) == 0);
#endif
    STAB_CHECK(marg.ok == 1);
    JS_UpdateStackTop(rt);
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeRuntime(rt);
    STAB_CHECK(alloc.live == 0);
    STAB_CHECK(alloc.bytes == 0);
}
#endif

int main(int argc, char **argv)
{
    int threads = 4;
    int rounds = 40;
    for (int i = 1; i < argc - 1; ++i) {
        if (strcmp(argv[i], "--threads") == 0 && atoi(argv[i + 1]) > 0)
            threads = atoi(argv[i + 1]);
        else if (strcmp(argv[i], "--rounds") == 0 && atoi(argv[i + 1]) > 0)
            rounds = atoi(argv[i + 1]);
    }
    if (threads > 16)
        threads = 16;

#if defined(__wasi__)
    threads = 1;
#endif

    /* Pre-compile one shared read-only QBC v2 multi-entry buffer shared by all worker threads. */
    uint8_t *shared_qbc = NULL;
    size_t shared_qbc_len = 0;
    uint32_t shared_entry_id = 0;
    {
        static const char entry_b[] = "function entryB() { return 42; } entryB();";
        JSRuntime *crt = JS_NewRuntime();
        STAB_CHECK(crt != NULL);
        QJS_SetImmutableSource(crt, kSharedRoSource, sizeof(kSharedRoSource) - 1);
        JSContext *cctx = JS_NewContext(crt);
        STAB_CHECK(cctx != NULL);
        JSValue fa = JS_Eval(cctx, kSharedRoSource, sizeof(kSharedRoSource) - 1, "shared_a.js",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        JSValue fb = JS_Eval(cctx, entry_b, sizeof(entry_b) - 1, "shared_b.js",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        STAB_CHECK(!JS_IsException(fa) && !JS_IsException(fb));
        JSValueConst entries[2] = {fa, fb};
        uint32_t ids[2] = {0u, 0u};
        uint8_t *raw = QJS_WriteLazyBytecodeEntries(cctx, &shared_qbc_len, 2u, entries, ids,
                                                    JS_WRITE_OBJ_SOURCE_OFFSETS);
        STAB_CHECK(raw != NULL && shared_qbc_len > 0u);
        shared_qbc = (uint8_t *)malloc(shared_qbc_len);
        STAB_CHECK(shared_qbc != NULL);
        memcpy(shared_qbc, raw, shared_qbc_len);
        shared_entry_id = ids[1];
        js_free(cctx, raw);
        JS_FreeValue(cctx, fb);
        JS_FreeValue(cctx, fa);
        JS_FreeContext(cctx);
        JS_FreeRuntime(crt);
    }

    WorkerArg args[16];
    memset(args, 0, sizeof(args));
    for (int i = 0; i < threads; ++i) {
        args[i].tid = i + 1;
        args[i].rounds = rounds;
        args[i].shared_qbc = shared_qbc;
        args[i].shared_qbc_len = shared_qbc_len;
        args[i].shared_entry_id = shared_entry_id;
    }

#if defined(_WIN32)
    HANDLE handles[16];
    for (int i = 0; i < threads; ++i) {
        handles[i] = (HANDLE)_beginthreadex(NULL, 0, win_thread_entry, &args[i], 0, NULL);
        STAB_CHECK(handles[i] != NULL);
    }
    WaitForMultipleObjects((DWORD)threads, handles, TRUE, INFINITE);
    for (int i = 0; i < threads; ++i)
        CloseHandle(handles[i]);
#elif !defined(__wasi__)
    pthread_t tids[16];
    for (int i = 0; i < threads; ++i)
        STAB_CHECK(pthread_create(&tids[i], NULL, posix_thread_entry, &args[i]) == 0);
    for (int i = 0; i < threads; ++i)
        STAB_CHECK(pthread_join(tids[i], NULL) == 0);
#else
    run_worker(&args[0]);
#endif

    uint64_t combined = 0;
    for (int i = 0; i < threads; ++i) {
        STAB_CHECK(args[i].ok == 1);
        combined ^= args[i].checksum;
    }

#if !defined(__wasi__)
    run_cross_thread_migration_test(shared_qbc, shared_qbc_len, shared_entry_id);
#endif

    free(shared_qbc);
    printf("STABILITY_MT_RUNTIME_OK threads=%d rounds=%d checksum=%016llx live=0 bytes=0\n",
           threads, rounds, (unsigned long long)combined);
    return 0;
}
