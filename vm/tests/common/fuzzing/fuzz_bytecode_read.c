/* LibFuzzer + standalone harness for untrusted JS_ReadObject & QJS_ReadLazyBytecode
 * deserialization, including QBC v2 lazy materialization (qjs_lazy_materialize_func),
 * multi-entry closure lookup, and QJS_SetImmutableSource bounds validation.
 * Strictly exercises deserialization, lazy materialization, and teardown (never executes
 * arbitrary untrusted fuzzer bytecode; trusted engine-produced bytecode execution is covered
 * separately by stability-bytecode-roundtrip).
 * Build with Clang libFuzzer:
 *   clang -fsanitize=fuzzer,address,undefined fuzz_bytecode_read.c -lqjs -lm
 * Or build with -DQJS_FUZZ_STANDALONE for deterministic CTest smoke verification and
 * `--dump-seeds <dir>` corpus bootstrapping. MIT. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "../native_oom_allocator.h"
#include "../stability/stability_check.h"

static const char kFuzzImmutableSource[] =
    "function outer(x) {\n"
    "  const re = /abc(\\d+)/g;\n"
    "  function inner(y) { return x + y + 1n; }\n"
    "  return inner(x) + (re.test('abc42') ? 1n : 0n);\n"
    "}\n"
    "function secondEntry(a, b) { return { a, b, s: 'hello' }; }\n"
    "outer(41n);\n";

static int fuzz_interrupt(JSContext *ctx, void *opaque)
{
    int *ticks = (int *)opaque;
    (void)ctx;
    return ++(*ticks) > 32;
}

static void clear_exception(JSContext *ctx)
{
    if (JS_HasException(ctx)) {
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
    }
}

/* Recursively force qjs_lazy_materialize_func() across root + child stubs + regexes +
 * closure_vars + pc2line without ever executing untrusted bytecode. */
static void exercise_deserialized_object(JSContext *ctx, JSValueConst obj, int try_lazy_image,
                                         uint8_t selector)
{
    /* 1. JS_WriteObject walks JS_WriteFunctionTag -> qjs_lazy_materialize_func() recursively. */
    size_t re_len = 0;
    uint8_t *re_bc = JS_WriteObject(ctx, &re_len, obj, JS_WRITE_OBJ_BYTECODE);
    if (re_bc)
        js_free(ctx, re_bc);
    else
        clear_exception(ctx);

    /* 2. For lazy QBC v2 images, exercise QJS_RetainLazyImage + QJS_NewLazyClosure +
     *    Function.prototype.{fileName,lineNumber,toString} + QJS_WriteLazyBytecode. */
    if (try_lazy_image) {
        QJSLazyImage *img = QJS_RetainLazyImage(ctx, obj);
        if (img) {
            uint32_t probe_ids[4] = {0u, 1u, 2u, (uint32_t)selector};
            for (int i = 0; i < 4; ++i) {
                JSValue cl = QJS_NewLazyClosure(ctx, img, probe_ids[i]);
                if (!JS_IsException(cl)) {
                    JSValue fn_prop = JS_GetPropertyStr(ctx, cl, "fileName");
                    JS_FreeValue(ctx, fn_prop);
                    clear_exception(ctx);
                    JSValue ln_prop = JS_GetPropertyStr(ctx, cl, "lineNumber");
                    JS_FreeValue(ctx, ln_prop);
                    clear_exception(ctx);
                    JSValue str = JS_ToString(ctx, cl);
                    JS_FreeValue(ctx, str);
                    clear_exception(ctx);

                    size_t lbc_len = 0;
                    uint8_t *lbc = QJS_WriteLazyBytecode(ctx, &lbc_len, cl, 0);
                    if (lbc)
                        js_free(ctx, lbc);
                    else
                        clear_exception(ctx);
                    JS_FreeValue(ctx, cl);
                } else {
                    clear_exception(ctx);
                }
            }
            QJS_ReleaseLazyImage(JS_GetRuntime(ctx), img);
        } else {
            clear_exception(ctx);
        }
    }
}

static void fuzz_release_cb(void *opaque, const uint8_t *buf, size_t len)
{
    int *released = (int *)opaque;
    (void)buf;
    (void)len;
    if (released)
        (*released)++;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    Allocator alloc;
    int ticks = 0;
    int is_qbc_v2 =
        (size >= 4u && data[0] == 'Q' && data[1] == 'B' && data[2] == 'C' && data[3] == 0);
    uint8_t selector = size > 0 ? data[size - 1u] : 0u;

    if (size == 0 || size > 65536u)
        return 0;

    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    if (!rt)
        return 0;
    JS_SetMemoryLimit(rt, 8u * 1024u * 1024u);
    JS_SetMaxStackSize(rt, 128u * 1024u);
    JS_SetInterruptHandler(rt, fuzz_interrupt, &ticks);
    QJS_SetImmutableSource(rt, kFuzzImmutableSource, sizeof(kFuzzImmutableSource) - 1u);

    JSContext *ctx = JS_NewContext(rt);
    if (ctx) {
        /* Path A: Owned JS_ReadObject (legacy .qbc, inline-pc2line, and owned QBC v2). */
        JSValue obj = JS_ReadObject(ctx, data, size, JS_READ_OBJ_BYTECODE);
        if (!JS_IsException(obj)) {
            exercise_deserialized_object(ctx, obj, is_qbc_v2, selector);
            JS_FreeValue(ctx, obj);
        } else {
            clear_exception(ctx);
        }

        /* Path A2: Owned JS_ReadObject with QJS_READ_OBJ_LAZY_METHODS. */
        if (is_qbc_v2 || (data[0] & 3u) == 1u) {
            JSValue lm_obj =
                JS_ReadObject(ctx, data, size, JS_READ_OBJ_BYTECODE | QJS_READ_OBJ_LAZY_METHODS);
            if (!JS_IsException(lm_obj)) {
                exercise_deserialized_object(ctx, lm_obj, is_qbc_v2, selector);
                JS_FreeValue(ctx, lm_obj);
            } else {
                clear_exception(ctx);
            }
        }

        /* Path B: Zero-copy QJS_ReadLazyBytecode (always on QBC v2 magic, plus 25% of other
         * inputs to cover invalid-header rejection and release_fn ownership invariants). */
        if (is_qbc_v2 || (data[0] & 3u) == 0u) {
            int released = 0;
            JSValue lazy_obj = QJS_ReadLazyBytecode(ctx, data, size, fuzz_release_cb, &released, 0);
            if (!JS_IsException(lazy_obj)) {
                exercise_deserialized_object(ctx, lazy_obj, 1, selector);
                JS_FreeValue(ctx, lazy_obj);
            } else {
                clear_exception(ctx);
            }
            QJSLazyBytecodeStats lstats;
            QJS_GetLazyBytecodeStats(rt, &lstats);
            JS_FreeContext(ctx);
            JS_RunGC(rt);
            (void)JS_PurgePropertyIC(rt);
            JS_FreeRuntime(rt);
            STAB_CHECK(released == 1);
            STAB_CHECK(alloc.live == 0);
            STAB_CHECK(alloc.bytes == 0);
            return 0;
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

typedef struct {
    const char *filename;
    uint8_t *data;
    size_t len;
} FuzzSeed;

static void build_corpus_seeds(FuzzSeed out[6])
{
    JSRuntime *rt = JS_NewRuntime();
    STAB_CHECK(rt != NULL);
    QJS_SetImmutableSource(rt, kFuzzImmutableSource, sizeof(kFuzzImmutableSource) - 1u);
    JSContext *ctx = JS_NewContext(rt);
    STAB_CHECK(ctx != NULL);

    JSValue fn = JS_Eval(ctx, kFuzzImmutableSource, sizeof(kFuzzImmutableSource) - 1u, "seed.js",
                         JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    STAB_CHECK(!JS_IsException(fn));

    static const char entry_b_src[] = "function entryB(n) { return [n, n + 1]; } entryB(7);";
    JSValue fn_b = JS_Eval(ctx, entry_b_src, sizeof(entry_b_src) - 1u, "entry_b.js",
                           JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    STAB_CHECK(!JS_IsException(fn_b));

    static const char mod_src[] = "export const base = 19;\n"
                                  "export function compute(x) { return (x + base) * 2; }\n"
                                  "export class Box { method(v) { return v + 1; } }\n";
    JSValue mod = JS_Eval(ctx, mod_src, sizeof(mod_src) - 1u, "seed_mod.mjs",
                          JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    STAB_CHECK(!JS_IsException(mod));

    JSValueConst entries[2] = {fn, fn_b};
    uint32_t entry_ids[2] = {0u, 0u};

    static const char *kNames[6] = {
        "seed_legacy.qbc",           "seed_inline_pc2line.qbc",     "seed_qbc_v2_nested.qbc",
        "seed_qbc_v2_ro_source.qbc", "seed_qbc_v2_multi_entry.qbc", "seed_qbc_v2_module.qbc",
    };
    uint8_t *raw[6];
    size_t lens[6] = {0, 0, 0, 0, 0, 0};

    raw[0] = JS_WriteObject(ctx, &lens[0], fn, JS_WRITE_OBJ_BYTECODE);
    raw[1] = JS_WriteObject(ctx, &lens[1], fn, JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_INLINE_PC2LINE);
    raw[2] = QJS_WriteLazyBytecode(ctx, &lens[2], fn, 0);
    raw[3] = QJS_WriteLazyBytecode(ctx, &lens[3], fn, JS_WRITE_OBJ_SOURCE_OFFSETS);
    raw[4] = QJS_WriteLazyBytecodeEntries(ctx, &lens[4], 2u, entries, entry_ids, 0);
    raw[5] = QJS_WriteLazyBytecode(ctx, &lens[5], mod, 0);

    for (int s = 0; s < 6; ++s) {
        STAB_CHECK(raw[s] != NULL && lens[s] > 0u);
        out[s].filename = kNames[s];
        out[s].len = lens[s];
        out[s].data = (uint8_t *)malloc(lens[s]);
        STAB_CHECK(out[s].data != NULL);
        memcpy(out[s].data, raw[s], lens[s]);
        js_free(ctx, raw[s]);
    }

    JS_FreeValue(ctx, mod);
    JS_FreeValue(ctx, fn_b);
    JS_FreeValue(ctx, fn);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void dump_seeds_to_dir(const char *dir)
{
    FuzzSeed seeds[6];
    build_corpus_seeds(seeds);
    for (int i = 0; i < 6; ++i) {
        char path[512];
        int n = snprintf(path, sizeof(path), "%s/%s", dir, seeds[i].filename);
        STAB_CHECK(n > 0 && (size_t)n < sizeof(path));
        FILE *fp = fopen(path, "wb");
        STAB_CHECK(fp != NULL);
        STAB_CHECK(fwrite(seeds[i].data, 1u, seeds[i].len, fp) == seeds[i].len);
        STAB_CHECK(fclose(fp) == 0);
        free(seeds[i].data);
    }
    printf("FUZZ_BYTECODE_SEEDS_DUMPED dir=%s count=6\n", dir);
}

int main(int argc, char **argv)
{
    int runs = 256;
    for (int i = 1; i < argc - 1; ++i) {
        if (strcmp(argv[i], "--dump-seeds") == 0) {
            dump_seeds_to_dir(argv[i + 1]);
            return 0;
        }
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
            clear_exception(ctx);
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
                clear_exception(ctx);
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

    /* Regression (nightly fuzz + PR #51 audit):
     *   1. JS_ReadObjectTag must reject JS_ATOM_NULL property keys (phantom slot leak).
     *   2. JS_ReadModule (BC_TAG_MODULE = 0x0d) must reject non-bytecode func_obj and
     *      JS_ATOM_NULL module/import/export names.
     *   3. JS_ReadObjectRec must forbid nested BC_TAG_MODULE (0x0d) and
     *      BC_TAG_FUNCTION_BYTECODE (0x0c) inside arbitrary JS containers.
     *   4. Stripped JS_WRITE_OBJ_STRIP_DEBUG fn.fileName (JS_ATOM_NULL) must convert
     *      safely via JS_ToCString without OOB read past rt->atom_array[0]. */
    {
        /* Minimal BC_VERSION=0x1d, checksum=UINT32_MAX, 0 atoms, BC_TAG_OBJECT(8),
         * prop_count=1, atom=0 (JS_ATOM_NULL), value=BC_TAG_OBJECT(8), prop_count=0. */
        static const uint8_t kNullPropObj[] = {
            0x1du, 0xffu, 0xffu, 0xffu, 0xffu, 0x00u, 0x08u, 0x01u, 0x00u, 0x08u, 0x00u,
        };
        /* Minimal BC_TAG_MODULE(0x0d) with valid const module_name atom=2 ("null")
         * and non-bytecode func_obj (BC_TAG_OBJECT(8), 0 props). */
        static const uint8_t kBadModFuncObj[] = {
            0x1du, 0xffu, 0xffu, 0xffu, 0xffu, 0x00u, 0x0du, 0x02u,
            0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x08u, 0x00u,
        };
        /* Gate A-1: BC_TAG_MODULE(0x0d) with module_name = JS_ATOM_NULL(0) + relative
         * import "./dep.mjs" (previously triggered ASan heap-buffer-overflow in strrchr). */
        static const uint8_t kModNullName22[] = {
            0x1du, 0xffu, 0xffu, 0xffu, 0xffu, 0x01u, 0x01u, 0x12u, 0x2eu, 0x2fu, 0x64u,
            0x65u, 0x70u, 0x2eu, 0x6du, 0x6au, 0x73u, 0x0du, 0x00u, 0x01u, 0xe2u, 0x03u,
        };
        /* Gate A-2: BC_TAG_OBJECT(0x08) containing nested BC_TAG_MODULE(0x0d). */
        static const uint8_t kNestedModInObj[] = {
            0x1du, 0xffu, 0xffu, 0xffu, 0xffu, 0x00u, 0x08u, 0x01u, 0x02u,
            0x0du, 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x08u, 0x00u,
        };
        /* Gate A-2: BC_TAG_ARRAY(0x09) containing nested BC_TAG_FUNCTION_BYTECODE(0x0c). */
        static const uint8_t kNestedFuncInArr[] = {
            0x1du, 0xffu, 0xffu, 0xffu, 0xffu, 0x00u, 0x09u, 0x01u, 0x0cu,
        };
        /* Exact 229-byte nightly libFuzzer reproducer (Set -> Module -> Object[JS_ATOM_NULL]). */
        static const uint8_t kNightlyCrash229[] = {
            0x1du, 0xffu, 0xffu, 0xffu, 0xffu, 0x00u, 0x16u, 0x16u, 0x16u, 0x16u, 0x16u, 0x16u,
            0x16u, 0x16u, 0x16u, 0x16u, 0x16u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u,
            0x03u, 0x07u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x05u, 0x05u, 0x05u,
            0x05u, 0x0du, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u,
            0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x48u, 0x05u, 0x05u, 0x4eu, 0xb5u, 0x54u, 0xe1u,
            0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x08u, 0x05u, 0x05u, 0x40u, 0x05u,
            0x05u, 0x05u, 0x05u, 0x05u, 0x03u, 0x03u, 0x03u, 0x0au, 0x03u, 0x03u, 0x03u, 0x03u,
            0x03u, 0x03u, 0x0bu, 0x0bu, 0x0bu, 0x0bu, 0x0bu, 0x00u, 0x15u, 0x08u, 0x08u, 0x00u,
            0x08u, 0x00u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u,
            0x03u, 0x03u, 0x0bu, 0x09u, 0x03u, 0x03u, 0x03u, 0x0bu, 0x0bu, 0x0bu, 0x03u, 0x03u,
            0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u,
            0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u,
            0x03u, 0x02u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x02u, 0x03u,
            0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x03u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u,
            0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u,
            0x01u, 0x01u, 0x01u, 0x01u, 0x03u, 0x03u, 0x0bu, 0x03u, 0x03u, 0x03u, 0x03u, 0x05u,
            0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x05u, 0x99u, 0x05u,
            0x05u, 0x05u, 0x05u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u,
            0x01u, 0x01u, 0x01u, 0x03u, 0x00u, 0x00u, 0x00u, 0xb8u, 0xefu, 0x00u, 0x2du, 0xc0u,
        };
        const struct {
            const uint8_t *data;
            size_t len;
        } bad_cases[] = {
            {kNullPropObj, sizeof(kNullPropObj)},
            {kBadModFuncObj, sizeof(kBadModFuncObj)},
            {kModNullName22, sizeof(kModNullName22)},
            {kNestedModInObj, sizeof(kNestedModInObj)},
            {kNestedFuncInArr, sizeof(kNestedFuncInArr)},
            {kNightlyCrash229, sizeof(kNightlyCrash229)},
        };
        Allocator alloc;
        memset(&alloc, 0, sizeof(alloc));
        JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
        STAB_CHECK(rt != NULL);
        JSContext *ctx = JS_NewContext(rt);
        STAB_CHECK(ctx != NULL);
        for (size_t ci = 0; ci < sizeof(bad_cases) / sizeof(bad_cases[0]); ++ci) {
            JSValue v =
                JS_ReadObject(ctx, bad_cases[ci].data, bad_cases[ci].len, JS_READ_OBJ_BYTECODE);
            STAB_CHECK(JS_IsException(v));
            clear_exception(ctx);
        }
        /* Stripped-debug fn.fileName (JS_ATOM_NULL) must yield valid empty C string. */
        {
            const char *src_fn = "(function f() { return 42; })";
            JSValue compiled =
                JS_Eval(ctx, src_fn, strlen(src_fn), "strip.js", JS_EVAL_FLAG_COMPILE_ONLY);
            STAB_CHECK(!JS_IsException(compiled));
            size_t bc_len = 0;
            uint8_t *bc = JS_WriteObject(ctx, &bc_len, compiled,
                                         JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_DEBUG);
            STAB_CHECK(bc != NULL && bc_len > 0);
            JS_FreeValue(ctx, compiled);
            JSValue loaded = JS_ReadObject(ctx, bc, bc_len, JS_READ_OBJ_BYTECODE);
            js_free(ctx, bc);
            STAB_CHECK(!JS_IsException(loaded));
            JSValue fn = JS_EvalFunction(ctx, loaded);
            STAB_CHECK(!JS_IsException(fn));
            JSValue fname = JS_GetPropertyStr(ctx, fn, "fileName");
            STAB_CHECK(!JS_IsException(fname));
            const char *cstr = JS_ToCString(ctx, fname);
            STAB_CHECK(cstr != NULL && strlen(cstr) == 0);
            JS_FreeCString(ctx, cstr);
            JS_FreeValue(ctx, fname);
            JS_FreeValue(ctx, fn);
        }
        /* Trusted QBC v2 + QJS_READ_OBJ_LAZY_METHODS + QJS_DefineLazyGlobal -> JIT warmup & GC. */
        {
            const char *lazy_src = "class LazyCalc {\n"
                                   "  constructor(base) { this.base = base; }\n"
                                   "  step(n) {\n"
                                   "    let s = this.base;\n"
                                   "    for (let i = 0; i < n; i++) s = (s + i * 2) | 0;\n"
                                   "    return s;\n"
                                   "  }\n"
                                   "}\n"
                                   "globalThis.__lazyCalcRun = function(n) {\n"
                                   "  const c = new LazyCalc(7);\n"
                                   "  return c.step(n);\n"
                                   "};\n"
                                   "globalThis.__lazyTailSum = function tailSum(n, acc) {\n"
                                   "  'use strict';\n"
                                   "  return n <= 0 ? acc : tailSum(n - 1, (acc + n) | 0);\n"
                                   "};\n"
                                   "globalThis.__lazyClosureProbe = function(x) {\n"
                                   "  const f = () => x + 1;\n"
                                   "  const n = Object.keys({ a: x, b: x + 1 }).length;\n"
                                   "  const st = new Error('p').stack;\n"
                                   "  return f() + n + (st && st.length > 0 ? 1 : 0);\n"
                                   "};\n";
            JSValue compiled = JS_Eval(ctx, lazy_src, strlen(lazy_src), "lazy_methods.js",
                                       JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
            STAB_CHECK(!JS_IsException(compiled));
            size_t bc_len = 0;
            uint8_t *bc = QJS_WriteLazyBytecode(ctx, &bc_len, compiled, 0);
            STAB_CHECK(bc != NULL && bc_len > 0);
            JS_FreeValue(ctx, compiled);
            JSValue loaded =
                JS_ReadObject(ctx, bc, bc_len, JS_READ_OBJ_BYTECODE | QJS_READ_OBJ_LAZY_METHODS);
            js_free(ctx, bc);
            STAB_CHECK(!JS_IsException(loaded));
            JSValue ev = JS_EvalFunction(ctx, loaded);
            STAB_CHECK(!JS_IsException(ev));
            JS_FreeValue(ctx, ev);

            const char *loader_src = "(function() { return function(x) { return x * 3 + 1; }; })";
            JSValue loader_comp = JS_Eval(ctx, loader_src, strlen(loader_src), "lazy_global.js",
                                          JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
            STAB_CHECK(!JS_IsException(loader_comp));
            size_t lbc_len = 0;
            uint8_t *lbc = QJS_WriteLazyBytecode(ctx, &lbc_len, loader_comp, 0);
            STAB_CHECK(lbc != NULL && lbc_len > 0);
            JS_FreeValue(ctx, loader_comp);
            JSValue loader_loaded = JS_ReadObject(ctx, lbc, lbc_len, JS_READ_OBJ_BYTECODE);
            js_free(ctx, lbc);
            STAB_CHECK(!JS_IsException(loader_loaded));
            JSValue loader_fn = JS_EvalFunction(ctx, loader_loaded);
            STAB_CHECK(JS_IsFunction(ctx, loader_fn));
            JSAtom g_atom = JS_NewAtom(ctx, "__qbcLazyGlobalFn");
            STAB_CHECK(QJS_DefineLazyGlobal(ctx, g_atom, loader_fn,
                                            JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE) == 1);
            JS_FreeAtom(ctx, g_atom);
            JS_FreeValue(ctx, loader_fn);

            const char *hot_call =
                "let acc = 0;\n"
                "for (let k = 0; k < 25; k++) acc += __lazyCalcRun(10) + __qbcLazyGlobalFn(k) + __lazyTailSum(30, 0) + __lazyClosureProbe(k);\n"
                "acc;\n";
            JSValue hres =
                JS_Eval(ctx, hot_call, strlen(hot_call), "lazy_hot.js", JS_EVAL_TYPE_GLOBAL);
            STAB_CHECK(!JS_IsException(hres));
            int32_t hv = 0;
            STAB_CHECK(JS_ToInt32(ctx, &hv, hres) == 0 && hv == 15375);
            JS_FreeValue(ctx, hres);

            /* Also exercise top-level C JS_Call -> tjit_try_exec -> self_tco_lbl under Valgrind. */
            JSValue gobj = JS_GetGlobalObject(ctx);
            JSValue tail_fn = JS_GetPropertyStr(ctx, gobj, "__lazyTailSum");
            STAB_CHECK(JS_IsFunction(ctx, tail_fn));
            for (int k = 0; k < 8; k++) {
                JSValue targs[2] = {JS_NewInt32(ctx, 30), JS_NewInt32(ctx, k)};
                JSValue tres = JS_Call(ctx, tail_fn, JS_UNDEFINED, 2, targs);
                STAB_CHECK(!JS_IsException(tres));
                int32_t tv = 0;
                STAB_CHECK(JS_ToInt32(ctx, &tv, tres) == 0 && tv == 465 + k);
                JS_FreeValue(ctx, tres);
            }
            JS_FreeValue(ctx, tail_fn);
            JS_FreeValue(ctx, gobj);
        }
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JS_FreeRuntime(rt);
        STAB_CHECK(alloc.live == 0);
        STAB_CHECK(alloc.bytes == 0);

        for (size_t ci = 0; ci < sizeof(bad_cases) / sizeof(bad_cases[0]); ++ci)
            LLVMFuzzerTestOneInput(bad_cases[ci].data, bad_cases[ci].len);
    }

    /* Seed with valid legacy, inline-pc2line, QBC v2 nested, QBC v2 ro-source, QBC v2
     * multi-entry, and QBC v2 ES module bytecode blobs: first run each unmutated (confirming full
     * lazy materialization), then mutate and truncate. */
    FuzzSeed seeds[6];
    build_corpus_seeds(seeds);
    for (int s = 0; s < 6; ++s)
        LLVMFuzzerTestOneInput(seeds[s].data, seeds[s].len);

    uint8_t buf[2048];
    uint32_t rng = 0x51A7F00Du;
    for (int r = 0; r < runs; ++r) {
        size_t len;
        int seed_idx = (r / 2) % 6;
        if (r % 2 == 0 && seeds[seed_idx].len <= sizeof(buf)) {
            len = seeds[seed_idx].len;
            memcpy(buf, seeds[seed_idx].data, len);
            int muts = 1 + (int)(next_u32(&rng) % 5u);
            for (int m = 0; m < muts; ++m) {
                /* Preserve 4-byte QBC\0 header on half of QBC v2 mutations so deep
                 * qjs_lazy_materialize_func() paths are heavily exercised. */
                size_t min_idx = (seed_idx >= 2 && (r & 2) == 0 && len > 4u) ? 4u : 0u;
                size_t idx = min_idx + (next_u32(&rng) % (len - min_idx));
                buf[idx] ^= (uint8_t)(next_u32(&rng) & 0xFFu);
            }
            if (r % 6 == 0 && len > 4u)
                len = 1u + (next_u32(&rng) % (len - 1u));
        } else {
            len = 1u + (next_u32(&rng) % 128u);
            for (size_t j = 0; j < len; ++j)
                buf[j] = (uint8_t)(next_u32(&rng) & 0xFFu);
        }
        LLVMFuzzerTestOneInput(buf, len);
    }

    for (int s = 0; s < 6; ++s)
        free(seeds[s].data);
    printf("FUZZ_BYTECODE_READ_OK runs=%d live=0 bytes=0\n", runs);
    return 0;
}
#endif
