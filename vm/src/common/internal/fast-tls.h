/* Single source of truth for per-thread fast-path cache TLS declarations across all backends.
 *
 * Handles:
 *  - Targets supplying QJS_UNIFIED_TLS_HEADER (consolidated TCB/TSD unified TLS layouts)
 *  - Targets supplying QJS_FAST_TLS_VAR (platform-specific fast TLS hooks)
 *  - Thread-local storage on compilers using __declspec(thread)
 *  - Single-threaded WASI (static storage when neither _REENTRANT nor __wasm_atomics__ is set)
 *  - Standard C11 _Thread_local / GNU __thread / single-threaded fallback
 *
 * Note: QJS_CORE_FAST_TLS_VAR binds to QJS_FAST_TLS_VAR on first inclusion of this header.
 * TU-wide QJS_FAST_TLS_VAR hooks must therefore be defined before the first #include of
 * fast-tls.h; sites overriding QJS_FAST_TLS_VAR locally around a single .inc must test
 * defined(QJS_FAST_TLS_VAR) at the expansion point.
 */
#ifndef QJS_COMMON_FAST_TLS_H
#define QJS_COMMON_FAST_TLS_H

#ifndef QJS_CORE_FAST_TLS_VAR
#ifdef QJS_FAST_TLS_VAR
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes) QJS_FAST_TLS_VAR(type, name, bytes)
#elif defined(_MSC_VER)
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static __declspec(thread) type name;                                                           \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#elif defined(__wasi__) && !defined(_REENTRANT) && !defined(__wasm_atomics__)
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static type name;                                                                              \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_THREADS__)
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static _Thread_local type name;                                                                \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#elif defined(__GNUC__) || defined(__clang__)
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static __thread type name;                                                                     \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#else
#define QJS_CORE_FAST_TLS_VAR(type, name, bytes)                                                   \
    static type name;                                                                              \
    static inline type *name##_tls_ptr(void)                                                       \
    {                                                                                              \
        return &name;                                                                              \
    }
#endif
#endif

#ifdef QJS_UNIFIED_TLS_HEADER
#include QJS_UNIFIED_TLS_HEADER
#ifndef QJS_UNIFIED_CACHE_MAY_ALIAS
#define QJS_UNIFIED_CACHE_MAY_ALIAS QJS_UNIFIED_TLS_MAY_ALIAS
#endif
#if defined(__GNUC__) || defined(__clang__)
#define QJS_UNIFIED_TLS_ALWAYS_INLINE __attribute__((always_inline))
#else
#define QJS_UNIFIED_TLS_ALWAYS_INLINE
#endif
#define QJS_UNIFIED_OR_FAST_TLS_VAR(type, name, bytes, slot, msg)                                  \
    QJS_UNIFIED_TLS_ASSERT_SLOT(type, 1, slot, msg);                                               \
    static inline QJS_UNIFIED_TLS_ALWAYS_INLINE type *name##_tls_ptr(void)                         \
    {                                                                                              \
        return QJS_UNIFIED_TLS_SLOT_PTR(slot, type);                                               \
    }
#else
#ifndef QJS_UNIFIED_CACHE_MAY_ALIAS
#define QJS_UNIFIED_CACHE_MAY_ALIAS
#endif
#define QJS_UNIFIED_OR_FAST_TLS_VAR(type, name, bytes, slot, msg)                                  \
    QJS_CORE_FAST_TLS_VAR(type, name, bytes)
#endif

#endif /* QJS_COMMON_FAST_TLS_H */
