/* Verify JSArena ASan behavior in BOTH default-bypass and manual-poison modes.
 *
 * 1. Default ASan mode (QJS_ENABLE_ASAN without QJS_ASAN_POISON_ARENA):
 *    Allocating 128 simultaneous 32-byte blocks must route every block through
 *    the backing host allocator (>= 128 host mallocs) on BOTH GCC and Clang so
 *    ASan protects every individual small block with redzones/quarantine.
 *
 * 2. Manual JSArena poisoning mode (QJS_ASAN_POISON_ARENA=ON):
 *    Allocating 128 simultaneous 32-byte blocks must pool through JSArena
 *    (<= 4 host slab mallocs), poison freed slots while keeping live siblings
 *    addressable, unpoison on LIFO reuse, handle realloc across size classes,
 *    and run JS Object.create(null) + Hybrid GC cycles with zero leaks.
 *
 * 3. --expect-poison-trap mode (negative control under QJS_ASAN_POISON_ARENA):
 *    Keeps a sibling 32-byte block live so the backing slab stays mapped,
 *    frees the victim, and reads victim[0]; ASan must abort with
 *    "AddressSanitizer: use-after-poison". */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

#if defined(__SANITIZE_ADDRESS__)
#define QJS_TEST_COMPILER_HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define QJS_TEST_COMPILER_HAS_ASAN 1
#endif
#endif

#if defined(QJS_ASAN_POISON_ARENA) && defined(QJS_TEST_COMPILER_HAS_ASAN)
#include <sanitizer/asan_interface.h>
#define HAVE_ASAN_INTERFACE 1
#else
#define HAVE_ASAN_INTERFACE 0
#endif

typedef struct CountingAllocState {
    size_t malloc_calls;
} CountingAllocState;

static void *counting_calloc(void *opaque, size_t count, size_t size)
{
    (void)opaque;
    return calloc(count, size);
}

static void *counting_malloc(void *opaque, size_t size)
{
    CountingAllocState *st = (CountingAllocState *)opaque;
    st->malloc_calls++;
    return malloc(size);
}

static void counting_free(void *opaque, void *ptr)
{
    (void)opaque;
    free(ptr);
}

static void *counting_realloc(void *opaque, void *ptr, size_t size)
{
    (void)opaque;
    return realloc(ptr, size);
}

static const JSMallocFunctions counting_mf = {
    counting_calloc, counting_malloc, counting_free, counting_realloc, NULL,
};

static size_t measure_128_small_block_host_mallocs(void)
{
    CountingAllocState st = {0};
    JSRuntime *rt = JS_NewRuntime2(&counting_mf, &st);
    if (!rt)
        return SIZE_MAX;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return SIZE_MAX;
    }
    void *ptrs[128];
    size_t before = st.malloc_calls;
    for (int i = 0; i < 128; i++) {
        ptrs[i] = js_malloc(ctx, 32);
        if (!ptrs[i]) {
            for (int j = 0; j < i; j++)
                js_free(ctx, ptrs[j]);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            return SIZE_MAX;
        }
        memset(ptrs[i], (int)(0x40 + (i & 0x3f)), 32);
    }
    size_t delta = st.malloc_calls - before;
    for (int i = 0; i < 128; i++)
        js_free(ctx, ptrs[i]);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return delta;
}

#if !defined(QJS_ASAN_POISON_ARENA)
static int run_default_bypass_check(void)
{
    size_t host_mallocs = measure_128_small_block_host_mallocs();
    if (host_mallocs == SIZE_MAX || host_mallocs < 128) {
        fprintf(stderr,
                "FAIL: default ASan must bypass JSArena small-block pooling (got %zu host "
                "mallocs for 128 x 32B blocks, expected >= 128)\n",
                host_mallocs);
        return 1;
    }
    printf("ARENA_ASAN_DEFAULT_BYPASS_OK host_mallocs=%zu\n", host_mallocs);
    return 0;
}
#else
static int run_poison_positive(void)
{
    size_t host_mallocs = measure_128_small_block_host_mallocs();
    if (host_mallocs == SIZE_MAX || host_mallocs == 0 || host_mallocs > 4) {
        fprintf(stderr,
                "FAIL: QJS_ASAN_POISON_ARENA must pool 128 x 32B blocks via JSArena slabs "
                "(got %zu host mallocs, expected 1..4)\n",
                host_mallocs);
        return 1;
    }

    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }

    /* Keep one block live per size class so the slab stays allocated while its
     * sibling is freed, poisoned, and deterministically re-allocated. */
    void *keep = js_malloc(ctx, 32);
    void *victim = js_malloc(ctx, 32);
    if (!keep || !victim)
        return 2;
    memset(keep, 0x11, 32);
    memset(victim, 0x22, 32);
    js_free(ctx, victim);

#if HAVE_ASAN_INTERFACE
    if (!__asan_address_is_poisoned(victim)) {
        fprintf(stderr, "FAIL: freed small JSArena block was not poisoned\n");
        return 3;
    }
    if (__asan_address_is_poisoned(keep)) {
        fprintf(stderr, "FAIL: live sibling JSArena block was poisoned\n");
        return 4;
    }
#endif

    void *reused = js_malloc(ctx, 32);
    if (!reused)
        return 5;
#if HAVE_ASAN_INTERFACE
    if (reused != victim) {
        fprintf(stderr, "FAIL: expected LIFO JSArena small-block reuse (%p != %p)\n", reused,
                victim);
        return 6;
    }
    if (__asan_address_is_poisoned(reused)) {
        fprintf(stderr, "FAIL: re-allocated JSArena block stayed poisoned\n");
        return 7;
    }
#endif
    memset(reused, 0x33, 32);
    /* Grow across arena size classes and across the small->large boundary. */
    void *grown = js_realloc(ctx, reused, 96);
    if (!grown)
        return 8;
    if (((const uint8_t *)grown)[0] != 0x33 || ((const uint8_t *)grown)[31] != 0x33)
        return 9;
    grown = js_realloc(ctx, grown, 1024);
    if (!grown)
        return 10;
    if (((const uint8_t *)grown)[0] != 0x33 || ((const uint8_t *)grown)[31] != 0x33)
        return 11;
    js_free(ctx, grown);
    js_free(ctx, keep);

    /* Exercise JS objects, Object.create(null), strings, closures, and cycles. */
    const char *script = "(function() {"
                         "  let sum = 0;"
                         "  for (let i = 0; i < 4000; i++) {"
                         "    const o = Object.create(null);"
                         "    o.a = i; o.b = 's_' + i;"
                         "    const c1 = { next: null, v: i };"
                         "    const c2 = { next: c1, v: i + 1 };"
                         "    c1.next = c2;"
                         "    sum += o.a + c2.next.v;"
                         "  }"
                         "  return sum;"
                         "})()";
    JSValue res = JS_Eval(ctx, script, strlen(script), "<arena-poison>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(res)) {
        JS_FreeValue(ctx, res);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 12;
    }
    int64_t val = 0;
    if (JS_ToInt64(ctx, &val, res) < 0 || val != 15996000LL) {
        fprintf(stderr, "FAIL: unexpected JS sum %" PRId64 "\n", val);
        JS_FreeValue(ctx, res);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 13;
    }
    JS_FreeValue(ctx, res);
    JS_RunGC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("ARENA_ASAN_POISON_OK host_mallocs=%zu\n", host_mallocs);
    return 0;
}
#endif

static int run_negative_trap(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    void *keep = js_malloc(ctx, 32);
    volatile uint8_t *victim = (volatile uint8_t *)js_malloc(ctx, 32);
    if (!keep || !victim)
        return 2;
    victim[0] = 0x5a;
    js_free(ctx, (void *)victim);
    /* Must trap here with AddressSanitizer: use-after-poison while slab is live. */
    uint8_t leaked = victim[0];
    fprintf(stderr, "UNEXPECTED_SURVIVAL %u\n", (unsigned)leaked);
    js_free(ctx, keep);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

static int run_hybrid_gc_trap(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    /* Keep a peer JSObject live so the object-sized JSArena slab stays mapped. */
    JSValue keep = JS_NewObject(ctx);
    JSValue victim = JS_NewObject(ctx);
    if (JS_IsException(keep) || JS_IsException(victim))
        return 2;
    volatile uint8_t *raw = (volatile uint8_t *)JS_VALUE_GET_PTR(victim);
    /* Frees victim through js_hybrid_free_object_root -> js_hybrid_free_rt_batched. */
    JS_FreeValue(ctx, victim);
    /* Must trap here with AddressSanitizer: use-after-poison on the freed JSObject body. */
    uint8_t leaked = raw[0];
    fprintf(stderr, "UNEXPECTED_SURVIVAL %u\n", (unsigned)leaked);
    JS_FreeValue(ctx, keep);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

static int run_double_free_trap(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    void *keep = js_malloc(ctx, 32);
    void *victim = js_malloc(ctx, 32);
    if (!keep || !victim)
        return 2;
    memset(victim, 0x77, 32);
    js_free(ctx, victim);
    /* Must abort here with QuickJS-Turbo JSArena double-free detected. */
    js_free(ctx, victim);
    fprintf(stderr, "UNEXPECTED_SURVIVAL\n");
    js_free(ctx, keep);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--expect-poison-trap") == 0)
        return run_negative_trap();
    if (argc > 1 && strcmp(argv[1], "--expect-hybrid-gc-trap") == 0)
        return run_hybrid_gc_trap();
    if (argc > 1 && strcmp(argv[1], "--expect-double-free-trap") == 0)
        return run_double_free_trap();
#if defined(QJS_ASAN_POISON_ARENA)
    return run_poison_positive();
#else
    return run_default_bypass_check();
#endif
}
