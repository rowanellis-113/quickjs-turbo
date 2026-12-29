/* Bytecode serialization round-trip equivalence + corrupted-bytecode resilience test.
 * Verifies JS_WriteObject -> JS_ReadObject -> JS_EvalFunction produces identical results
 * to direct JS_Eval across ES2023+ features, and that truncated/bit-flipped bytecode
 * buffers never crash or leak allocations. MIT. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "../native_oom_allocator.h"
#include "stability_check.h"

static const char *const ROUNDTRIP_PROGRAMS[] = {
    /* 1. Classes, #private fields/methods, inheritance, static init */
    "'use strict';\n"
    "class Base { #a; constructor(a) { this.#a = a; } baseVal() { return this.#a; } }\n"
    "class Sub extends Base {\n"
    "  static factor = 3;\n"
    "  #b;\n"
    "  constructor(a, b) { super(a); this.#b = b; }\n"
    "  #mul(x) { return x * Sub.factor; }\n"
    "  calc() { return this.baseVal() + this.#mul(this.#b); }\n"
    "}\n"
    "String(new Sub(7, 5).calc());\n",

    /* 2. Generators, yield*, try/finally */
    "function* genA() { yield 1; yield 2; return 10; }\n"
    "function* genB() { let r; try { r = yield* genA(); yield r + 5; } finally { /* ok */ } }\n"
    "JSON.stringify([...genB()]);\n",

    /* 3. Proxy + Reflect invariants */
    "const log = [];\n"
    "const p = new Proxy({ a: 1, b: 2 }, {\n"
    "  get(t, k, r) { log.push('g:' + String(k)); return Reflect.get(t, k, r); },\n"
    "  set(t, k, v, r) { log.push('s:' + String(k)); return Reflect.set(t, k, v, r); }\n"
    "});\n"
    "p.c = p.a + p.b;\n"
    "JSON.stringify([p.c, log]);\n",

    /* 4. Unicode RegExp, named groups, lookbehind, replace */
    "const re = /(?<=#)(?<tag>[\\p{L}0-9_]+)=(?<num>\\d+)/gu;\n"
    "const out = [];\n"
    "for (const m of '#alpha=12 #beta_2=34'.matchAll(re)) out.push(m.groups.tag + ':' + m.groups.num);\n"
    "out.join('|');\n",

    /* 5. BigInt + TypedArray + DataView */
    "const buf = new ArrayBuffer(16);\n"
    "const dv = new DataView(buf);\n"
    "dv.setBigUint64(0, 0x0102030405060708n, false);\n"
    "dv.setInt32(8, -123456, true);\n"
    "const u8 = new Uint8Array(buf);\n"
    "dv.getBigUint64(0, false).toString(16) + ':' + dv.getInt32(8, true) + ':' + u8[0];\n",

    /* 6. Destructuring, rest/spread, default params, closures */
    "function pack(a = 10, { x: [b, ...rest] = [2, 3, 4] } = {}) {\n"
    "  return () => a + b + rest.reduce((p, q) => p + q, 0);\n"
    "}\n"
    "String(pack()() + pack(1, { x: [5, 6, 7] })());\n",

    /* 7. JSON.stringify shape cache + Date + custom toJSON + replacer */
    "const d = new Date('2026-12-06T00:00:00.000Z');\n"
    "const c = { v: 9, toJSON() { return { wrapped: this.v * 2 }; } };\n"
    "JSON.stringify([{ d, c, n: -0, u: undefined }], (k, v) => k === 'wrapped' ? v + 1 : v);\n",

    /* 8. Map, Set, Symbol, property enumeration order */
    "const sym = Symbol('s');\n"
    "const o = { b: 1, 2: 'two', a: 3, 0: 'zero', [sym]: 99 };\n"
    "const m = new Map([[o, 42], ['k', 7]]);\n"
    "const s = new Set([3, 1, 2, 1]);\n"
    "JSON.stringify([Reflect.ownKeys(o).map(String), m.get(o), [...s]]);\n",
};

static char *eval_to_owned_string(JSContext *ctx, JSValue v)
{
    STAB_CHECK(!JS_IsException(v));
    const char *s = JS_ToCString(ctx, v);
    STAB_CHECK(s != NULL);
    size_t n = strlen(s);
    char *copy = (char *)malloc(n + 1);
    STAB_CHECK(copy != NULL);
    memcpy(copy, s, n + 1);
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, v);
    return copy;
}

static uint32_t xorshift32(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

int main(void)
{
    Allocator alloc;
    memset(&alloc, 0, sizeof(alloc));
    JSRuntime *rt = JS_NewRuntime2(&functions, &alloc);
    STAB_CHECK(rt != NULL);
    JS_SetMemoryLimit(rt, 16u * 1024u * 1024u);
    JS_SetMaxStackSize(rt, 256u * 1024u);

    const size_t n_progs = sizeof(ROUNDTRIP_PROGRAMS) / sizeof(ROUNDTRIP_PROGRAMS[0]);
    uint8_t *sample_bc = NULL;
    size_t sample_bc_len = 0;
    uint8_t *sample_qbc = NULL;
    size_t sample_qbc_len = 0;

    for (size_t i = 0; i < n_progs; ++i) {
        const char *src = ROUNDTRIP_PROGRAMS[i];
        size_t len = strlen(src);

        /* Direct source evaluation */
        JSContext *ctx1 = JS_NewContext(rt);
        STAB_CHECK(ctx1 != NULL);
        JSValue v1 = JS_Eval(ctx1, src, len, "rt_src.js", JS_EVAL_TYPE_GLOBAL);
        char *out1 = eval_to_owned_string(ctx1, v1);
        JS_FreeContext(ctx1);

        /* Compile -> legacy .qbc, inline-pc2line .qbc, and QBC v2 lazy container */
        JSContext *ctx2 = JS_NewContext(rt);
        STAB_CHECK(ctx2 != NULL);
        JSValue fn =
            JS_Eval(ctx2, src, len, "rt_src.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        STAB_CHECK(!JS_IsException(fn));
        size_t bc_len = 0;
        uint8_t *bc = JS_WriteObject(ctx2, &bc_len, fn, JS_WRITE_OBJ_BYTECODE);
        size_t ibc_len = 0;
        uint8_t *ibc =
            JS_WriteObject(ctx2, &ibc_len, fn, JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_INLINE_PC2LINE);
        size_t qbc_len = 0;
        uint8_t *qbc = QJS_WriteLazyBytecode(ctx2, &qbc_len, fn, 0);
        JS_FreeValue(ctx2, fn);
        STAB_CHECK(bc != NULL && bc_len > 0);
        STAB_CHECK(ibc != NULL && ibc_len > 0);
        STAB_CHECK(qbc != NULL && qbc_len > 0);

        if (i == 0) {
            sample_bc = (uint8_t *)malloc(bc_len);
            STAB_CHECK(sample_bc != NULL);
            memcpy(sample_bc, bc, bc_len);
            sample_bc_len = bc_len;

            sample_qbc = (uint8_t *)malloc(qbc_len);
            STAB_CHECK(sample_qbc != NULL);
            memcpy(sample_qbc, qbc, qbc_len);
            sample_qbc_len = qbc_len;
        }

        /* 1) Legacy wire JS_ReadObject */
        JSContext *ctx3 = JS_NewContext(rt);
        STAB_CHECK(ctx3 != NULL);
        JSValue loaded = JS_ReadObject(ctx3, bc, bc_len, JS_READ_OBJ_BYTECODE);
        js_free(ctx2, bc);
        STAB_CHECK(!JS_IsException(loaded));
        char *out2 = eval_to_owned_string(ctx3, JS_EvalFunction(ctx3, loaded));
        JS_FreeContext(ctx3);

        /* 2) Inline-pc2line wire JS_ReadObject */
        JSContext *ctx4 = JS_NewContext(rt);
        STAB_CHECK(ctx4 != NULL);
        JSValue iloaded = JS_ReadObject(ctx4, ibc, ibc_len, JS_READ_OBJ_BYTECODE);
        js_free(ctx2, ibc);
        STAB_CHECK(!JS_IsException(iloaded));
        char *out3 = eval_to_owned_string(ctx4, JS_EvalFunction(ctx4, iloaded));
        JS_FreeContext(ctx4);

        /* 3) QBC v2 zero-copy QJS_ReadLazyBytecode + owned-copy JS_ReadObject interop */
        uint8_t *qbc_copy = (uint8_t *)malloc(qbc_len);
        STAB_CHECK(qbc_copy != NULL);
        memcpy(qbc_copy, qbc, qbc_len);
        js_free(ctx2, qbc);
        JS_FreeContext(ctx2);

        JSContext *ctx5 = JS_NewContext(rt);
        STAB_CHECK(ctx5 != NULL);
        JSValue lloaded = QJS_ReadLazyBytecode(ctx5, qbc_copy, qbc_len, NULL, NULL, 0);
        STAB_CHECK(!JS_IsException(lloaded));
        char *out4 = eval_to_owned_string(ctx5, JS_EvalFunction(ctx5, lloaded));
        JS_FreeContext(ctx5);

        JSContext *ctx6 = JS_NewContext(rt);
        STAB_CHECK(ctx6 != NULL);
        JSValue cloaded = JS_ReadObject(ctx6, qbc_copy, qbc_len, JS_READ_OBJ_BYTECODE);
        free(qbc_copy);
        STAB_CHECK(!JS_IsException(cloaded));
        char *out5 = eval_to_owned_string(ctx6, JS_EvalFunction(ctx6, cloaded));
        JS_FreeContext(ctx6);

        if (strcmp(out1, out2) != 0 || strcmp(out1, out3) != 0 || strcmp(out1, out4) != 0 ||
            strcmp(out1, out5) != 0) {
            fprintf(stderr,
                    "ROUNDTRIP_MISMATCH case=%zu\nsrc=%s\nbc=%s\nibc=%s\nqbc_lazy=%s\nqbc_ro=%s\n",
                    i, out1, out2, out3, out4, out5);
            abort();
        }
        free(out1);
        free(out2);
        free(out3);
        free(out4);
        free(out5);
    }

    /* Unified QBC v2 ES Module roundtrip (QJS_WriteLazyBytecode, JS_WriteObject(QJS_WRITE_OBJ_LAZY),
     * and QJS_READ_OBJ_STATIC_BUF zero-copy read). */
    {
        static const char mod_src[] =
            "export function mulAdd(a, b, c) { return a * b + c; }\n"
            "export class Counter { bump(n) { return mulAdd(n, 3, 6); } }\n"
            "export const value = (new Counter()).bump(12);\n";
        JSContext *wm = JS_NewContext(rt);
        STAB_CHECK(wm != NULL);
        JSValue compiled = JS_Eval(wm, mod_src, sizeof(mod_src) - 1, "rt_mod.mjs",
                                   JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        STAB_CHECK(!JS_IsException(compiled));
        size_t mlen = 0;
        uint8_t *mbuf =
            JS_WriteObject(wm, &mlen, compiled, JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY);
        JS_FreeValue(wm, compiled);
        STAB_CHECK(mbuf != NULL && mlen > 32 && memcmp(mbuf, "QBC\0\2\0\0\0", 8) == 0 &&
                   (mbuf[9] & 1u) == 1u);
        uint8_t *mcopy = (uint8_t *)malloc(mlen);
        STAB_CHECK(mcopy != NULL);
        memcpy(mcopy, mbuf, mlen);
        js_free(wm, mbuf);
        JS_FreeContext(wm);

        JSContext *rm = JS_NewContext(rt);
        STAB_CHECK(rm != NULL);
        JSValue loaded =
            JS_ReadObject(rm, mcopy, mlen, JS_READ_OBJ_BYTECODE | QJS_READ_OBJ_STATIC_BUF);
        STAB_CHECK(!JS_IsException(loaded) && JS_VALUE_GET_TAG(loaded) == JS_TAG_MODULE);
        STAB_CHECK(JS_ResolveModule(rm, loaded) == 0);
        JSValue ev = JS_EvalFunction(rm, JS_DupValue(rm, loaded));
        STAB_CHECK(!JS_IsException(ev));
        JS_FreeValue(rm, ev);
        JSValue ns = JS_GetModuleNamespace(rm, JS_VALUE_GET_PTR(loaded));
        JSValue v = JS_GetPropertyStr(rm, ns, "value");
        int32_t iv = 0;
        STAB_CHECK(JS_ToInt32(rm, &iv, v) == 0 && iv == 42);
        JS_FreeValue(rm, v);
        JS_FreeValue(rm, ns);
        JS_FreeValue(rm, loaded);
        JS_FreeContext(rm);
        free(mcopy);
    }

    /* Corrupted & truncated bytecode resilience sweep (200 deterministic mutations across
     * legacy .qbc and QBC v2 containers via both JS_ReadObject and QJS_ReadLazyBytecode). */
    STAB_CHECK(sample_bc != NULL && sample_bc_len > 16);
    STAB_CHECK(sample_qbc != NULL && sample_qbc_len > 32);
    size_t max_sample_len = sample_bc_len > sample_qbc_len ? sample_bc_len : sample_qbc_len;
    uint8_t *mut = (uint8_t *)malloc(max_sample_len);
    STAB_CHECK(mut != NULL);
    uint32_t rng = 0x20261206u;
    int corrupt_tested = 0;

    JSContext *cctx = JS_NewContext(rt);
    STAB_CHECK(cctx != NULL);
    for (int t = 0; t < 200; ++t) {
        const uint8_t *base = (t & 1) ? sample_qbc : sample_bc;
        size_t base_len = (t & 1) ? sample_qbc_len : sample_bc_len;
        size_t mlen = base_len;
        memcpy(mut, base, base_len);
        if (t < 40) {
            /* Systematic truncations */
            mlen = (size_t)t < base_len ? (size_t)t : base_len / 2;
        } else if (t < 140) {
            /* Targeted header/body bit flips */
            int flips = 1 + (int)(xorshift32(&rng) % 4u);
            for (int f = 0; f < flips; ++f) {
                size_t pos = xorshift32(&rng) % mlen;
                mut[pos] ^= (uint8_t)(1u << (xorshift32(&rng) & 7u));
            }
        } else {
            /* Random byte garbage */
            mlen = 1 + (xorshift32(&rng) % 96u);
            if (mlen > base_len)
                mlen = base_len;
            for (size_t j = 0; j < mlen; ++j)
                mut[j] = (uint8_t)(xorshift32(&rng) & 0xFFu);
        }
        JSValue loaded = (t & 2) ? QJS_ReadLazyBytecode(cctx, mut, mlen, NULL, NULL, 0)
                                 : JS_ReadObject(cctx, mut, mlen, JS_READ_OBJ_BYTECODE);
        if (JS_IsException(loaded)) {
            JSValue exc = JS_GetException(cctx);
            JS_FreeValue(cctx, exc);
        } else {
            JS_FreeValue(cctx, loaded);
        }
        ++corrupt_tested;
    }
    JS_FreeContext(cctx);
    free(mut);
    free(sample_bc);
    free(sample_qbc);

    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeRuntime(rt);

    STAB_CHECK(alloc.live == 0);
    STAB_CHECK(alloc.bytes == 0);

    printf("STABILITY_BYTECODE_ROUNDTRIP_OK programs=%zu corrupt_cases=%d live=0 bytes=0\n",
           n_progs, corrupt_tested);
    return 0;
}
