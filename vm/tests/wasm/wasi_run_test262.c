/* WASI wrapper for pinned upstream run-test262.c (zero modifications to upstream files).
 * Upstream cutils.h sets JS_HAVE_THREADS=0 under __wasi__, omitting js_thread_t/js_mutex_t/
 * js_cond_t and USE_WORKER SAB allocator hooks. Provide single-threaded stubs for wasi-sdk-p1
 * (-t 1) (or forward to WASI pthreads if _REENTRANT is enabled) plus WASI SAB allocator hooks,
 * extra exclude list support, and optional WASM-JIT Layer-1/Layer-2 telemetry. MIT. */
#if defined(__wasi__)
/* Pre-include standard & QuickJS headers BEFORE setting __TINYC__ so only run-test262.c's
 * CC_IS_TCC check (line 54) sees __TINYC__=1, cleanly skipping Atomics=!tcc & Atomics.pause=!tcc
 * since upstream quickjs.c omits CONFIG_ATOMICS under __wasi__. */
#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "cutils.h"
#include "list.h"
#include "quickjs-c-atomics.h"
#include "quickjs-libc.h"
#include "quickjs.h"
#include "src/wasm/wasi-jit-bridge.h"

/* Clamp QuickJS C-stack limit below Wasmtime/V8's 512 KB host Wasm call stack
 * so deep recursion tests throw clean JS RangeError instead of trapping Wasm. */
static inline JSRuntime *qjs_wasi_t262_new_runtime(void)
{
    JSRuntime *rt = JS_NewRuntime();
    if (rt)
        JS_SetMaxStackSize(rt, 192u * 1024u);
    return rt;
}
#define JS_NewRuntime() qjs_wasi_t262_new_runtime()

#if defined(_REENTRANT)
#include <pthread.h>

typedef pthread_mutex_t js_mutex_t;
typedef pthread_cond_t js_cond_t;
typedef pthread_t js_thread_t;

static inline void js_mutex_init(js_mutex_t *m)
{
    pthread_mutex_init(m, NULL);
}

static inline void js_mutex_destroy(js_mutex_t *m)
{
    pthread_mutex_destroy(m);
}

static inline void js_mutex_lock(js_mutex_t *m)
{
    pthread_mutex_lock(m);
}

static inline void js_mutex_unlock(js_mutex_t *m)
{
    pthread_mutex_unlock(m);
}

static inline void js_cond_init(js_cond_t *c)
{
    pthread_cond_init(c, NULL);
}

static inline void js_cond_destroy(js_cond_t *c)
{
    pthread_cond_destroy(c);
}

static inline void js_cond_signal(js_cond_t *c)
{
    pthread_cond_signal(c);
}

static inline void js_cond_broadcast(js_cond_t *c)
{
    pthread_cond_broadcast(c);
}

static inline void js_cond_wait(js_cond_t *c, js_mutex_t *m)
{
    pthread_cond_wait(c, m);
}

static inline int js_cond_timedwait(js_cond_t *c, js_mutex_t *m, uint64_t timeout_ns)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(timeout_ns / 1000000000ULL);
    ts.tv_nsec += (long)(timeout_ns % 1000000000ULL);
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    return pthread_cond_timedwait(c, m, &ts) == 0 ? 0 : -1;
}

typedef struct {
    void (*start)(void *);
    void *arg;
} WasiThreadTrampoline;

static void *wasi_thread_entry(void *raw)
{
    WasiThreadTrampoline *t = (WasiThreadTrampoline *)raw;
    void (*fn)(void *) = t->start;
    void *arg = t->arg;
    free(t);
    fn(arg);
    return NULL;
}

static inline int js_thread_create(js_thread_t *thrd, void (*start)(void *), void *arg, int flags)
{
    pthread_attr_t attr;
    WasiThreadTrampoline *t = (WasiThreadTrampoline *)malloc(sizeof(*t));
    if (!t)
        return -1;
    t->start = start;
    t->arg = arg;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1024u * 1024u);
    if (flags & 1)
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(thrd, &attr, wasi_thread_entry, t);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(t);
        return -1;
    }
    return 0;
}

static inline int js_thread_join(js_thread_t thrd)
{
    return pthread_join(thrd, NULL) == 0 ? 0 : -1;
}
#else
#ifdef sysconf
#undef sysconf
#endif
#define sysconf(name_) (1L)

typedef int js_mutex_t;
typedef int js_cond_t;
typedef int js_thread_t;

enum {
    JS_THREAD_CREATE_DETACHED = 1,
};

static inline void js_mutex_init(js_mutex_t *m)
{
    *m = 0;
}

static inline void js_mutex_destroy(js_mutex_t *m)
{
    (void)m;
}

static inline void js_mutex_lock(js_mutex_t *m)
{
    (void)m;
}

static inline void js_mutex_unlock(js_mutex_t *m)
{
    (void)m;
}

static inline void js_cond_init(js_cond_t *c)
{
    *c = 0;
}

static inline void js_cond_destroy(js_cond_t *c)
{
    (void)c;
}

static inline void js_cond_signal(js_cond_t *c)
{
    (void)c;
}

static inline void js_cond_broadcast(js_cond_t *c)
{
    (void)c;
}

static inline void js_cond_wait(js_cond_t *c, js_mutex_t *m)
{
    (void)c;
    (void)m;
}

static inline int js_cond_timedwait(js_cond_t *c, js_mutex_t *m, uint64_t timeout_ns)
{
    (void)c;
    (void)m;
    (void)timeout_ns;
    return -1;
}

static inline int js_thread_create(js_thread_t *thrd, void (*start)(void *), void *arg, int flags)
{
    (void)flags;
    if (thrd)
        *thrd = 0;
    /* In single-threaded WASI (-t 1), run_test_dir_list passes small integer worker index
     * (uintptr_t)i (< 32); execute it synchronously while skipping async agent pointers. */
    if (start && (uintptr_t)arg < 32u) {
        start(arg);
        return 0;
    }
    return -1;
}

static inline int js_thread_join(js_thread_t thrd)
{
    (void)thrd;
    return 0;
}
#endif

typedef struct {
    int ref_count;
    uint64_t buf[0];
} WasiSABHeader;

static void *wasi_sab_alloc(void *opaque, size_t size)
{
    WasiSABHeader *sab;
    (void)opaque;
    if (size > SIZE_MAX - sizeof(WasiSABHeader))
        return NULL;
    sab = (WasiSABHeader *)malloc(sizeof(WasiSABHeader) + size);
    if (!sab)
        return NULL;
    sab->ref_count = 1;
    return sab->buf;
}

static void wasi_sab_free(void *opaque, void *ptr)
{
    WasiSABHeader *sab;
    int ref_count;
    (void)opaque;
    sab = (WasiSABHeader *)((uint8_t *)ptr - sizeof(WasiSABHeader));
#if defined(_REENTRANT)
    ref_count = (int)atomic_fetch_add((_Atomic uint32_t *)&sab->ref_count, (uint32_t)-1) - 1;
#else
    ref_count = --sab->ref_count;
#endif
    assert(ref_count >= 0);
    if (ref_count == 0)
        free(sab);
}

static void wasi_sab_dup(void *opaque, void *ptr)
{
    WasiSABHeader *sab;
    (void)opaque;
    sab = (WasiSABHeader *)((uint8_t *)ptr - sizeof(WasiSABHeader));
#if defined(_REENTRANT)
    atomic_fetch_add((_Atomic uint32_t *)&sab->ref_count, 1u);
#else
    sab->ref_count++;
#endif
}

static inline void wasi_std_init_handlers(JSRuntime *rt)
{
    JSSharedArrayBufferFunctions sf;
    js_std_init_handlers(rt);
    memset(&sf, 0, sizeof(sf));
    sf.sab_alloc = wasi_sab_alloc;
    sf.sab_free = wasi_sab_free;
    sf.sab_dup = wasi_sab_dup;
    JS_SetSharedArrayBufferFunctions(rt, &sf);
}
#define js_std_init_handlers wasi_std_init_handlers

#ifndef __TINYC__
#define __TINYC__ 1
#endif
#endif

#define main qjs_upstream_test262_main
#include "run-test262.c"
#undef main

int main(int argc, char **argv)
{
    const char *extra_excl = getenv("QJS_WASI_EXTRA_EXCLUDE");
    if (extra_excl && *extra_excl) {
        FILE *f = fopen(extra_excl, "r");
        if (!f) {
            perror_exit(1, extra_excl);
        }
        char buf[1024];
        while (fgets(buf, sizeof(buf), f) != NULL) {
            char *p = str_strip(buf);
            if (*p == '#' || *p == ';' || *p == '[' || *p == '\0')
                continue;
            namelist_add(&exclude_list, NULL, p);
        }
        fclose(f);
    }

    int rc = qjs_upstream_test262_main(argc, argv);

#if defined(__wasm32__) && defined(QJS_WASM_JIT) && QJS_WASM_JIT
    if (getenv("QJS_WASI_PRINT_JIT_STATS")) {
        uint32_t st[QJS_WJIT_STAT_COUNT] = {0};
        QJS_WasmJitGetStats(st);
        fprintf(stderr,
                "WJIT_STATS: layer=%u l1_comp=%u l2_comp=%u declined=%u "
                "l1_ent=%u l2_ent=%u osr=%u deopts=%u\n",
                st[QJS_WJIT_STAT_ACTIVE_LAYER], st[QJS_WJIT_STAT_L1_COMPILED],
                st[QJS_WJIT_STAT_L2_COMPILED], st[QJS_WJIT_STAT_DECLINED],
                st[QJS_WJIT_STAT_L1_ENTRIES], st[QJS_WJIT_STAT_L2_ENTRIES],
                st[QJS_WJIT_STAT_OSR_ENTRIES], st[QJS_WJIT_STAT_DEOPTS]);
    }
#endif
    return rc;
}
