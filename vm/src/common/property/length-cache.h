/* Per-JSRuntime shape/mega_epoch native OP_get_length getter cache helpers. */
#ifndef QJS_COMMON_PROPERTY_LENGTH_CACHE_H
#define QJS_COMMON_PROPERTY_LENGTH_CACHE_H

#if defined(QJS_PROPERTY_IC)
#define QJS_ENABLE_NATIVE_LENGTH_CACHE 1
#else
#define QJS_ENABLE_NATIVE_LENGTH_CACHE 0
#endif

#if defined(_WIN32)
#define QJS_LENGTH_CACHE_SLOT 5u
#else
#define QJS_LENGTH_CACHE_SLOT 7u
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define QJS_LEN_CACHE_INLINE static __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define QJS_LEN_CACHE_INLINE static inline __attribute__((always_inline))
#else
#define QJS_LEN_CACHE_INLINE static inline
#endif

#if QJS_ENABLE_NATIVE_LENGTH_CACHE
typedef struct QjsLengthCacheEntry {
    JSShape *shape;
    uint64_t mega_epoch;
    JSContext *ctx;
    int32_t payload;
    uint32_t kind;
} QjsLengthCacheEntry;
#endif

#if defined(QJS_BASELINE_JIT)
void qjs_tjit_invalidate_norm_shape(JSRuntime *rt, JSShape *sh);
void qjs_tjit_clear_norm_shapes(JSRuntime *rt);
#endif

QJS_LEN_CACHE_INLINE void js_len_cache_invalidate_shape(JSRuntime *rt, JSShape *sh)
{
#if defined(QJS_BASELINE_JIT)
    if (unlikely(rt->tjit_rt != NULL))
        qjs_tjit_invalidate_norm_shape(rt, sh);
#endif
#if QJS_ENABLE_NATIVE_LENGTH_CACHE
    QjsLengthCacheEntry *tab = (QjsLengthCacheEntry *)rt->fast_cache_slots[QJS_LENGTH_CACHE_SLOT];
    if (unlikely(tab != NULL)) {
        QjsLengthCacheEntry *e = &tab[((uintptr_t)sh >> 6) & 63u];
        if (unlikely(e->shape == sh))
            e->shape = NULL;
    }
#else
    (void)rt;
    (void)sh;
#endif
}

QJS_LEN_CACHE_INLINE void js_len_cache_clear(JSRuntime *rt)
{
#if defined(QJS_BASELINE_JIT)
    if (unlikely(rt != NULL && rt->tjit_rt != NULL))
        qjs_tjit_clear_norm_shapes(rt);
#endif
#if QJS_ENABLE_NATIVE_LENGTH_CACHE
    if (rt && rt->fast_cache_slots[QJS_LENGTH_CACHE_SLOT])
        memset(rt->fast_cache_slots[QJS_LENGTH_CACHE_SLOT], 0, 64u * sizeof(QjsLengthCacheEntry));
#else
    (void)rt;
#endif
}

#endif
