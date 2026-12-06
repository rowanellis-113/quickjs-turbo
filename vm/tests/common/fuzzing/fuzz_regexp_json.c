/* LibFuzzer + standalone harness for libregexp and JSON.parse / JSON.stringify fast paths.
 * Enforces strict memory/stack/interrupt limits and exact zero-leak allocator balance. MIT. */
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
    return ++(*ticks) > 16;
}

static void clear_exc(JSContext *ctx, JSValue v)
{
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
        JS_FreeValue(ctx, e);
    }
    JS_FreeValue(ctx, v);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Allocator alloc;
    int ticks = 0;

    if (size == 0 || size > 8192u)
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
        /* 1. JSON.parse -> JSON.stringify round-trip on arbitrary bytes */
        char *raw = (char *)malloc(size + 1);
        if (raw) {
            for (size_t i = 0; i < size; ++i)
                raw[i] = data[i] ? (char)data[i] : ' ';
            raw[size] = '\0';

            JSValue parsed = JS_ParseJSON(ctx, raw, size, "<fuzz-json>");
            if (!JS_IsException(parsed)) {
                JSValue ser = JS_JSONStringify(ctx, parsed, JS_UNDEFINED, JS_UNDEFINED);
                clear_exc(ctx, ser);
                JS_FreeValue(ctx, parsed);
            } else {
                clear_exc(ctx, parsed);
            }

            /* 2. RegExp compile + exec using split pattern/subject */
            size_t pat_len = size > 32 ? 32 : size / 2;
            if (pat_len > 0) {
                JSValue g = JS_GetGlobalObject(ctx);
                JS_SetPropertyStr(ctx, g, "__p", JS_NewStringLen(ctx, raw, pat_len));
                JS_SetPropertyStr(ctx, g, "__s",
                                  JS_NewStringLen(ctx, raw + pat_len, size - pat_len));
                static const char flags_tbl[4][4] = {"g", "gi", "gu", "gms"};
                const char *fl = flags_tbl[data[0] & 3u];
                JS_SetPropertyStr(ctx, g, "__f", JS_NewString(ctx, fl));
                JS_FreeValue(ctx, g);

                static const char run_re[] =
                    "try { const r = new RegExp(__p, __f); r.exec(__s); __s.replace(r, '$&'); } "
                    "catch (e) {}";
                clear_exc(ctx, JS_Eval(ctx, run_re, sizeof(run_re) - 1, "<fuzz-re>",
                                       JS_EVAL_TYPE_GLOBAL));
            }
            free(raw);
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
    int runs = 200;
    for (int i = 1; i < argc - 1; ++i) {
        if (strcmp(argv[i], "--runs") == 0 && atoi(argv[i + 1]) > 0)
            runs = atoi(argv[i + 1]);
    }

    static const char *const SEEDS[] = {
        "{\"a\":1,\"b\":[true,false,null,\"\\u0041\\n\"],\"d\":\"2026-12-06T00:00:00Z\"}",
        "(?<=id:)([a-z0-9_]+)-(\\d+)id:alpha_1-42 id:beta-99",
        "[[[[[[[[1,2,3]]]]]]]]",
        "(a+)+b aaaaaaaaaaaaaaaaaaaac",
        "\\p{L}+ café naïve 日本語 12345",
    };
    const size_t n_seeds = sizeof(SEEDS) / sizeof(SEEDS[0]);
    for (size_t i = 0; i < n_seeds; ++i)
        LLVMFuzzerTestOneInput((const uint8_t *)SEEDS[i], strlen(SEEDS[i]));

    uint8_t buf[256];
    uint32_t rng = 0xC0FFEE42u;
    for (int r = 0; r < runs; ++r) {
        const char *seed = SEEDS[r % (int)n_seeds];
        size_t len = strlen(seed);
        if (len > sizeof(buf))
            len = sizeof(buf);
        memcpy(buf, seed, len);
        int muts = 1 + (int)(next_u32(&rng) % 6u);
        for (int m = 0; m < muts; ++m)
            buf[next_u32(&rng) % len] = (uint8_t)(32u + (next_u32(&rng) % 95u));
        LLVMFuzzerTestOneInput(buf, len);
    }

    printf("FUZZ_REGEXP_JSON_OK runs=%zu live=0 bytes=0\n", n_seeds + (size_t)runs);
    return 0;
}
#endif
