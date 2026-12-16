/* LibFuzzer + standalone harness for untrusted JS_ReadObject deserialization.
 * Strictly exercises bytecode deserialization and teardown (never executes arbitrary
 * untrusted fuzzer bytecode; trusted engine-produced bytecode execution is covered
 * separately by stability-bytecode-roundtrip).
 * Build with Clang libFuzzer:
 *   clang -fsanitize=fuzzer,address,undefined fuzz_bytecode_read.c -lqjs -lm
 * Or build with -DQJS_FUZZ_STANDALONE for deterministic CTest smoke verification. MIT. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "../native_oom_allocator.h"
#include "../stability/stability_check.h"

static int fuzz_interrupt(JSContext *ctx, void *opaque)
{
    int *ticks = (int *)opaque;
    (void)ctx;
    return ++(*ticks) > 32;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Allocator alloc;
    int ticks = 0;

    if (size == 0 || size > 65536u)
        return 0;

    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    if (!rt)
        return 0;
    JS_SetMemoryLimit(rt, 8u * 1024u * 1024u);
    JS_SetMaxStackSize(rt, 128u * 1024u);
    JS_SetInterruptHandler(rt, fuzz_interrupt, &ticks);

    JSContext *ctx = JS_NewContext(rt);
    if (ctx) {
        JSValue obj = JS_ReadObject(ctx, data, size, JS_READ_OBJ_BYTECODE);
        if (!JS_IsException(obj)) {
            JS_FreeValue(ctx, obj);
        } else {
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
        }
        JS_FreeContext(ctx);
    }

    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeRuntime(rt);
    STAB_CHECK(alloc.live == 0);
    STAB_CHECK(alloc.bytes == 0);
    return 0;
}

#ifdef QJS_FUZZ_STANDALONE
static uint32_t next_u32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

int main(int argc, char **argv)
{
    int runs = 256;
    for (int i = 1; i < argc - 1; ++i) {
        if (strcmp(argv[i], "--runs") == 0 && atoi(argv[i + 1]) > 0)
            runs = atoi(argv[i + 1]);
    }

    /* Regression: libFuzzer crash-f4f9ffcf7ae3ed998e42ba5114fb00c22ea0807f
     * (invalid opcode 0xbe -> short_opcode_info index 274 >= OP_COUNT). */
    static const uint8_t kCrashOpcodeOob[] = {
        0x1d, 0xff, 0xff, 0xff, 0xff, 0x00, 0x0c, 0xfa, 0x00, 0x00, 0x00, 0x00, 0xf9, 0x00,
        0x00, 0x00, 0xfe, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
        0x00, 0x0c, 0xfa, 0x00, 0x00, 0x00, 0x00, 0xf9, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xfe, 0x00, 0x00, 0x00,
        0x28, 0x00, 0x00, 0x00, 0xbe, 0xbe, 0xbe, 0x00, 0x00, 0x00, 0x00};
    LLVMFuzzerTestOneInput(kCrashOpcodeOob, sizeof(kCrashOpcodeOob));

    /* Regression (#1): BC_TAG_SYMBOL must reject tagged-int, non-symbol const, and
     * dynamic JS_ATOM_TYPE_STRING atoms, while cleanly round-tripping valid symbols. */
    {
        static const uint8_t kSymTaggedInt[] = {0x1d, 0xff, 0xff, 0xff, 0xff, 0x00, 0x17, 0x55};
        static const uint8_t kSymConstStr[] = {0x1d, 0xff, 0xff, 0xff, 0xff, 0x00, 0x17, 0x02};
        const uint8_t *bad_blobs[2] = {kSymTaggedInt, kSymConstStr};
        size_t bad_lens[2] = {sizeof(kSymTaggedInt), sizeof(kSymConstStr)};

        for (int i = 0; i < 2; ++i) {
            Allocator alloc;
            memset(&alloc, 0, sizeof(alloc));
            JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
            STAB_CHECK(rt != NULL);
            JSContext *ctx = JS_NewContext(rt);
            STAB_CHECK(ctx != NULL);
            JSValue v = JS_ReadObject(ctx, bad_blobs[i], bad_lens[i], JS_READ_OBJ_BYTECODE);
            STAB_CHECK(JS_IsException(v));
            JSValue exc = JS_GetException(ctx);
            JS_FreeValue(ctx, exc);
            JS_FreeContext(ctx);
            JS_RunGC(rt);
            JS_FreeRuntime(rt);
            STAB_CHECK(alloc.live == 0);
            STAB_CHECK(alloc.bytes == 0);
        }

        static const char *kSymExprs[4] = {"Symbol.iterator", "Symbol('audit_local')",
                                           "Symbol.for('audit_global')", "Symbol()"};
        for (int i = 0; i < 4; ++i) {
            Allocator alloc;
            memset(&alloc, 0, sizeof(alloc));
            JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
            STAB_CHECK(rt != NULL);
            JSContext *ctx = JS_NewContext(rt);
            STAB_CHECK(ctx != NULL);
            JSValue src = JS_Eval(ctx, kSymExprs[i], strlen(kSymExprs[i]), "sym.js", 0);
            STAB_CHECK(JS_IsSymbol(src));
            size_t bc_len = 0;
            uint8_t *bc = JS_WriteObject(ctx, &bc_len, src, 0);
            STAB_CHECK(bc != NULL && bc_len > 7u);
            JSValue dst = JS_ReadObject(ctx, bc, bc_len, 0);
            STAB_CHECK(!JS_IsException(dst) && JS_IsSymbol(dst));
            JS_FreeValue(ctx, dst);

            if (i == 1) {
                /* Flip atom table entry 0 type from JS_ATOM_TYPE_SYMBOL (3) to
                 * JS_ATOM_TYPE_STRING (1) and bypass checksum: must throw SyntaxError. */
                uint8_t *mut = (uint8_t *)malloc(bc_len);
                STAB_CHECK(mut != NULL);
                memcpy(mut, bc, bc_len);
                STAB_CHECK(mut[5] == 1u && mut[6] == 3u);
                mut[1] = 0xffu;
                mut[2] = 0xffu;
                mut[3] = 0xffu;
                mut[4] = 0xffu;
                mut[6] = 1u;
                JSValue bad = JS_ReadObject(ctx, mut, bc_len, 0);
                STAB_CHECK(JS_IsException(bad));
                JSValue exc = JS_GetException(ctx);
                JS_FreeValue(ctx, exc);
                free(mut);
            }

            js_free(ctx, bc);
            JS_FreeValue(ctx, src);
            JS_FreeContext(ctx);
            JS_RunGC(rt);
            JS_FreeRuntime(rt);
            STAB_CHECK(alloc.live == 0);
            STAB_CHECK(alloc.bytes == 0);
        }
    }

    /* Seed with valid legacy, inline-pc2line, and QBC v2 bytecode blobs, then mutate. */
    uint8_t *seeds[3] = {NULL, NULL, NULL};
    size_t seed_lens[3] = {0, 0, 0};
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        static const char sample[] = "function f(a){return a+1;} f(41);";
        JSValue fn = JS_Eval(ctx, sample, sizeof(sample) - 1, "seed.js",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        uint8_t *bc0 = JS_WriteObject(ctx, &seed_lens[0], fn, JS_WRITE_OBJ_BYTECODE);
        uint8_t *bc1 = JS_WriteObject(ctx, &seed_lens[1], fn,
                                      JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_INLINE_PC2LINE);
        uint8_t *bc2 = QJS_WriteLazyBytecode(ctx, &seed_lens[2], fn, 0);
        JS_FreeValue(ctx, fn);
        uint8_t *raw[3] = {bc0, bc1, bc2};
        for (int s = 0; s < 3; ++s) {
            STAB_CHECK(raw[s] && seed_lens[s] > 0);
            seeds[s] = (uint8_t *)malloc(seed_lens[s]);
            STAB_CHECK(seeds[s] != NULL);
            memcpy(seeds[s], raw[s], seed_lens[s]);
            js_free(ctx, raw[s]);
        }
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    uint8_t buf[1024];
    uint32_t rng = 0x51A7F00Du;
    for (int r = 0; r < runs; ++r) {
        size_t len;
        int seed_idx = (r / 2) % 3;
        if (r % 2 == 0 && seed_lens[seed_idx] <= sizeof(buf)) {
            len = seed_lens[seed_idx];
            memcpy(buf, seeds[seed_idx], len);
            int muts = 1 + (int)(next_u32(&rng) % 5u);
            for (int m = 0; m < muts; ++m) {
                size_t idx = next_u32(&rng) % len;
                buf[idx] ^= (uint8_t)(next_u32(&rng) & 0xFFu);
            }
            if (r % 6 == 0 && len > 4)
                len = 1 + (next_u32(&rng) % (len - 1));
        } else {
            len = 1 + (next_u32(&rng) % 128u);
            for (size_t j = 0; j < len; ++j)
                buf[j] = (uint8_t)(next_u32(&rng) & 0xFFu);
        }
        LLVMFuzzerTestOneInput(buf, len);
    }

    for (int s = 0; s < 3; ++s)
        free(seeds[s]);
    printf("FUZZ_BYTECODE_READ_OK runs=%d live=0 bytes=0\n", runs);
    return 0;
}
#endif
