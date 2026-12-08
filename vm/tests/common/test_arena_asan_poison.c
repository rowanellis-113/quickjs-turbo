/* Verify JSArena manual ASan poisoning (QJS_ASAN_POISON_ARENA=ON).
 *
 * Default mode: exercises small-block allocation, reuse, reallocation, object
 * creation (including Object.create(null) arena fast path), and Hybrid GC
 * sweeps with zero false positives and deterministic slab reuse.
 *
 * --expect-poison-trap mode (negative control): allocates two 32-byte blocks
 * from the same JSArena slab, frees one while keeping the peer live so the
 * backing slab stays mapped (system free() is NOT called), then reads the
 * freed small block. ASan must abort with "use-after-poison". */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

#if defined(QJS_ASAN_POISON_ARENA)
#if defined(__SANITIZE_ADDRESS__)
#define HAVE_ASAN_INTERFACE 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HAVE_ASAN_INTERFACE 1
#endif
#endif
#endif

#if defined(HAVE_ASAN_INTERFACE)
#include <sanitizer/asan_interface.h>
#else
#define HAVE_ASAN_INTERFACE 0
#endif

static int run_positive(void)
{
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
    printf("ARENA_ASAN_POISON_OK\n");
    return 0;
}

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

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--expect-poison-trap") == 0)
        return run_negative_trap();
    return run_positive();
}
