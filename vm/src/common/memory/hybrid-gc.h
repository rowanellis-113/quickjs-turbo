/* Hybrid Reference Counting + Generational Partial Mark-Sweep + Fast Synchronous RC.
 * Private to core compilation; public API and original ABI offsets are preserved. */
#ifndef QJS_HYBRID_GC_H
#define QJS_HYBRID_GC_H

#define JS_HYBRID_MODE_PARTIAL 1u
#define JS_HYBRID_MODE_FAST_RC 2u

_Static_assert(JS_CLASS_OBJECT == 1 && JS_CLASS_ARRAY == 2,
               "fast RC and array helpers rely on contiguous object/array class ids");
_Static_assert(offsetof(JSMallocBlockHeader, user_data) == 8 &&
                   offsetof(JSHybridGCBoundary, node) == offsetof(JSMallocBlockHeader, user_data) &&
                   _Alignof(JSHybridGCBoundary) >= _Alignof(JSMallocBlockHeader),
               "hybrid GC boundary node must keep ISO C11 prefix header alignment");

#ifdef ENABLE_DUMPS // JS_DUMP_FREE
#define js_hybrid_dump_free_enabled(rt) check_dump_flag((rt), JS_DUMP_FREE)
#define js_hybrid_dump_gc_free_enabled(rt) check_dump_flag((rt), (JS_DUMP_GC_FREE | JS_DUMP_FREE))
#else
#define js_hybrid_dump_free_enabled(rt) 0
#define js_hybrid_dump_gc_free_enabled(rt) 0
#endif

#if defined(QJS_ASAN_POISON_ARENA)
#if defined(__SANITIZE_ADDRESS__)
#define QJS_HAS_ASAN_POISON 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define QJS_HAS_ASAN_POISON 1
#endif
#endif
#endif

#if defined(QJS_HAS_ASAN_POISON)
#include <sanitizer/asan_interface.h>
#define QJS_ASAN_CHECK_NOT_POISONED(addr)                                                          \
    do {                                                                                           \
        if (unlikely(__asan_address_is_poisoned((addr)))) {                                        \
            fprintf(stderr, "ERROR: QuickJS-Turbo JSArena double-free detected at %p\n",           \
                    (const void *)(addr));                                                         \
            fflush(stderr);                                                                        \
            (void)*(volatile const uint8_t *)(addr);                                               \
            abort();                                                                               \
        }                                                                                          \
    } while (0)
#define QJS_ASAN_POISON_REGION(addr, size) ASAN_POISON_MEMORY_REGION((addr), (size))
#define QJS_ASAN_UNPOISON_REGION(addr, size) ASAN_UNPOISON_MEMORY_REGION((addr), (size))
#else
#define QJS_ASAN_CHECK_NOT_POISONED(addr) ((void)(addr))
#define QJS_ASAN_POISON_REGION(addr, size) ((void)(addr), (void)(size))
#define QJS_ASAN_UNPOISON_REGION(addr, size) ((void)(addr), (void)(size))
#endif

#if defined(__GNUC__) || defined(__clang__)
#define QJS_HYBRID_HOT __attribute__((hot))
#else
#define QJS_HYBRID_HOT
#endif

static void js_hybrid_gc_init(JSRuntime *rt, const JSMallocFunctions *mf);
static void js_hybrid_on_free_runtime(JSRuntime *rt);
static void js_hybrid_on_set_memory_limit(JSRuntime *rt);
static void js_hybrid_unlink_boundary(JSRuntime *rt);
static void js_hybrid_run_full_gc(JSRuntime *rt);
static no_inline void js_hybrid_trigger_gc_slow(JSRuntime *rt);
static no_inline QJS_HYBRID_HOT void js_hybrid_free_object_root(JSRuntime *rt,
                                                                JSGCObjectHeader *root);
static uint32_t js_hybrid_drain_deferred_free(JSRuntime *rt, uint32_t max_steps);
static int js_hybrid_run_gc_idle(JSRuntime *rt, uint64_t budget_us);
static void js_hybrid_compute_deferred_memory_usage(JSRuntime *rt, JSMemoryUsage *s, void *hp_void);
void js_hybrid_drop_string1(JSRuntime *rt, void *ptr, uint32_t is_rope);

#include "src/common/memory/arena-pool.inc"

#endif
