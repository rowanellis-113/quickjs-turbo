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

typedef struct {
    int tid;
    int rounds;
    uint64_t checksum;
    int ok;
} WorkerArg;

static void run_worker(WorkerArg *w)
{
    Allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    STAB_CHECK(rt != NULL);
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

    WorkerArg args[16];
    memset(args, 0, sizeof(args));
    for (int i = 0; i < threads; ++i) {
        args[i].tid = i + 1;
        args[i].rounds = rounds;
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

    printf("STABILITY_MT_RUNTIME_OK threads=%d rounds=%d checksum=%016llx live=0 bytes=0\n",
           threads, rounds, (unsigned long long)combined);
    return 0;
}
