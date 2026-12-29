/* Android x86-64 unified %fs:0 4-slot fast-VM TLS cache (eliminates Bionic emutls/__tls_get_addr). MIT. */
#ifndef QJS_ANDROID_X86_TLS_H
#define QJS_ANDROID_X86_TLS_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

struct JSFrameSharedAnchor;

typedef struct QJSAndroidX86TlsSlot {
    _Atomic(uintptr_t) tsd;
    void *ptr;
} QJSAndroidX86TlsSlot;

#define QJS_ANDROID_X86_TLS_CACHE_SLOTS 4u
extern QJSAndroidX86TlsSlot qjs_android_x86_tls_slots[QJS_ANDROID_X86_TLS_CACHE_SLOTS]
    __attribute__((visibility("hidden")));
extern void *qjs_android_x86_get_tls_slow(uintptr_t tsd)
    __attribute__((visibility("hidden"), noinline));

static inline uintptr_t qjs_android_x86_read_tsd(void)
{
    uintptr_t tsd;
    __asm__("movq %%fs:0, %0" : "=r"(tsd));
    return tsd;
}

static inline void *qjs_android_x86_tls_base_inline(void)
{
    uintptr_t tsd = qjs_android_x86_read_tsd();
    if (__builtin_expect(
            atomic_load_explicit(&qjs_android_x86_tls_slots[0].tsd, memory_order_acquire) == tsd,
            1))
        return qjs_android_x86_tls_slots[0].ptr;
    if (__builtin_expect(
            atomic_load_explicit(&qjs_android_x86_tls_slots[1].tsd, memory_order_acquire) == tsd,
            1))
        return qjs_android_x86_tls_slots[1].ptr;
    if (atomic_load_explicit(&qjs_android_x86_tls_slots[2].tsd, memory_order_acquire) == tsd)
        return qjs_android_x86_tls_slots[2].ptr;
    if (atomic_load_explicit(&qjs_android_x86_tls_slots[3].tsd, memory_order_acquire) == tsd)
        return qjs_android_x86_tls_slots[3].ptr;
    return qjs_android_x86_get_tls_slow(tsd);
}

#define QJS_ANDROID_X86_TLS_OFF_SHARED_TOP 0u
#define QJS_ANDROID_X86_TLS_SIZE_SHARED_TOP 8u
#define QJS_ANDROID_X86_TLS_ALIGN_SHARED_TOP 8u
#define QJS_ANDROID_X86_TLS_OFF_REGEXP_EMPTY_CACHE 16u
#define QJS_ANDROID_X86_TLS_SIZE_REGEXP_EMPTY_CACHE 192u
#define QJS_ANDROID_X86_TLS_ALIGN_REGEXP_EMPTY_CACHE 16u
#define QJS_ANDROID_X86_TLS_OFF_REGEXP_TEST_CACHE 208u
#define QJS_ANDROID_X86_TLS_SIZE_REGEXP_TEST_CACHE 64u
#define QJS_ANDROID_X86_TLS_ALIGN_REGEXP_TEST_CACHE 16u
#define QJS_ANDROID_X86_TLS_OFF_FOR_IN_PROTO_CACHE 272u
#define QJS_ANDROID_X86_TLS_SIZE_FOR_IN_PROTO_CACHE 48u
#define QJS_ANDROID_X86_TLS_ALIGN_FOR_IN_PROTO_CACHE 16u
#define QJS_ANDROID_X86_TLS_OFF_ARRAY_SLICE_CACHE 320u
#define QJS_ANDROID_X86_TLS_SIZE_ARRAY_SLICE_CACHE 80u
#define QJS_ANDROID_X86_TLS_ALIGN_ARRAY_SLICE_CACHE 16u
#define QJS_ANDROID_X86_TLS_OFF_ARRAY_ITER_CACHE 400u
#define QJS_ANDROID_X86_TLS_SIZE_ARRAY_ITER_CACHE 80u
#define QJS_ANDROID_X86_TLS_ALIGN_ARRAY_ITER_CACHE 16u
#define QJS_ANDROID_X86_TLS_OFF_REGEXP_SYM_REPLACE_CACHE 480u
#define QJS_ANDROID_X86_TLS_SIZE_REGEXP_SYM_REPLACE_CACHE 64u
#define QJS_ANDROID_X86_TLS_ALIGN_REGEXP_SYM_REPLACE_CACHE 16u
#define QJS_ANDROID_X86_TLS_OFF_DATE_FIELDS_CACHE 544u
#define QJS_ANDROID_X86_TLS_SIZE_DATE_FIELDS_CACHE 96u
#define QJS_ANDROID_X86_TLS_ALIGN_DATE_FIELDS_CACHE 16u
#define QJS_ANDROID_X86_TLS_OFF_FAST_IN_PROTO_CACHE 640u
#define QJS_ANDROID_X86_TLS_SIZE_FAST_IN_PROTO_CACHE 2048u
#define QJS_ANDROID_X86_TLS_ALIGN_FAST_IN_PROTO_CACHE 16u
#define QJS_ANDROID_X86_TLS_OFF_JSON_DECLINE_TOK 2688u
#define QJS_ANDROID_X86_TLS_SIZE_JSON_DECLINE_TOK 32u
#define QJS_ANDROID_X86_TLS_ALIGN_JSON_DECLINE_TOK 16u

#define QJS_ANDROID_X86_TLS_ASSERT_SLOT(type, count, slot_size, slot_align, msg)                   \
    _Static_assert(sizeof(type) * (size_t)(count) <= (size_t)(slot_size) &&                        \
                       _Alignof(type) <= (size_t)(slot_align) &&                                   \
                       ((size_t)(slot_align) % _Alignof(type)) == 0,                               \
                   msg)
#define QJS_ANDROID_X86_TLS_GLOBAL_PTR(off, type)                                                  \
    ((type *)((unsigned char *)qjs_android_x86_tls_base_inline() + (off)))
#define QJS_UNIFIED_TLS_MAY_ALIAS __attribute__((__may_alias__))
#define QJS_UNIFIED_TLS_ASSERT_SLOT(type, count, slot, msg)                                        \
    QJS_ANDROID_X86_TLS_ASSERT_SLOT(type, count, QJS_ANDROID_X86_TLS_SIZE_##slot,                  \
                                    QJS_ANDROID_X86_TLS_ALIGN_##slot, msg)
#define QJS_UNIFIED_TLS_SLOT_PTR(slot, type)                                                       \
    QJS_ANDROID_X86_TLS_GLOBAL_PTR(QJS_ANDROID_X86_TLS_OFF_##slot, type)

#endif /* QJS_ANDROID_X86_TLS_H */
