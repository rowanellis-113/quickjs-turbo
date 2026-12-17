/* WASI wrapper for pinned upstream run-test262.c (zero modifications to upstream files).
 * Upstream cutils.h sets JS_HAVE_THREADS=0 under __wasi__, omitting js_thread_t/js_mutex_t/
 * js_cond_t. When built with WASI threads (-pthread / wasi-sdk-pthread.cmake, _REENTRANT),
 * forward to real WASI pthreads; otherwise provide single-threaded stubs so -t 1 compiles. MIT. */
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
typedef int js_mutex_t;
typedef int js_cond_t;
typedef int js_thread_t;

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
    if (start && (uintptr_t)arg < 32u)
        start(arg);
    return 0;
}

static inline int js_thread_join(js_thread_t thrd)
{
    (void)thrd;
    return 0;
}
#endif
#ifndef __TINYC__
#define __TINYC__ 1
#endif
#endif

#include "run-test262.c"
