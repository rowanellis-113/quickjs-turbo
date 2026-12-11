/* Per-JSRuntime lazy heap-backed fast caches (replaces large static TLS tables). */
#ifndef QJS_COMMON_INTERNAL_RT_FAST_CACHE_H
#define QJS_COMMON_INTERNAL_RT_FAST_CACHE_H

#include <stddef.h>

enum QjsRtFastCacheSlot {
    QJS_RT_FAST_CACHE_CTOR = 0u,
    QJS_RT_FAST_CACHE_STR_KEY = 1u,
    QJS_RT_FAST_CACHE_STR_ATOM = 2u,
    QJS_RT_FAST_CACHE_PRIV_FIELD = 3u,
    QJS_RT_FAST_CACHE_INSTANCEOF = 4u,
#if defined(_WIN32)
    QJS_RT_FAST_CACHE_LENGTH = 5u,
    QJS_RT_FAST_CACHE_WIN64_CTOR = 6u,
    QJS_RT_FAST_CACHE_WIN64_OBJ_RESERVE = 7u,
#else
    QJS_RT_FAST_CACHE_VA = 5u,
    QJS_RT_FAST_CACHE_WIN64_CTOR = 6u,
    QJS_RT_FAST_CACHE_LENGTH = 7u,
#endif
    QJS_RT_FAST_CACHE_SLOT_COUNT = 8u,
};

#ifdef QJS_PROPERTY_IC
static no_inline void *qjs_rt_fast_cache_alloc_slow(JSRuntime *rt, unsigned slot, size_t bytes)
{
    if (unlikely(!rt || rt->in_free || bytes == 0))
        return NULL;
    void *p = js_mallocz_rt(rt, bytes);
    if (likely(p != NULL))
        rt->fast_cache_slots[slot] = p;
    return p;
}
#endif

static inline void *qjs_rt_fast_cache_get(JSRuntime *rt, unsigned slot, size_t bytes)
{
#ifdef QJS_PROPERTY_IC
    void *p = rt->fast_cache_slots[slot];
    if (likely(p != NULL))
        return p;
    return qjs_rt_fast_cache_alloc_slow(rt, slot, bytes);
#else
    (void)rt;
    (void)slot;
    (void)bytes;
    return NULL;
#endif
}

#endif
