/* Shared 4-slot read-only TCB/TSD unified TLS header template for PIC x86-64 targets
 * (macOS x86-64 via %gs:0 and Android x86-64 via %fs:0).
 *
 * Including header must define:
 *   - QJS_X86_TLS_PREFIX   (identifier prefix, e.g. qjs_android_x86 or qjs_macos_x86)
 *   - QJS_X86_TLS_SEG_LOAD (inline asm string reading thread base into %0, e.g. "movq %%fs:0, %0")
 */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define QJS_X86_TLS_CAT2(a, b) a##b
#define QJS_X86_TLS_CAT(a, b) QJS_X86_TLS_CAT2(a, b)
#define QJS_X86_TLS_SYM(suffix) QJS_X86_TLS_CAT(QJS_X86_TLS_PREFIX, suffix)

struct JSFrameSharedAnchor;

typedef struct QJS_X86_TLS_SYM(_tls_slot_t) {
    _Atomic(uintptr_t) tsd;
    _Atomic(void *) ptr;
} QJS_X86_TLS_SYM(_tls_slot_t);

#define QJS_X86_TLS_CACHE_SLOTS 4u
extern QJS_X86_TLS_SYM(_tls_slot_t) QJS_X86_TLS_SYM(_tls_slots)[QJS_X86_TLS_CACHE_SLOTS]
    __attribute__((visibility("hidden")));
extern void *QJS_X86_TLS_SYM(_get_tls_slow)(uintptr_t tsd)
    __attribute__((visibility("hidden"), noinline));

static inline __attribute__((always_inline)) uintptr_t QJS_X86_TLS_SYM(_read_tsd)(void)
{
    uintptr_t tsd;
    __asm__(QJS_X86_TLS_SEG_LOAD : "=r"(tsd));
    return tsd;
}

static inline __attribute__((always_inline)) void *QJS_X86_TLS_SYM(_tls_base_inline)(void)
{
    uintptr_t tsd = QJS_X86_TLS_SYM(_read_tsd)();
    if (__builtin_expect(
            atomic_load_explicit(&QJS_X86_TLS_SYM(_tls_slots)[0].tsd, memory_order_acquire) == tsd,
            1))
        return atomic_load_explicit(&QJS_X86_TLS_SYM(_tls_slots)[0].ptr, memory_order_relaxed);
    if (__builtin_expect(
            atomic_load_explicit(&QJS_X86_TLS_SYM(_tls_slots)[1].tsd, memory_order_acquire) == tsd,
            1))
        return atomic_load_explicit(&QJS_X86_TLS_SYM(_tls_slots)[1].ptr, memory_order_relaxed);
    if (atomic_load_explicit(&QJS_X86_TLS_SYM(_tls_slots)[2].tsd, memory_order_acquire) == tsd)
        return atomic_load_explicit(&QJS_X86_TLS_SYM(_tls_slots)[2].ptr, memory_order_relaxed);
    if (atomic_load_explicit(&QJS_X86_TLS_SYM(_tls_slots)[3].tsd, memory_order_acquire) == tsd)
        return atomic_load_explicit(&QJS_X86_TLS_SYM(_tls_slots)[3].ptr, memory_order_relaxed);
    return QJS_X86_TLS_SYM(_get_tls_slow)(tsd);
}

#define QJS_X86_TLS_OFF_SHARED_TOP 0u
#define QJS_X86_TLS_SIZE_SHARED_TOP 8u
#define QJS_X86_TLS_ALIGN_SHARED_TOP 8u
#define QJS_X86_TLS_OFF_REGEXP_EMPTY_CACHE 16u
#define QJS_X86_TLS_SIZE_REGEXP_EMPTY_CACHE 192u
#define QJS_X86_TLS_ALIGN_REGEXP_EMPTY_CACHE 16u
#define QJS_X86_TLS_OFF_REGEXP_TEST_CACHE 208u
#define QJS_X86_TLS_SIZE_REGEXP_TEST_CACHE 64u
#define QJS_X86_TLS_ALIGN_REGEXP_TEST_CACHE 16u
#define QJS_X86_TLS_OFF_FOR_IN_PROTO_CACHE 272u
#define QJS_X86_TLS_SIZE_FOR_IN_PROTO_CACHE 48u
#define QJS_X86_TLS_ALIGN_FOR_IN_PROTO_CACHE 16u
#define QJS_X86_TLS_OFF_ARRAY_SLICE_CACHE 320u
#define QJS_X86_TLS_SIZE_ARRAY_SLICE_CACHE 80u
#define QJS_X86_TLS_ALIGN_ARRAY_SLICE_CACHE 16u
#define QJS_X86_TLS_OFF_ARRAY_ITER_CACHE 400u
#define QJS_X86_TLS_SIZE_ARRAY_ITER_CACHE 80u
#define QJS_X86_TLS_ALIGN_ARRAY_ITER_CACHE 16u
#define QJS_X86_TLS_OFF_REGEXP_SYM_REPLACE_CACHE 480u
#define QJS_X86_TLS_SIZE_REGEXP_SYM_REPLACE_CACHE 64u
#define QJS_X86_TLS_ALIGN_REGEXP_SYM_REPLACE_CACHE 16u
#define QJS_X86_TLS_OFF_DATE_FIELDS_CACHE 544u
#define QJS_X86_TLS_SIZE_DATE_FIELDS_CACHE 96u
#define QJS_X86_TLS_ALIGN_DATE_FIELDS_CACHE 16u
#define QJS_X86_TLS_OFF_FAST_IN_PROTO_CACHE 640u
#define QJS_X86_TLS_SIZE_FAST_IN_PROTO_CACHE 2048u
#define QJS_X86_TLS_ALIGN_FAST_IN_PROTO_CACHE 16u
#define QJS_X86_TLS_OFF_JSON_DECLINE_TOK 2688u
#define QJS_X86_TLS_SIZE_JSON_DECLINE_TOK 32u
#define QJS_X86_TLS_ALIGN_JSON_DECLINE_TOK 16u

#define QJS_X86_TLS_ASSERT_SLOT(type, count, slot_size, slot_align, msg)                           \
    _Static_assert(sizeof(type) * (size_t)(count) <= (size_t)(slot_size) &&                        \
                       _Alignof(type) <= (size_t)(slot_align) &&                                   \
                       ((size_t)(slot_align) % _Alignof(type)) == 0,                               \
                   msg)
#define QJS_X86_TLS_GLOBAL_PTR(off, type)                                                          \
    ((type *)((unsigned char *)QJS_X86_TLS_SYM(_tls_base_inline)() + (off)))
#define QJS_UNIFIED_TLS_MAY_ALIAS __attribute__((__may_alias__))
#define QJS_UNIFIED_TLS_ASSERT_SLOT(type, count, slot, msg)                                        \
    QJS_X86_TLS_ASSERT_SLOT(type, count, QJS_X86_TLS_SIZE_##slot, QJS_X86_TLS_ALIGN_##slot, msg)
#define QJS_UNIFIED_TLS_SLOT_PTR(slot, type) QJS_X86_TLS_GLOBAL_PTR(QJS_X86_TLS_OFF_##slot, type)
