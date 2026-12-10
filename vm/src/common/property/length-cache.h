/* Per-JSRuntime shape/mega_epoch native OP_get_length getter cache helpers. */
#ifndef QJS_COMMON_PROPERTY_LENGTH_CACHE_H
#define QJS_COMMON_PROPERTY_LENGTH_CACHE_H

#if defined(QJS_PROPERTY_IC) && (defined(__x86_64__) || defined(__aarch64__)) && !defined(_WIN32)
#define QJS_ENABLE_NATIVE_LENGTH_CACHE 1
#else
#define QJS_ENABLE_NATIVE_LENGTH_CACHE 0
#endif

static inline void js_len_cache_invalidate_shape(JSRuntime *rt, JSShape *sh)
{
#if QJS_ENABLE_NATIVE_LENGTH_CACHE
    void *raw = rt->fast_cache_slots[7];
    if (unlikely(raw != NULL)) {
        uintptr_t *entry = (uintptr_t *)((char *)raw + ((((uintptr_t)sh >> 6) & 63u) << 5));
        if (unlikely(*entry == (uintptr_t)sh))
            *entry = 0;
    }
#else
    (void)rt;
    (void)sh;
#endif
}

static inline void js_len_cache_clear(JSRuntime *rt)
{
#if QJS_ENABLE_NATIVE_LENGTH_CACHE
    if (rt && rt->fast_cache_slots[7])
        memset(rt->fast_cache_slots[7], 0, 64u * 32u);
#else
    (void)rt;
#endif
}

#endif
