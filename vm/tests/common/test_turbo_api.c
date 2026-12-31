/* Comprehensive verification of QuickJS-Turbo explicit C API (P0/P1/P2):
 * - P0.1: Decoupled own_bytecode tail OFF with native Property IC ON (PIC-only)
 * - P0.2: Low-bit tagged warmup lazy IC allocation + JS_PurgePropertyIC(rt)
 * - P1.3: Explicit QJS_SetTurboDefaults / JS_SetRuntimeTurboOptions without getenv races
 * - P2.7: Structured read-only QJS_GetTurboInfo(rt, &info) diagnostics */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "quickjs-turbo.h"
#include "quickjs-turbo-debug.h"
#include "quickjs.h"
#include <assert.h>
#include <locale.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static JSValue eval_val(JSContext *ctx, const char *code, const char *filename)
{
    return JS_Eval(ctx, code, strlen(code), filename, JS_EVAL_TYPE_GLOBAL);
}

static int32_t eval_int32(JSContext *ctx, const char *code, const char *filename)
{
    JSValue val = eval_val(ctx, code, filename);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "eval_int32 EXCEPTION in %s: %s\n", filename, s ? s : "(null)");
        if (s)
            JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        assert(0);
    }
    int32_t out = 0;
    assert(JS_ToInt32(ctx, &out, val) == 0);
    JS_FreeValue(ctx, val);
    return out;
}

#if !defined(__wasi__)
static void test_set_env_var(const char *name, const char *value)
{
#if defined(_WIN32)
    assert(_putenv_s(name, value ? value : "") == 0);
#else
    assert((value ? setenv(name, value, 1) : unsetenv(name)) == 0);
#endif
}
#endif

static void test_process_info_and_defaults(void)
{
    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(NULL, &info) == 0);
    assert(info.struct_size == sizeof(QJSTurboInfo));
    assert(info.backend_name != NULL && info.backend_name[0] != '\0');

#if !defined(__wasi__)
    /* QJT-1213-01: QJS_PROPERTY_IC_WARMUP must reject negative/non-numeric
     * inputs (falling back to 0) instead of wrapping via strtoul to 2047. */
    if (info.property_ic_compiled) {
        const char *prev_env = getenv("QJS_PROPERTY_IC_WARMUP");
        char saved[64];
        int had_prev = 0;
        if (prev_env) {
            snprintf(saved, sizeof(saved), "%s", prev_env);
            had_prev = 1;
        }
        const struct {
            const char *val;
            uint32_t expected;
        } cases[] = {
            {NULL, 0u},
            {"", 0u},
            {"-1", 0u},
            {"-5", 0u},
            {" -1", 0u},
            {"+10", 0u},
            {"abc", 0u},
            {"10x", 0u},
            {"0", 0u},
            {"100", 100u},
            {"2047", QJS_TURBO_PROPERTY_IC_WARMUP_MAX},
            {"5000", QJS_TURBO_PROPERTY_IC_WARMUP_MAX},
            {"999999999999999999999999999999", QJS_TURBO_PROPERTY_IC_WARMUP_MAX},
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            test_set_env_var("QJS_PROPERTY_IC_WARMUP", cases[i].val);
            QJSTurboInfo env_info = {0};
            assert(QJS_GetTurboInfo(NULL, &env_info) == 0);
            assert(env_info.property_ic_warmup == cases[i].expected);
        }
        test_set_env_var("QJS_PROPERTY_IC_WARMUP", had_prev ? saved : NULL);
    }
#endif

    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    assert(opts.struct_size == sizeof(QJSTurboOptions));
    assert(opts.property_ic == QJS_TURBO_DEFAULT);
    assert(opts.own_bytecode_tail == QJS_TURBO_DEFAULT);
    assert(opts.property_ic_warmup == -1);

    /* Reject malformed struct_size cleanly. */
    QJSTurboOptions bad = opts;
    bad.struct_size = 4;
    assert(QJS_SetTurboDefaults(&bad) != 0);

    /* QJT-1213-03: Reject property_ic_warmup < QJS_TURBO_DEFAULT (-1) in both
     * QJS_SetTurboDefaults and JS_SetRuntimeTurboOptions without mutating state. */
    bad = opts;
    bad.property_ic_warmup = -2;
    assert(QJS_SetTurboDefaults(&bad) == -1);
    bad.property_ic_warmup = INT32_MIN;
    assert(QJS_SetTurboDefaults(&bad) == -1);
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        QJSTurboOptions ok_rt;
        QJS_TurboOptionsInit(&ok_rt);
        ok_rt.property_ic_warmup = 77;
        assert(JS_SetRuntimeTurboOptions(rt, &ok_rt) == 0);
        bad = opts;
        bad.property_ic_warmup = -2;
        assert(JS_SetRuntimeTurboOptions(rt, &bad) == -1);
        bad.property_ic_warmup = INT32_MIN;
        assert(JS_SetRuntimeTurboOptions(rt, &bad) == -1);
        QJSTurboInfo rt_info = {0};
        assert(QJS_GetTurboInfo(rt, &rt_info) == 0);
        if (rt_info.property_ic_compiled)
            assert(rt_info.property_ic_warmup == 77u);
        JS_FreeRuntime(rt);
    }

    QJSTurboOptions got;
    QJS_GetTurboDefaults(&got);
    assert(got.struct_size == sizeof(QJSTurboOptions));
    assert(got.property_ic_warmup == QJS_TURBO_DEFAULT);
    assert(QJS_GetTurboInfo(NULL, NULL) != 0);

    printf("TURBO_INFO backend=%s id=%d pic_compiled=%d tail_on=%d pregen=%d\n", info.backend_name,
           (int)info.backend, info.property_ic_compiled, info.own_bytecode_tail_on,
           info.pregenerated_asm);
}

static void test_pic_only_no_tail_mode(void)
{
    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.own_bytecode_tail = QJS_TURBO_OFF;
    opts.property_ic = QJS_TURBO_ON;
    opts.property_ic_warmup = 0;
    assert(QJS_SetTurboDefaults(&opts) == 0);

    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.own_bytecode_tail_on == 0);
    if (info.property_ic_compiled)
        assert(info.property_ic_enabled == 1);

    /* Exercise own-property get, method get (get_field2), prototype lookup,
     * missing property, property replace, shape transition, megamorphic site,
     * exotic array receiver, and GC while tail copy is disabled. */
    const char *src =
        "(function() {"
        "  function Proto() {}"
        "  Proto.prototype.base = 7;"
        "  Proto.prototype.add = function(v) { return this.x + this.y + this.base + v; };"
        "  function makeObj(a, b) { var o = new Proto(); o.x = a; o.y = b; return o; }"
        "  function run(o) {"
        "    var m = o.missing === undefined ? 1 : 0;"
        "    o.x = o.x + 1;"
        "    return o.add(m);"
        "  }"
        "  var sum = 0;"
        "  for (var i = 0; i < 60; i++) {"
        "    var o = makeObj(i, i * 2);"
        "    sum += run(o);"
        "  }"
        "  /* Transition + polymorphic + megamorphic + exotic array */"
        "  function getA(obj) { return obj.a; }"
        "  var objs = ["
        "    {a:1}, {b:0,a:2}, {c:0,b:0,a:3}, {d:0,c:0,b:0,a:4},"
        "    {e:0,d:0,c:0,b:0,a:5}, {f:0,e:0,d:0,c:0,b:0,a:6}"
        "  ];"
        "  for (var k = 0; k < 20; k++) {"
        "    for (var j = 0; j < objs.length; j++) sum += getA(objs[j]);"
        "  }"
        "  var arr = [10, 20, 30];"
        "  function arrLen(a) { return a.length; }"
        "  for (var n = 0; n < 20; n++) sum += arrLen(arr);"
        "  return sum;"
        "})()";
    int32_t res = eval_int32(ctx, src, "pic_only.js");
    /* sum1 = sum_{i=0..59} ((i+1) + 2i + 7 + 1) = sum(3i + 9) = 3*1770 + 540 = 5850
     * sum2 = 20 * (1+2+3+4+5+6) = 420
     * sum3 = 20 * 3 = 60
     * total = 6330 */
    assert(res == 6330);

    if (info.property_ic_compiled) {
        assert(QJS_GetTurboInfo(rt, &info) == 0);
        assert(info.property_ic_slab_count > 0);
        assert(info.property_ic_bytes > 0);
    }

    JS_RunGC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_warmup_and_purge(void)
{
    QJSTurboOptions defaults;
    QJS_TurboOptionsInit(&defaults);
    defaults.own_bytecode_tail = QJS_TURBO_OFF;
    defaults.property_ic = QJS_TURBO_ON;
    defaults.property_ic_warmup = 0;
    assert(QJS_SetTurboDefaults(&defaults) == 0);

    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);

    /* Configure per-runtime warmup=12 explicitly via C API. */
    QJSTurboOptions rt_opts;
    QJS_TurboOptionsInit(&rt_opts);
    rt_opts.property_ic_warmup = 12;
    assert(JS_SetRuntimeTurboOptions(rt, &rt_opts) == 0);

    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    if (!info.property_ic_compiled) {
        assert(JS_PurgePropertyIC(rt) == 0);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return;
    }
    assert(info.property_ic_enabled == 1);
    assert(info.property_ic_warmup == 12);
    assert(info.property_ic_slab_count == 0);
    assert(info.property_ic_bytes == 0);

    const char *setup = "globalThis.readX = function(o) { return o.x + o.y; };"
                        "globalThis.pt = { x: 10, y: 32 };"
                        "0;";
    assert(eval_int32(ctx, setup, "warmup_setup.js") == 0);

    /* 5 calls -> 10 property accesses < 12 warmup threshold => 0 slabs! */
    const char *cold_loop =
        "(function(){ var s = 0; for (var i = 0; i < 5; i++) s += readX(pt); return s; })()";
    assert(eval_int32(ctx, cold_loop, "warmup_cold.js") == 210);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.property_ic_slab_count == 0);
    assert(info.property_ic_bytes == 0);

    /* 20 more calls -> exceeds 12 warmup threshold => slab allocated! */
    const char *hot_loop =
        "(function(){ var s = 0; for (var i = 0; i < 20; i++) s += readX(pt); return s; })()";
    assert(eval_int32(ctx, hot_loop, "warmup_hot.js") == 840);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.property_ic_slab_count > 0);
    assert(info.property_ic_bytes > 0);
    size_t bytes_before_purge = info.property_ic_bytes;

    /* Purge idle IC slabs and verify complete reclamation. */
    size_t freed = JS_PurgePropertyIC(rt);
    assert(freed >= bytes_before_purge);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.property_ic_slab_count == 0);
    assert(info.property_ic_bytes == 0);

    /* Second purge on empty list returns 0. */
    assert(JS_PurgePropertyIC(rt) == 0);

    /* Re-warming after purge works identically and allocates fresh slab. */
    assert(eval_int32(ctx, hot_loop, "warmup_reheat.js") == 840);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.property_ic_slab_count > 0);
    assert(info.property_ic_bytes > 0);

    JS_RunGC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_per_runtime_isolation(void)
{
    /* Verify two runtimes in the same process maintain independent warmup/IC state
     * without any environment variable mutation. */
    QJSTurboOptions def;
    QJS_TurboOptionsInit(&def);
    def.property_ic = QJS_TURBO_ON;
    def.property_ic_warmup = 0;
    assert(QJS_SetTurboDefaults(&def) == 0);

    JSRuntime *rt_eager = JS_NewRuntime();
    JSRuntime *rt_lazy = JS_NewRuntime();
    assert(rt_eager != NULL && rt_lazy != NULL);

    QJSTurboOptions lazy_opts;
    QJS_TurboOptionsInit(&lazy_opts);
    lazy_opts.property_ic_warmup = 50;
    assert(JS_SetRuntimeTurboOptions(rt_lazy, &lazy_opts) == 0);

    JSContext *ctx_eager = JS_NewContext(rt_eager);
    JSContext *ctx_lazy = JS_NewContext(rt_lazy);
    assert(ctx_eager != NULL && ctx_lazy != NULL);

    const char *code = "globalThis.isoFn = function(x){ return x.a + x.b; };"
                       "var o = {a: 3, b: 4};"
                       "isoFn(o) + isoFn(o);";
    assert(eval_int32(ctx_eager, code, "iso_eager.js") == 14);
    assert(eval_int32(ctx_lazy, code, "iso_lazy.js") == 14);

    QJSTurboInfo info_eager = {0}, info_lazy = {0};
    assert(QJS_GetTurboInfo(rt_eager, &info_eager) == 0);
    assert(QJS_GetTurboInfo(rt_lazy, &info_lazy) == 0);
    if (info_eager.property_ic_compiled) {
        assert(info_eager.property_ic_warmup == 0);
        assert(info_lazy.property_ic_warmup == 50);
        assert(info_eager.property_ic_slab_count > 0);
        assert(info_lazy.property_ic_slab_count == 0);
    }

    JS_FreeContext(ctx_lazy);
    JS_FreeContext(ctx_eager);
    JS_FreeRuntime(rt_lazy);
    JS_FreeRuntime(rt_eager);
}

static void test_date_value_api(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    double ms = -1.0;
    assert(QJS_GetDateValue(NULL, JS_UNDEFINED, &ms) < 0);
    assert(QJS_GetDateValue(ctx, JS_UNDEFINED, NULL) < 0);

    /* Tamper Date.prototype.valueOf and getTime; QJS_GetDateValue must still read [[DateValue]]. */
    const char *setup =
        "Date.prototype.valueOf = function() { throw new Error('tampered valueOf'); };"
        "Date.prototype.getTime = function() { return 999999; };"
        "globalThis.d_valid = new Date(1700000000123);"
        "globalThis.d_nan = new Date(NaN);"
        "globalThis.not_date = { getTime: function() { return 42; } };";
    JSValue r = JS_Eval(ctx, setup, strlen(setup), "date_setup.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(r));
    JS_FreeValue(ctx, r);

    JSValue g = JS_GetGlobalObject(ctx);
    JSValue d_valid = JS_GetPropertyStr(ctx, g, "d_valid");
    JSValue d_nan = JS_GetPropertyStr(ctx, g, "d_nan");
    JSValue not_date = JS_GetPropertyStr(ctx, g, "not_date");

    assert(QJS_GetDateValue(ctx, d_valid, &ms) == 0);
    assert(ms == 1700000000123.0);

    ms = 0.0;
    assert(QJS_GetDateValue(ctx, d_nan, &ms) == 0);
    assert(isnan(ms));

    assert(QJS_GetDateValue(ctx, not_date, &ms) < 0);
    JSValue exc = JS_GetException(ctx);
    assert(!JS_IsNull(exc) && !JS_IsUndefined(exc));
    JS_FreeValue(ctx, exc);

    assert(QJS_GetDateValue(ctx, JS_NewInt32(ctx, 123), &ms) < 0);
    exc = JS_GetException(ctx);
    assert(!JS_IsNull(exc) && !JS_IsUndefined(exc));
    JS_FreeValue(ctx, exc);

    JS_FreeValue(ctx, not_date);
    JS_FreeValue(ctx, d_nan);
    JS_FreeValue(ctx, d_valid);
    JS_FreeValue(ctx, g);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

typedef struct TestExtBufTracker {
    int free_calls;
    int realloc_calls;
    void *last_freed;
} TestExtBufTracker;

static void *test_ext_buf_realloc(JSRuntime *rt, void *opaque, void *ptr, size_t size)
{
    TestExtBufTracker *tr = (TestExtBufTracker *)opaque;
    (void)rt;
    if (size == 0) {
        tr->free_calls++;
        tr->last_freed = ptr;
        free(ptr);
        return NULL;
    }
    tr->realloc_calls++;
    return NULL;
}

static void test_array_buffer_alias_and_transfer(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* 1. External buffer + chained aliases + independent detach + exact single free. */
    TestExtBufTracker tr = {0, 0, NULL};
    uint8_t *raw = (uint8_t *)malloc(8);
    assert(raw != NULL);
    for (int i = 0; i < 8; i++)
        raw[i] = (uint8_t)(10 + i);

    JSValue orig = JS_NewArrayBuffer(ctx, raw, 8, 0, test_ext_buf_realloc, &tr, false);
    assert(!JS_IsException(orig));
    JSValue alias1 = QJS_NewArrayBufferAlias(ctx, orig);
    assert(!JS_IsException(alias1));
    JSValue alias2 = QJS_NewArrayBufferAlias(ctx, alias1);
    assert(!JS_IsException(alias2));

    /* Shared backing store mutation is visible across wrappers. */
    size_t sz = 0;
    uint8_t *p_orig = JS_GetArrayBuffer(ctx, &sz, orig);
    assert(p_orig == raw && sz == 8);
    uint8_t *p_a1 = JS_GetArrayBuffer(ctx, &sz, alias1);
    assert(p_a1 == raw && sz == 8);
    p_a1[3] = 0xAB;
    assert(p_orig[3] == 0xAB);

    /* Independent detach of orig keeps alias1/alias2 live and does not free backing yet. */
    JS_DetachArrayBuffer(ctx, orig);
    assert(tr.free_calls == 0);
    assert(JS_GetArrayBuffer(ctx, &sz, orig) == NULL);
    JS_FreeValue(ctx, JS_GetException(ctx));
    assert(JS_GetArrayBuffer(ctx, &sz, alias1) == raw && sz == 8);

    /* Same-length transfer on alias1 preserves external owner without premature free. */
    JSValue g = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, g, "a1", JS_DupValue(ctx, alias1)) >= 0);
    assert(JS_SetPropertyStr(ctx, g, "a2", JS_DupValue(ctx, alias2)) >= 0);

    JSValue t_same = eval_val(ctx, "a1.transfer()", "ab_same.js");
    assert(!JS_IsException(t_same));
    assert(tr.free_calls == 0);
    assert(tr.realloc_calls == 0);
    assert(JS_GetArrayBuffer(ctx, &sz, t_same) == raw && sz == 8);
    assert(JS_GetArrayBuffer(ctx, &sz, alias1) == NULL);
    JS_FreeValue(ctx, JS_GetException(ctx));

    /* Resized transfer on alias2 copies into engine-owned buffer and detaches alias2 only. */
    JSValue t_grow = eval_val(ctx, "a2.transfer(12)", "ab_grow.js");
    assert(!JS_IsException(t_grow));
    assert(tr.free_calls == 0);
    assert(tr.realloc_calls == 0);
    uint8_t *p_grow = JS_GetArrayBuffer(ctx, &sz, t_grow);
    assert(p_grow != NULL && p_grow != raw && sz == 12);
    assert(p_grow[0] == 10 && p_grow[3] == 0xAB && p_grow[8] == 0 && p_grow[11] == 0);
    /* Mutating grown copy does not alter shared raw backing held by t_same. */
    p_grow[3] = 0x55;
    assert(raw[3] == 0xAB);

    /* transferToImmutable on t_same copies into independent immutable buffer and frees raw once. */
    assert(JS_SetPropertyStr(ctx, g, "ts", JS_DupValue(ctx, t_same)) >= 0);
    JSValue t_imm = eval_val(ctx, "ts.transferToImmutable()", "ab_imm.js");
    assert(!JS_IsException(t_imm));
    assert(JS_IsImmutableArrayBuffer(t_imm) == 1);
    assert(tr.free_calls == 1 && tr.last_freed == raw);
    uint8_t *p_imm = JS_GetArrayBuffer(ctx, &sz, t_imm);
    assert(p_imm != NULL && sz == 8 && p_imm[3] == 0xAB);

    /* 2. Rejections: detached, immutable, resizable, non-ArrayBuffer. */
    assert(JS_IsException(QJS_NewArrayBufferAlias(ctx, orig)));
    JS_FreeValue(ctx, JS_GetException(ctx));
    assert(JS_IsException(QJS_NewArrayBufferAlias(ctx, t_imm)));
    JS_FreeValue(ctx, JS_GetException(ctx));
    JSValue rab = eval_val(ctx, "new ArrayBuffer(4, { maxByteLength: 16 })", "ab_rab.js");
    assert(!JS_IsException(rab));
    assert(JS_IsException(QJS_NewArrayBufferAlias(ctx, rab)));
    JS_FreeValue(ctx, JS_GetException(ctx));
    assert(JS_IsException(QJS_NewArrayBufferAlias(ctx, JS_NewInt32(ctx, 1))));
    JS_FreeValue(ctx, JS_GetException(ctx));

    /* 3. Non-aliased borrowed external buffer (realloc_func == NULL) preserves upstream
     *    semantics (resize throws TypeError, same-length transfer hands over backing), and
     *    empty buffer transfer(0) + empty TypedArray view update stay UBSan-clean. */
    uint8_t stack_bytes[4] = {1, 2, 3, 4};
    JSValue ext_ro = JS_NewArrayBuffer(ctx, stack_bytes, 4, 0, NULL, NULL, false);
    assert(!JS_IsException(ext_ro));
    assert(JS_SetPropertyStr(ctx, g, "ext_ro", ext_ro) >= 0);
    const char *ext_empty_src =
        "(function() {"
        "  var threw = false;"
        "  try { ext_ro.transfer(6); } catch (e) { threw = (e instanceof TypeError); }"
        "  if (!threw || ext_ro.detached) return -1;"
        "  var a = ext_ro.transfer();"
        "  var u = new Uint8Array(a);"
        "  var z = new ArrayBuffer(0);"
        "  var zv = new Uint8Array(z);"
        "  var z2 = z.transfer(0);"
        "  return u[0] + u[1] + u[2] + u[3] + zv.length + z2.byteLength;"
        "})()";
    assert(eval_int32(ctx, ext_empty_src, "ab_ext_empty.js") == 10);

    /* 4. 0-byte engine ArrayBuffer alias cleanly frees owner without leaks. */
    JSValue zero_ab = eval_val(ctx, "new ArrayBuffer(0)", "ab_zero.js");
    assert(!JS_IsException(zero_ab));
    JSValue zero_alias = QJS_NewArrayBufferAlias(ctx, zero_ab);
    assert(!JS_IsException(zero_alias));
    JS_DetachArrayBuffer(ctx, zero_ab);
    JS_DetachArrayBuffer(ctx, zero_alias);
    JS_FreeValue(ctx, zero_alias);
    JS_FreeValue(ctx, zero_ab);

    /* 5. Non-empty ArrayBuffer with zero-length TypedArray views (offset 0 hits the fixed-view
     *    data ? data + ta->offset : NULL assignment on detach; offset 16 and mid-slice views
     *    also detach cleanly under UBSan), plus full 9-case resizable/fixed transfer matrix. */
    const char *nonzero_empty_views_src =
        "(function() {"
        "  var ab = new ArrayBuffer(16);"
        "  var full = new Uint8Array(ab);"
        "  for (var i = 0; i < 16; i++) full[i] = i + 1;"
        "  var v0 = new Uint8Array(ab, 0, 0);"
        "  var vEnd = new Uint8Array(ab, 16, 0);"
        "  var vMid = new Uint8Array(ab, 4, 4);"
        "  var t = ab.transfer(8);"
        "  var tu = new Uint8Array(t);"
        "  if (!ab.detached || v0.byteLength !== 0 || vEnd.byteLength !== 0 || vMid.byteLength !== 0)"
        "    return -1;"
        "  if (t.byteLength !== 8 || tu[0] !== 1 || tu[7] !== 8) return -2;"
        "  var rab = new ArrayBuffer(16, { maxByteLength: 32 });"
        "  new Uint8Array(rab)[0] = 77;"
        "  var rvEnd = new Uint8Array(rab, 16, 0);"
        "  var rf = rab.transferToFixedLength(16);"
        "  if (!rab.detached || rvEnd.byteLength !== 0 || rf.resizable || new Uint8Array(rf)[0] !== 77)"
        "    return -3;"
        "  var rab2 = new ArrayBuffer(16, { maxByteLength: 32 });"
        "  var rv0 = new Uint8Array(rab2, 0, 0);"
        "  var rvEnd2 = new Uint8Array(rab2, 16, 0);"
        "  rab2.resize(0);"
        "  if (rab2.byteLength !== 0 || rv0.byteLength !== 0 || rvEnd2.byteLength !== 0) return -4;"
        "  /* 9-case resizable/fixed transfer matrix (16->8, 16->24, 0->8, 16->16, 16->0, fixed). */"
        "  var r1 = new ArrayBuffer(16, { maxByteLength: 32 });"
        "  for (var i = 0; i < 16; i++) new Uint8Array(r1)[i] = 10 + i;"
        "  var r1t = r1.transfer(8);"
        "  if (!r1.detached || !r1t.resizable || r1t.maxByteLength !== 32 || r1t.byteLength !== 8)"
        "    return -10;"
        "  if (new Uint8Array(r1t)[0] !== 10 || new Uint8Array(r1t)[7] !== 17) return -11;"
        "  r1t.resize(20);"
        "  if (r1t.byteLength !== 20 || new Uint8Array(r1t)[19] !== 0) return -12;"
        "  var r2 = new ArrayBuffer(16, { maxByteLength: 32 });"
        "  for (var i = 0; i < 16; i++) new Uint8Array(r2)[i] = 20 + i;"
        "  var r2t = r2.transfer(24);"
        "  if (!r2.detached || !r2t.resizable || r2t.maxByteLength !== 32 || r2t.byteLength !== 24)"
        "    return -13;"
        "  if (new Uint8Array(r2t)[0] !== 20 || new Uint8Array(r2t)[15] !== 35 ||"
        "      new Uint8Array(r2t)[16] !== 0 || new Uint8Array(r2t)[23] !== 0) return -14;"
        "  r2t.resize(12);"
        "  if (r2t.byteLength !== 12 || new Uint8Array(r2t)[11] !== 31) return -15;"
        "  var r3 = new ArrayBuffer(0, { maxByteLength: 32 });"
        "  var r3t = r3.transfer(8);"
        "  if (!r3.detached || !r3t.resizable || r3t.maxByteLength !== 32 || r3t.byteLength !== 8)"
        "    return -16;"
        "  if (new Uint8Array(r3t)[0] !== 0 || new Uint8Array(r3t)[7] !== 0) return -17;"
        "  r3t.resize(16);"
        "  if (r3t.byteLength !== 16) return -18;"
        "  var r4 = new ArrayBuffer(16, { maxByteLength: 32 });"
        "  new Uint8Array(r4)[0] = 44;"
        "  var r4t = r4.transfer(16);"
        "  if (!r4.detached || !r4t.resizable || r4t.maxByteLength !== 32 || new Uint8Array(r4t)[0] !== 44)"
        "    return -19;"
        "  var r5 = new ArrayBuffer(16, { maxByteLength: 32 });"
        "  var r5t = r5.transfer(0);"
        "  if (!r5.detached || !r5t.resizable || r5t.maxByteLength !== 32 || r5t.byteLength !== 0)"
        "    return -20;"
        "  var r6 = new ArrayBuffer(16, { maxByteLength: 32 });"
        "  new Uint8Array(r6)[0] = 66;"
        "  var r6t = r6.transferToFixedLength(8);"
        "  if (!r6.detached || r6t.resizable || r6t.byteLength !== 8 || new Uint8Array(r6t)[0] !== 66)"
        "    return -21;"
        "  var r7 = new ArrayBuffer(16, { maxByteLength: 32 });"
        "  new Uint8Array(r7)[15] = 77;"
        "  var r7t = r7.transferToFixedLength(24);"
        "  if (!r7.detached || r7t.resizable || r7t.byteLength !== 24 || new Uint8Array(r7t)[15] !== 77 ||"
        "      new Uint8Array(r7t)[23] !== 0) return -22;"
        "  var f1 = new ArrayBuffer(16);"
        "  new Uint8Array(f1)[0] = 88;"
        "  var f1t = f1.transfer(24);"
        "  if (!f1.detached || f1t.resizable || f1t.byteLength !== 24 || new Uint8Array(f1t)[0] !== 88 ||"
        "      new Uint8Array(f1t)[23] !== 0) return -23;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, nonzero_empty_views_src, "ab_nonzero_empty_views.js") == 1);

    /* 6. Host-borrowed (realloc_func == NULL) buffer + alias: shared view, independent detach,
     *    and resize/fixed-length transfers copy cleanly while sibling stays valid. */
    {
        uint8_t borrowed[8] = {21, 22, 23, 24, 25, 26, 27, 28};
        JSValue b_orig = JS_NewArrayBuffer(ctx, borrowed, 8, 0, NULL, NULL, false);
        assert(!JS_IsException(b_orig));
        JSValue b_alias = QJS_NewArrayBufferAlias(ctx, b_orig);
        assert(!JS_IsException(b_alias));
        assert(JS_SetPropertyStr(ctx, g, "bOrig", JS_DupValue(ctx, b_orig)) >= 0);
        assert(JS_SetPropertyStr(ctx, g, "bAlias", JS_DupValue(ctx, b_alias)) >= 0);
        const char *borrowed_src =
            "(function() {"
            "  var shrunk = bOrig.transferToFixedLength(4);"
            "  var su = new Uint8Array(shrunk);"
            "  var au = new Uint8Array(bAlias);"
            "  if (!bOrig.detached || bAlias.detached || shrunk.resizable) return -1;"
            "  if (su.length !== 4 || su[0] !== 21 || su[3] !== 24) return -2;"
            "  su[0] = 99;"
            "  if (au[0] !== 21 || au[7] !== 28) return -3;"
            "  var grown = bAlias.transfer(10);"
            "  var gu = new Uint8Array(grown);"
            "  if (!bAlias.detached || gu.length !== 10 || gu[0] !== 21 || gu[7] !== 28 || gu[9] !== 0)"
            "    return -4;"
            "  return 1;"
            "})()";
        assert(eval_int32(ctx, borrowed_src, "ab_borrowed_alias.js") == 1);
        JS_FreeValue(ctx, b_alias);
        JS_FreeValue(ctx, b_orig);
    }

    JS_FreeValue(ctx, rab);
    JS_FreeValue(ctx, t_imm);
    JS_FreeValue(ctx, t_grow);
    JS_FreeValue(ctx, t_same);
    JS_FreeValue(ctx, alias2);
    JS_FreeValue(ctx, alias1);
    JS_FreeValue(ctx, orig);
    JS_FreeValue(ctx, g);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_array_buffer_memory_usage_and_oom(void)
{
    /* A. JS_ComputeMemoryUsage deduplicates aliased ArrayBuffer backing store bytes while
     *    still counting independent equal-length buffers separately. */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);

        const size_t BIG_LEN = 262147;
        JSValue big1 = eval_val(ctx, "new ArrayBuffer(262147)", "mem_big1.js");
        assert(!JS_IsException(big1));
        JSMemoryUsage u1, u2, u3, u3_rep, u4, u5;
        JS_ComputeMemoryUsage(rt, &u1);

        JSValue a1 = QJS_NewArrayBufferAlias(ctx, big1);
        assert(!JS_IsException(a1));
        JS_ComputeMemoryUsage(rt, &u2);
        assert(u2.memory_used_size > u1.memory_used_size);
        assert((size_t)(u2.memory_used_size - u1.memory_used_size) < 4096);

        JSValue a2 = QJS_NewArrayBufferAlias(ctx, a1);
        assert(!JS_IsException(a2));
        JS_ComputeMemoryUsage(rt, &u3);
        assert(u3.memory_used_size > u2.memory_used_size);
        assert((size_t)(u3.memory_used_size - u2.memory_used_size) < 4096);

        /* Repeated JS_ComputeMemoryUsage must produce identical numbers (marks cleared). */
        JS_ComputeMemoryUsage(rt, &u3_rep);
        assert(u3_rep.memory_used_size == u3.memory_used_size);
        assert(u3_rep.memory_used_count == u3.memory_used_count);

        /* Independent equal-length buffer must be counted in full. */
        JSValue big2 = eval_val(ctx, "new ArrayBuffer(262147)", "mem_big2.js");
        assert(!JS_IsException(big2));
        JS_ComputeMemoryUsage(rt, &u4);
        assert(u4.memory_used_size > u3.memory_used_size);
        assert((size_t)(u4.memory_used_size - u3.memory_used_size) >= BIG_LEN);

        /* Detaching big1 leaves aliases accounting for BIG_LEN once; detaching all drops BIG_LEN. */
        JS_DetachArrayBuffer(ctx, big1);
        JS_ComputeMemoryUsage(rt, &u5);
        assert(u5.memory_used_size >= u4.memory_used_size - 4096);
        JS_DetachArrayBuffer(ctx, a1);
        JS_DetachArrayBuffer(ctx, a2);
        JS_ComputeMemoryUsage(rt, &u5);
        assert(u4.memory_used_size > u5.memory_used_size);
        assert((size_t)(u4.memory_used_size - u5.memory_used_size) >= BIG_LEN);

        JS_FreeValue(ctx, big2);
        JS_FreeValue(ctx, a2);
        JS_FreeValue(ctx, a1);
        JS_FreeValue(ctx, big1);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* B. OOM failure contracts across external, aliased, fixed default, and resizable default
     *    buffers, covering large-grow OOM as well as wrapper-allocation OOM on same-length,
     *    zero-length, and resizable transfers. */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);
        JSValue g = JS_GetGlobalObject(ctx);

        TestExtBufTracker tr_ext = {0, 0, NULL};
        uint8_t *raw_ext = (uint8_t *)malloc(16);
        assert(raw_ext != NULL);
        for (int i = 0; i < 16; i++)
            raw_ext[i] = (uint8_t)(40 + i);
        JSValue ext_buf =
            JS_NewArrayBuffer(ctx, raw_ext, 16, 0, test_ext_buf_realloc, &tr_ext, false);
        assert(!JS_IsException(ext_buf));

        TestExtBufTracker tr_al = {0, 0, NULL};
        uint8_t *raw_al = (uint8_t *)malloc(16);
        assert(raw_al != NULL);
        for (int i = 0; i < 16; i++)
            raw_al[i] = (uint8_t)(80 + i);
        JSValue al_orig =
            JS_NewArrayBuffer(ctx, raw_al, 16, 0, test_ext_buf_realloc, &tr_al, false);
        assert(!JS_IsException(al_orig));
        JSValue al_sib = QJS_NewArrayBufferAlias(ctx, al_orig);
        assert(!JS_IsException(al_sib));

        JSValue def_buf =
            eval_val(ctx,
                     "(function(){ var b = new ArrayBuffer(16);"
                     "  new Uint8Array(b).set([1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16]);"
                     "  return b; })()",
                     "oom_def.js");
        assert(!JS_IsException(def_buf));

        JSValue rab_buf = eval_val(
            ctx,
            "(function(){ var b = new ArrayBuffer(16, { maxByteLength: 262144 });"
            "  new Uint8Array(b).set([101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116]);"
            "  globalThis.rabView = new Uint8Array(b);"
            "  return b; })()",
            "oom_rab.js");
        assert(!JS_IsException(rab_buf));

        assert(JS_SetPropertyStr(ctx, g, "extBuf", JS_DupValue(ctx, ext_buf)) >= 0);
        assert(JS_SetPropertyStr(ctx, g, "alOrig", JS_DupValue(ctx, al_orig)) >= 0);
        assert(JS_SetPropertyStr(ctx, g, "alSib", JS_DupValue(ctx, al_sib)) >= 0);
        assert(JS_SetPropertyStr(ctx, g, "defBuf", JS_DupValue(ctx, def_buf)) >= 0);
        assert(JS_SetPropertyStr(ctx, g, "rabBuf", JS_DupValue(ctx, rab_buf)) >= 0);

        /* Precompile JS trigger functions before tightening memory limit. */
        JSValue fn_ext =
            eval_val(ctx, "(function(){ return extBuf.transfer(131072); })", "oom_fn1.js");
        JSValue fn_al1 = eval_val(
            ctx, "(function(){ return alOrig.transferToFixedLength(131072); })", "oom_fn2.js");
        JSValue fn_al2 = eval_val(ctx, "(function(){ return alOrig.transferToImmutable(131072); })",
                                  "oom_fn3.js");
        JSValue fn_def1 =
            eval_val(ctx, "(function(){ return defBuf.transfer(131072); })", "oom_fn4.js");
        JSValue fn_def2 = eval_val(
            ctx, "(function(){ return defBuf.transferToFixedLength(131072); })", "oom_fn5.js");
        JSValue fn_rab_grow =
            eval_val(ctx, "(function(){ return rabBuf.transfer(131072); })", "oom_fn6.js");
        JSValue fn_def_same =
            eval_val(ctx, "(function(){ return defBuf.transfer(); })", "oom_fn7.js");
        JSValue fn_def_zero =
            eval_val(ctx, "(function(){ return defBuf.transfer(0); })", "oom_fn8.js");
        JSValue fn_al_same =
            eval_val(ctx, "(function(){ return alOrig.transfer(); })", "oom_fn9.js");
        JSValue fn_al_zero =
            eval_val(ctx, "(function(){ return alOrig.transfer(0); })", "oom_fn10.js");
        JSValue fn_rab_wrap =
            eval_val(ctx, "(function(){ return rabBuf.transfer(24); })", "oom_fn11.js");
        assert(!JS_IsException(fn_ext) && !JS_IsException(fn_al1) && !JS_IsException(fn_al2) &&
               !JS_IsException(fn_def1) && !JS_IsException(fn_def2) &&
               !JS_IsException(fn_rab_grow) && !JS_IsException(fn_def_same) &&
               !JS_IsException(fn_def_zero) && !JS_IsException(fn_al_same) &&
               !JS_IsException(fn_al_zero) && !JS_IsException(fn_rab_wrap));

        /* 1. Backing-allocation / realloc OOM under 32 KiB headroom (128 KiB request). */
        JSMemoryUsage cur;
        JS_ComputeMemoryUsage(rt, &cur);
        JS_SetMemoryLimit(rt, (size_t)cur.malloc_size + 32768);

        JSValue r;
        JSValue grow_fns[] = {fn_ext, fn_al1, fn_al2, fn_def1, fn_def2, fn_rab_grow};
        for (size_t i = 0; i < sizeof(grow_fns) / sizeof(grow_fns[0]); i++) {
            r = JS_Call(ctx, grow_fns[i], JS_UNDEFINED, 0, NULL);
            assert(JS_IsException(r));
            JS_FreeValue(ctx, JS_GetException(ctx));
        }

        /* 2. Wrapper-allocation OOM under 0-byte headroom on same-length, zero-length, and
         *    resizable transfers (must leave source buffers attached and views intact). */
        JS_ComputeMemoryUsage(rt, &cur);
        JS_SetMemoryLimit(rt, (size_t)cur.malloc_size);

        JSValue wrap_fns[] = {fn_def_same, fn_def_zero, fn_al_same, fn_al_zero, fn_rab_wrap};
        for (size_t i = 0; i < sizeof(wrap_fns) / sizeof(wrap_fns[0]); i++) {
            r = JS_Call(ctx, wrap_fns[i], JS_UNDEFINED, 0, NULL);
            assert(JS_IsException(r));
            JS_FreeValue(ctx, JS_GetException(ctx));
        }

        JS_SetMemoryLimit(rt, (size_t)-1);

        /* All sources, views, and surviving siblings remain attached and intact.
         * Note: non-aliased ext_buf invoked its host realloc callback once (which refused resize). */
        size_t sz = 0;
        uint8_t *p = JS_GetArrayBuffer(ctx, &sz, ext_buf);
        assert(p == raw_ext && sz == 16 && p[0] == 40 && p[15] == 55);
        assert(tr_ext.free_calls == 0 && tr_ext.realloc_calls == 1);

        p = JS_GetArrayBuffer(ctx, &sz, al_orig);
        assert(p == raw_al && sz == 16 && p[0] == 80 && p[15] == 95);
        p = JS_GetArrayBuffer(ctx, &sz, al_sib);
        assert(p == raw_al && sz == 16 && p[0] == 80 && p[15] == 95);
        assert(tr_al.free_calls == 0 && tr_al.realloc_calls == 0);

        p = JS_GetArrayBuffer(ctx, &sz, def_buf);
        assert(p != NULL && sz == 16 && p[0] == 1 && p[15] == 16);

        p = JS_GetArrayBuffer(ctx, &sz, rab_buf);
        assert(p != NULL && sz == 16 && p[0] == 101 && p[15] == 116);
        assert(eval_int32(ctx,
                          "(function(){ return (!rabBuf.detached && rabBuf.resizable &&"
                          "  rabBuf.byteLength === 16 && rabView.length === 16 &&"
                          "  rabView[0] === 101 && rabView[15] === 116) ? 1 : -1; })()",
                          "post_oom_rab_intact.js") == 1);

        /* Non-aliased external buffer respects host realloc rejection (uncatchable OOM error)
         * and hands over backing on same-length transferToImmutable() without premature free;
         * aliased & resizable paths retain their copy / resize semantics after OOM. */
        r = eval_val(ctx, "extBuf.transferToFixedLength(6)", "ext_reject_shrink.js");
        assert(JS_IsException(r));
        JS_FreeValue(ctx, JS_GetException(ctx));
        assert(tr_ext.realloc_calls == 2 && tr_ext.free_calls == 0);
        p = JS_GetArrayBuffer(ctx, &sz, ext_buf);
        assert(p == raw_ext && sz == 16);

        const char *post_oom_src =
            "(function() {"
            "  if (extBuf.detached) return -1;"
            "  var aSame = alOrig.transferToFixedLength();"
            "  if (!alOrig.detached || aSame.byteLength !== 16 || alSib.detached) return -2;"
            "  var aImm = aSame.transferToImmutable(8);"
            "  if (!aSame.detached || aImm.byteLength !== 8 || new Uint8Array(aImm)[0] !== 80) return -3;"
            "  if (alSib.detached || new Uint8Array(alSib)[15] !== 95) return -4;"
            "  var rt2 = rabBuf.transfer(24);"
            "  if (!rabBuf.detached || !rt2.resizable || rt2.byteLength !== 24 ||"
            "      new Uint8Array(rt2)[15] !== 116 || new Uint8Array(rt2)[23] !== 0) return -5;"
            "  rt2.resize(32);"
            "  if (rt2.byteLength !== 32) return -6;"
            "  return 1;"
            "})()";
        assert(eval_int32(ctx, post_oom_src, "post_oom_matrix.js") == 1);
        assert(tr_ext.realloc_calls == 2 && tr_ext.free_calls == 0);
        assert(tr_al.free_calls == 0);

        /* Same-length transferToImmutable() on non-aliased external buffer retains raw_ext
         * without calling realloc or premature free; releasing the result frees raw_ext once. */
        JSValue ext_imm = eval_val(ctx, "extBuf.transferToImmutable()", "ext_imm_same.js");
        assert(!JS_IsException(ext_imm));
        assert(JS_IsImmutableArrayBuffer(ext_imm) == 1);
        assert(JS_GetArrayBuffer(ctx, &sz, ext_imm) == raw_ext && sz == 16);
        assert(tr_ext.realloc_calls == 2 && tr_ext.free_calls == 0);
        JS_FreeValue(ctx, ext_imm);
        assert(tr_ext.free_calls == 1 && tr_ext.last_freed == raw_ext);

        JS_DetachArrayBuffer(ctx, al_sib);
        assert(tr_al.free_calls == 1 && tr_al.last_freed == raw_al);

        JS_FreeValue(ctx, fn_rab_wrap);
        JS_FreeValue(ctx, fn_al_zero);
        JS_FreeValue(ctx, fn_al_same);
        JS_FreeValue(ctx, fn_def_zero);
        JS_FreeValue(ctx, fn_def_same);
        JS_FreeValue(ctx, fn_rab_grow);
        JS_FreeValue(ctx, fn_def2);
        JS_FreeValue(ctx, fn_def1);
        JS_FreeValue(ctx, fn_al2);
        JS_FreeValue(ctx, fn_al1);
        JS_FreeValue(ctx, fn_ext);
        JS_FreeValue(ctx, rab_buf);
        JS_FreeValue(ctx, def_buf);
        JS_FreeValue(ctx, al_sib);
        JS_FreeValue(ctx, al_orig);
        JS_FreeValue(ctx, ext_buf);
        JS_FreeValue(ctx, g);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
}

typedef struct TestHybridParent {
    JSValue leaf;
} TestHybridParent;

static JSClassID g_hybrid_parent_class_id = 0;
static JSClassID g_hybrid_leaf_class_id = 0;
static int g_hybrid_leaf_finalized = 0;

static void test_hybrid_parent_finalizer(JSRuntime *rt, JSValue val)
{
    TestHybridParent *hp = (TestHybridParent *)JS_GetOpaque(val, g_hybrid_parent_class_id);
    if (hp) {
        JS_FreeValueRT(rt, hp->leaf);
        free(hp);
    }
}

static void test_hybrid_leaf_finalizer(JSRuntime *rt, JSValue val)
{
    (void)rt;
    (void)val;
    g_hybrid_leaf_finalized++;
}

static void test_hybrid_gc_root_free_immediate_finalization(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    JS_NewClassID(rt, &g_hybrid_parent_class_id);
    JS_NewClassID(rt, &g_hybrid_leaf_class_id);

    JSClassDef parent_def = {"TestHybridParent", test_hybrid_parent_finalizer, NULL, NULL, NULL};
    JSClassDef leaf_def = {"TestHybridLeaf", test_hybrid_leaf_finalizer, NULL, NULL, NULL};
    assert(JS_NewClass(rt, g_hybrid_parent_class_id, &parent_def) == 0);
    assert(JS_NewClass(rt, g_hybrid_leaf_class_id, &leaf_def) == 0);

    g_hybrid_leaf_finalized = 0;

    JSValue leaf = JS_NewObjectClass(ctx, g_hybrid_leaf_class_id);
    assert(!JS_IsException(leaf));
    JSValue parent = JS_NewObjectClass(ctx, g_hybrid_parent_class_id);
    assert(!JS_IsException(parent));
    TestHybridParent *hp = (TestHybridParent *)malloc(sizeof(*hp));
    assert(hp != NULL);
    hp->leaf = leaf; /* transfers ownership of leaf to parent */
    JS_SetOpaque(parent, hp);

    /* Freeing root enters js_hybrid_free_object_root (JS_GC_PHASE_DECREF, hybrid_free_active=1).
     * parent's finalizer drops leaf onto hybrid_free_stack, which must finalize synchronously
     * before JS_FreeValue returns without requiring JS_RunGC. */
    JSValue root = JS_NewObject(ctx);
    assert(!JS_IsException(root));
    assert(JS_SetPropertyStr(ctx, root, "holder", parent) >= 0);

    assert(g_hybrid_leaf_finalized == 0);
    JS_FreeValue(ctx, root);
    assert(g_hybrid_leaf_finalized == 1);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_wave_f1_spread_shape_clone_hit(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* Use fresh unique property names (__f1k1..__f1m3) so no pre-existing intermediate 1-key
     * shape could mask a bypassed Shape clone. */
    JSValue fn_empty = eval_val(ctx, "(function() { return {}; })", "f1_empty.js");
    JSValue fn_clone = eval_val(ctx, "(function(s) { return { ...s }; })", "f1_clone.js");
    JSValue fn_assign =
        eval_val(ctx, "(function(s) { return Object.assign({}, s); })", "f1_assign.js");
    JSValue src2 = eval_val(ctx, "({ __f1k1: 1, __f1k2: 2 })", "f1_src2.js");
    JSValue src2_noclone = eval_val(
        ctx,
        "(function(){ const o = { __f1k1: 1, __f1k2: 2 };"
        "  Object.defineProperty(o, '__f1hid', { value: 0, enumerable: false }); return o; })()",
        "f1_src2_noclone.js");
    JSValue src3 = eval_val(ctx, "({ __f1m1: 10, __f1m2: 20, __f1m3: 30 })", "f1_src3.js");
    JSValue src3_noclone = eval_val(
        ctx,
        "(function(){ const o = { __f1m1: 10, __f1m2: 20, __f1m3: 30 };"
        "  Object.defineProperty(o, '__f1hid', { value: 0, enumerable: false }); return o; })()",
        "f1_src3_noclone.js");
    assert(!JS_IsException(fn_empty) && !JS_IsException(fn_clone) && !JS_IsException(fn_assign) &&
           !JS_IsException(src2) && !JS_IsException(src2_noclone) && !JS_IsException(src3) &&
           !JS_IsException(src3_noclone));

    /* Warm up helper functions with an unrelated object so lazy Property IC allocation on
     * Object.assign does not trigger during tight memory-limit checks. */
    JSValue warm_src = eval_val(ctx, "({ __f1warm: 1 })", "f1_warm.js");
    assert(!JS_IsException(warm_src));
    for (int i = 0; i < 32; i++) {
        JSValue w1 = JS_Call(ctx, fn_clone, JS_UNDEFINED, 1, &warm_src);
        JSValue w2 = JS_Call(ctx, fn_assign, JS_UNDEFINED, 1, &warm_src);
        assert(!JS_IsException(w1) && !JS_IsException(w2));
        JS_FreeValue(ctx, w1);
        JS_FreeValue(ctx, w2);
    }
    JS_FreeValue(ctx, warm_src);

    /* Keep one empty {} alive so the empty Object.prototype shape stays hashed with refcount >= 1:
     * then OP_object shares it (0 shape allocs) while add_property must js_clone_shape (ref > 1). */
    JSValue empty_anchor = JS_Call(ctx, fn_empty, JS_UNDEFINED, 0, NULL);
    assert(!JS_IsException(empty_anchor));

    /* Measure the exact heap footprint of a single empty object literal {}. */
    JSMemoryUsage mu0, mu1;
    JS_ComputeMemoryUsage(rt, &mu0);
    JSValue empty_obj = JS_Call(ctx, fn_empty, JS_UNDEFINED, 0, NULL);
    assert(!JS_IsException(empty_obj));
    JS_ComputeMemoryUsage(rt, &mu1);
    assert(mu1.malloc_size > mu0.malloc_size);
    size_t empty_obj_bytes = (size_t)(mu1.malloc_size - mu0.malloc_size);
    JS_FreeValue(ctx, empty_obj);

    /* 1. 2-key spread & empty-target Object.assign under empty_obj_bytes + 8 headroom
     *    (covers js_malloc_rt's strict `< malloc_limit - 1` check when MALLOC_OVERHEAD == 0 on
     *    macOS, while staying far below an extra JSShape allocation >= 96 B): succeeds ONLY when
     *    Shape clone reuses dst->prop without allocating an intermediate JSShape or enum array. */
    size_t clone2_budget = empty_obj_bytes + 8;
    JS_ComputeMemoryUsage(rt, &mu0);
    JS_SetMemoryLimit(rt, (size_t)mu0.malloc_size + clone2_budget);
    JSValue out2 = JS_Call(ctx, fn_clone, JS_UNDEFINED, 1, &src2);
    assert(!JS_IsException(out2));
    JS_SetMemoryLimit(rt, (size_t)-1);

    JS_ComputeMemoryUsage(rt, &mu0);
    JS_SetMemoryLimit(rt, (size_t)mu0.malloc_size + clone2_budget);
    JSValue outA2 = JS_Call(ctx, fn_assign, JS_UNDEFINED, 1, &src2);
    assert(!JS_IsException(outA2));
    JS_SetMemoryLimit(rt, (size_t)-1);

    /* Negative control: same 2 enumerable keys but non-cloneable shape (extra non-enumerable
     * property) MUST OOM under the exact same clone2_budget because add_property must allocate
     * an intermediate JSShape via js_clone_shape. */
    JS_ComputeMemoryUsage(rt, &mu0);
    JS_SetMemoryLimit(rt, (size_t)mu0.malloc_size + clone2_budget);
    JSValue fail2 = JS_Call(ctx, fn_clone, JS_UNDEFINED, 1, &src2_noclone);
    assert(JS_IsException(fail2));
    JS_SetMemoryLimit(rt, (size_t)-1);
    JS_FreeValue(ctx, JS_GetException(ctx));

    /* 2. 3-key spread & empty-target Object.assign: measure steady-state 3-key clone size
     *    plus temporary prop[2] overlap during js_realloc(prop[2] -> prop[4]), which is still
     *    strictly below the extra JSShape allocation needed when Shape clone is bypassed. */
    JS_ComputeMemoryUsage(rt, &mu0);
    JSValue probe3 = JS_Call(ctx, fn_clone, JS_UNDEFINED, 1, &src3);
    assert(!JS_IsException(probe3));
    JS_ComputeMemoryUsage(rt, &mu1);
    assert(mu1.malloc_size > mu0.malloc_size);
    size_t obj3_bytes = (size_t)(mu1.malloc_size - mu0.malloc_size);
    JS_FreeValue(ctx, probe3);

    size_t clone3_budget = obj3_bytes + 48;
    JS_ComputeMemoryUsage(rt, &mu0);
    JS_SetMemoryLimit(rt, (size_t)mu0.malloc_size + clone3_budget);
    JSValue out3 = JS_Call(ctx, fn_clone, JS_UNDEFINED, 1, &src3);
    assert(!JS_IsException(out3));
    JS_SetMemoryLimit(rt, (size_t)-1);

    JS_ComputeMemoryUsage(rt, &mu0);
    JS_SetMemoryLimit(rt, (size_t)mu0.malloc_size + clone3_budget);
    JSValue outA3 = JS_Call(ctx, fn_assign, JS_UNDEFINED, 1, &src3);
    assert(!JS_IsException(outA3));
    JS_SetMemoryLimit(rt, (size_t)-1);

    /* Negative control for 3-key spread: non-cloneable shape MUST OOM under clone3_budget. */
    JS_ComputeMemoryUsage(rt, &mu0);
    JS_SetMemoryLimit(rt, (size_t)mu0.malloc_size + clone3_budget);
    JSValue fail3 = JS_Call(ctx, fn_clone, JS_UNDEFINED, 1, &src3_noclone);
    assert(JS_IsException(fail3));
    JS_SetMemoryLimit(rt, (size_t)-1);
    JS_FreeValue(ctx, JS_GetException(ctx));

    /* Verify cloned objects are independent and hold exact values. */
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "__o2", out2);
    JS_SetPropertyStr(ctx, global, "__oA2", outA2);
    JS_SetPropertyStr(ctx, global, "__o3", out3);
    JS_SetPropertyStr(ctx, global, "__oA3", outA3);
    JS_FreeValue(ctx, global);
    assert(eval_int32(ctx,
                      "(function(){"
                      "  __o3.__f1m1 = 99;"
                      "  return (__o2.__f1k1 === 1 && __o2.__f1k2 === 2 &&"
                      "          __oA2.__f1k1 === 1 && __oA2.__f1k2 === 2 &&"
                      "          __o3.__f1m1 === 99 && __o3.__f1m2 === 20 && __o3.__f1m3 === 30 &&"
                      "          __oA3.__f1m1 === 10 && __oA3.__f1m2 === 20 && __oA3.__f1m3 === 30)"
                      "          ? 1 : -1;"
                      "})()",
                      "f1_clone_verify.js") == 1);

    JS_FreeValue(ctx, empty_anchor);
    JS_FreeValue(ctx, fn_empty);
    JS_FreeValue(ctx, fn_clone);
    JS_FreeValue(ctx, fn_assign);
    JS_FreeValue(ctx, src2);
    JS_FreeValue(ctx, src2_noclone);
    JS_FreeValue(ctx, src3);
    JS_FreeValue(ctx, src3_noclone);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_wave_f1_fastpaths(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* F1.1: for..in shape-backed zero-copy iterator & all spec edge cases. */
    const char *for_in_src =
        "(function() {"
        "  function isNotEmpty(o) { for (const _ in o) return true; return false; }"
        "  if (isNotEmpty({}) || isNotEmpty(Object.create(null))) return -1;"
        "  const hdrs = { 'cache-control': 'no-store', 'x-framework': 'elysia', 'x-id': '1' };"
        "  if (!isNotEmpty(hdrs)) return -2;"
        "  const nullObj = Object.assign(Object.create(null), hdrs);"
        "  const k1 = [], k2 = [];"
        "  for (const k in hdrs) k1.push(k);"
        "  for (const k in nullObj) k2.push(k);"
        "  if (k1.join(',') !== 'cache-control,x-framework,x-id') return -3;"
        "  if (k2.join(',') !== 'cache-control,x-framework,x-id') return -4;"
        "  /* Deletion and addition during iteration. */"
        "  const mut = { a: 1, b: 2, c: 3 };"
        "  const seen = [];"
        "  for (const k in mut) {"
        "    seen.push(k);"
        "    if (k === 'a') { delete mut.c; mut.d = 4; mut.b = 99; }"
        "  }"
        "  if (seen.join(',') !== 'a,b') return -5;"
        "  /* Symbol skipped, integer indices sorted before string keys. */"
        "  const sym = Symbol('s');"
        "  const mixed = { b: 1, '2': 2, [sym]: 9, '0': 0, a: 3, '10': 10 };"
        "  const mk = [];"
        "  for (const k in mixed) mk.push(k);"
        "  if (mk.join(',') !== '0,2,10,b,a') return -6;"
        "  /* Symbol-only object with hashed shape. */"
        "  const symObj = { [sym]: 1, x: 2 };"
        "  const sk = [];"
        "  for (const k in symObj) sk.push(k);"
        "  if (sk.join(',') !== 'x') return -7;"
        "  /* Prototype enumerable keys and non-enumerable own shadowing. */"
        "  const proto = { p1: 1, p2: 2 };"
        "  const child = Object.create(proto);"
        "  child.own = 3;"
        "  Object.defineProperty(child, 'p1', { value: 10, enumerable: false });"
        "  const pk = [];"
        "  for (const k in child) pk.push(k);"
        "  if (pk.join(',') !== 'own,p2') return -8;"
        "  /* Generator suspended mid-for..in to exercise GC mark/finalizer on fast_shape. */"
        "  function* genKeys(o) { for (const k in o) yield k; }"
        "  globalThis.__f1Gen = genKeys({ alpha: 1, beta: 2, gamma: 3 });"
        "  if (globalThis.__f1Gen.next().value !== 'alpha') return -9;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, for_in_src, "f1_for_in.js") == 1);
    JS_RunGC(rt);
    assert(eval_int32(ctx,
                      "(function(){ const r = __f1Gen.next().value + ',' + __f1Gen.next().value +"
                      "  ',' + __f1Gen.next().done; globalThis.__f1Gen = null;"
                      "  return r === 'beta,gamma,true' ? 1 : -1; })()",
                      "f1_for_in_gc.js") == 1);
    JS_RunGC(rt);

    /* F1.2: toLowerCase / toUpperCase ASCII zero-alloc & Unicode fallback. */
    const char *case_src =
        "(function() {"
        "  if ('x-trace'.toLowerCase() !== 'x-trace') return -1;"
        "  if ('X-Trace-123'.toLowerCase() !== 'x-trace-123') return -2;"
        "  if ('GET'.toUpperCase() !== 'GET') return -3;"
        "  if ('get/Post'.toUpperCase() !== 'GET/POST') return -4;"
        "  if (''.toLowerCase() !== '' || ''.toUpperCase() !== '') return -5;"
        "  if ('\\u00C9'.toLowerCase() !== '\\u00E9') return -6;"
        "  if ('\\u00DF'.toUpperCase() !== 'SS') return -7;"
        "  if ('\\u039F\\u0394\\u039F\\u03A3'.toLowerCase() !== '\\u03BF\\u03B4\\u03BF\\u03C2')"
        "    return -8;"
        "  const rope = ('X-' + 'Header-') + ('Alpha-' + '0123456789');"
        "  if (rope.toLowerCase() !== 'x-header-alpha-0123456789') return -9;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, case_src, "f1_case.js") == 1);

    /* F1.3: String.prototype.split(1-byte) edge cases including > 32 segments & limits. */
    const char *split_src =
        "(function() {"
        "  const a = '/bench/api/tenants/acme/orders/16'.split('/');"
        "  if (a.length !== 7 || a[0] !== '' || a[4] !== 'acme' || a[6] !== '16') return -1;"
        "  const b = '/a/b/'.split('/');"
        "  if (b.length !== 4 || b[0] !== '' || b[1] !== 'a' || b[3] !== '') return -2;"
        "  const c = '///'.split('/');"
        "  if (c.length !== 4 || c.join('|') !== '|||') return -3;"
        "  const d = 'abc'.split('/');"
        "  if (d.length !== 1 || d[0] !== 'abc') return -4;"
        "  if ('a/b/c'.split('/', 0).length !== 0) return -5;"
        "  const e = '/a/b'.split('/', 1);"
        "  if (e.length !== 1 || e[0] !== '') return -6;"
        "  const f = 'a/b/c'.split('/', 2);"
        "  if (f.length !== 2 || f[0] !== 'a' || f[1] !== 'b') return -7;"
        "  const big = Array.from({ length: 50 }, (_, i) => 's' + i).join('/');"
        "  const g = big.split('/');"
        "  if (g.length !== 50 || g[0] !== 's0' || g[49] !== 's49') return -8;"
        "  const w = 'a/\\u03B2/c'.split('/');"
        "  if (w.length !== 3 || w[1] !== '\\u03B2') return -9;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, split_src, "f1_split.js") == 1);

    /* F1.4: Object.assign & {...spread} (JS_CopyDataProperties) edge cases. */
    const char *copy_src =
        "(function() {"
        "  const src = { a: 1, b: 'two', c: true };"
        "  const clone = { ...src };"
        "  clone.a = 99;"
        "  if (src.a !== 1 || clone.a !== 99 || clone.b !== 'two' || clone.c !== true) return -1;"
        "  const ctxObj = { request: 1, store: 2, params: 3 };"
        "  Object.assign(ctxObj, { reqMeta: { t: 'x' }, store: 20 });"
        "  if (ctxObj.store !== 20 || ctxObj.reqMeta.t !== 'x' || ctxObj.params !== 3) return -2;"
        "  /* Non-enumerable property must NOT be copied. */"
        "  const withHidden = { vis: 1 };"
        "  Object.defineProperty(withHidden, 'hid', { value: 2, enumerable: false });"
        "  const c2 = { ...withHidden };"
        "  if ('hid' in c2 || c2.vis !== 1) return -3;"
        "  /* Target setter MUST fire for Object.assign, NOT for spread. */"
        "  let setLog = 0;"
        "  const dstSetter = { set a(v) { setLog += v; } };"
        "  Object.assign(dstSetter, { a: 7 });"
        "  if (setLog !== 7) return -4;"
        "  const protoSetter = { set x(v) { setLog += v; } };"
        "  const childDst = Object.create(protoSetter);"
        "  Object.assign(childDst, { x: 5 });"
        "  if (setLog !== 12) return -5;"
        "  /* Non-writable target throws TypeError on Object.assign. */"
        "  const ro = {};"
        "  Object.defineProperty(ro, 'k', { value: 1, writable: false });"
        "  let threw = false;"
        "  try { Object.assign(ro, { k: 2 }); } catch (e) { threw = (e instanceof TypeError); }"
        "  if (!threw) return -6;"
        "  /* Source getter and Symbol + numeric keys preserve exact ES semantics. */"
        "  const sym = Symbol('k');"
        "  let getCount = 0;"
        "  const gSrc = { get v() { getCount++; return 42; }, [sym]: 9, 2: 'two', 0: 'zero' };"
        "  const out = Object.assign({}, gSrc);"
        "  if (getCount !== 1 || out.v !== 42 || out[sym] !== 9 || out[0] !== 'zero') return -7;"
        "  /* Self-assign & null-proto target. */"
        "  Object.assign(src, src);"
        "  const np = Object.assign(Object.create(null), src);"
        "  if (Object.getPrototypeOf(np) !== null || np.b !== 'two') return -8;"
        "  /* P1-01a: setter calling Object.preventExtensions(this) MUST block subsequent keys. */"
        "  const peDst = { set a(v) { Object.preventExtensions(this); } };"
        "  let peThrew = false;"
        "  try { Object.assign(peDst, { a: 1, b: 2 }); } catch (e) {"
        "    peThrew = (e instanceof TypeError);"
        "  }"
        "  if (!peThrew || 'b' in peDst) return -9;"
        "  /* P1-01b: setter calling Object.setPrototypeOf(this, protoWithSetter) MUST invoke"
        "   * the new prototype setter and NOT create an own property. */"
        "  let protoBVal = -1;"
        "  const newProto = { set b(v) { protoBVal = v; } };"
        "  const spDst = { set a(v) { Object.setPrototypeOf(this, newProto); } };"
        "  Object.assign(spDst, { a: 1, b: 2 });"
        "  if (protoBVal !== 2 || Object.prototype.hasOwnProperty.call(spDst, 'b')) return -10;"
        "  /* Object rest exclusion list MUST exclude specified keys while copying others. */"
        "  const { a: exA, ...restObj } = { a: 10, b: 20, c: 30 };"
        "  if (exA !== 10 || 'a' in restObj || restObj.b !== 20 || restObj.c !== 30) return -11;"
        "  /* Object.assign with __proto__ invokes setter; spread defines own data property. */"
        "  const pTarget = {};"
        "  const pVal = { tag: 77 };"
        "  Object.assign(pTarget, { ['__proto__']: pVal });"
        "  if (Object.getPrototypeOf(pTarget) !== pVal ||"
        "      Object.prototype.hasOwnProperty.call(pTarget, '__proto__')) return -12;"
        "  const pSpread = { ...{ ['__proto__']: pVal } };"
        "  if (Object.getPrototypeOf(pSpread) !== Object.prototype ||"
        "      !Object.prototype.hasOwnProperty.call(pSpread, '__proto__') ||"
        "      pSpread.__proto__ !== pVal) return -13;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, copy_src, "f1_copy.js") == 1);
    test_wave_f1_spread_shape_clone_hit();

    /* F1.5: RegExp.prototype.test zero-alloc & trailing required-byte prefilter edge cases. */
    const char *re_src =
        "(function() {"
        "  const honoRe = /(?:^|&)[^=&]*[%+]/;"
        "  if (honoRe.test('region=eu-west&sort=desc&currency=EUR&limit=8')) return -1;"
        "  if (!honoRe.test('region=eu-west&foo%20=bar')) return -2;"
        "  if (!honoRe.test('a+b=1')) return -3;"
        "  if (!honoRe.test('%20=1')) return -4;"
        "  if (honoRe.test('a=b%20c')) return -5;"
        "  /* Global & sticky lastIndex tracking. */"
        "  const gRe = /ab/g;"
        "  if (!gRe.test('xxabxxab') || gRe.lastIndex !== 4) return -6;"
        "  if (!gRe.test('xxabxxab') || gRe.lastIndex !== 8) return -7;"
        "  if (gRe.test('xxabxxab') || gRe.lastIndex !== 0) return -8;"
        "  const yRe = /ab/y;"
        "  yRe.lastIndex = 2;"
        "  if (!yRe.test('xxab') || yRe.lastIndex !== 4) return -9;"
        "  if (yRe.test('xxab') || yRe.lastIndex !== 0) return -10;"
        "  /* Custom exec override MUST still be called. */"
        "  const custom = /abc/;"
        "  let execCalls = 0;"
        "  custom.exec = function() { execCalls++; return ['ok']; };"
        "  if (!custom.test('zzz') || execCalls !== 1) return -11;"
        "  /* Observable lastIndex valueOf MUST still run on non-global regex. */"
        "  const obs = /abc/;"
        "  let liReads = 0;"
        "  obs.lastIndex = { valueOf() { liReads++; return 0; } };"
        "  if (!obs.test('abc') || liReads !== 1) return -12;"
        "  /* Alternation, lookbehind, lookahead, case-insensitive, and Unicode folding soundness. */"
        "  if (!/(?:a|b)/.test('a') || !/(?:a|b)/.test('b') || /(?:a|b)/.test('c')) return -13;"
        "  if (!/(?<=a)b/.test('ab') || /(?<=a)b/.test('cb')) return -14;"
        "  if (!/a(?=b)/.test('ab') || /a(?=b)/.test('ac')) return -15;"
        "  if (!/foo[a]/i.test('FOOA') || /foo[a]/i.test('FOOB')) return -16;"
        "  if (!/k/iu.test('\\u212A')) return -17;"
        "  /* P1-02a: ToString(S) MUST run before checking R.exec (installing custom exec). */"
        "  const reCoerce1 = /abc/;"
        "  if (!reCoerce1.test('abc')) return -18;"
        "  let c1ExecCalls = 0, c1ToStrCalls = 0;"
        "  const c1Res = reCoerce1.test({"
        "    toString() {"
        "      c1ToStrCalls++;"
        "      reCoerce1.exec = function() { c1ExecCalls++; return ['hit']; };"
        "      return 'nomatch';"
        "    }"
        "  });"
        "  if (c1Res !== true || c1ExecCalls !== 1 || c1ToStrCalls !== 1) return -19;"
        "  /* P1-02b: ToString(S) installing exec getter MUST observe coerce -> get order. */"
        "  const reCoerce2 = /abc/;"
        "  if (!reCoerce2.test('abc')) return -20;"
        "  const c2Order = [];"
        "  const c2Res = reCoerce2.test({"
        "    toString() {"
        "      c2Order.push('coerce');"
        "      Object.defineProperty(reCoerce2, 'exec', {"
        "        get() { c2Order.push('get'); return function() { return null; }; }"
        "      });"
        "      return 'abc';"
        "    }"
        "  });"
        "  if (c2Res !== false || c2Order.join(',') !== 'coerce,get') return -21;"
        "  /* F1.5: Anchored regexes (32 B & 4096 B) preserve exact results without full scan. */"
        "  const anc = /^GET[+%]/;"
        "  const longMiss = 'x' + 'a'.repeat(4095);"
        "  if (anc.test('x' + 'a'.repeat(31)) || anc.test(longMiss)) return -22;"
        "  if (!anc.test('GET%20') || !anc.test('GET+1')) return -23;"
        "  if (anc.test('x' + 'a'.repeat(4094) + '%')) return -24;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, re_src, "f1_regexp.js") == 1);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_wave_f2_literals_and_string_keys(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    QJSTurboOptions rt_opts;
    QJS_TurboOptionsInit(&rt_opts);
    rt_opts.property_ic_warmup = 0;
    assert(JS_SetRuntimeTurboOptions(rt, &rt_opts) == 0);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* F2.1 + F2.2: Expression-valued multi-field object literals (8+ & 12+ fields),
     * ternaries, short-circuit logic, nested literals, duplicate keys, getters,
     * computed __proto__, ES2022 class public fields, and exotic/non-extensible receivers. */
    const char *f2_lit_src =
        "(function() {"
        "  'use strict';"
        "  function makeOrder(tenant, region, currency, tier, rank) {"
        "    const base = 100 + rank * 7;"
        "    return {"
        "      id: `${tenant}-${rank}`,"
        "      sku: `SKU-${1000 + rank}`,"
        "      tenant,"
        "      region,"
        "      amount: base,"
        "      currency,"
        "      status: rank % 3 === 0 ? 'paid' : 'pending',"
        "      tags: [region, tier, rank % 2 === 0 ? 'priority' : 'standard'],"
        "    };"
        "  }"
        "  for (let i = 0; i < 64; i++) {"
        "    const o = makeOrder('acme', 'eu-west', 'EUR', 'pro', i);"
        "    if (o.id !== 'acme-' + i || o.sku !== 'SKU-' + (1000 + i) ||"
        "        o.tenant !== 'acme' || o.region !== 'eu-west' || o.amount !== 100 + i * 7 ||"
        "        o.currency !== 'EUR' || o.status !== (i % 3 === 0 ? 'paid' : 'pending') ||"
        "        o.tags.length !== 3 || o.tags[2] !== (i % 2 === 0 ? 'priority' : 'standard'))"
        "      return -1;"
        "    if (Object.keys(o).join(',') !== 'id,sku,tenant,region,amount,currency,status,tags')"
        "      return -2;"
        "  }"
        "  /* 12-field literal (exceeds 8-slot inline cap, exercises 16-slot reserve & IC). */"
        "  function makeWide(x) {"
        "    return { f0: x || 1, f1: x + 1, f2: x + 2, f3: x + 3, f4: x + 4, f5: x + 5,"
        "             f6: x + 6, f7: x + 7, f8: { a: x, b: x * 2 }, f9: x + 9, f10: x + 10,"
        "             f11: x ?? 0 };"
        "  }"
        "  for (let i = 0; i < 40; i++) {"
        "    const w = makeWide(i);"
        "    if (w.f0 !== (i || 1) || w.f8.b !== i * 2 || w.f11 !== i) return -3;"
        "  }"
        "  /* Duplicate keys, getter overwritten by data field, numeric keys, __proto__. */"
        "  for (let i = 0; i < 32; i++) {"
        "    const dup = { a: 1, b: 2, a: i + 10 };"
        "    if (dup.a !== i + 10 || dup.b !== 2) return -4;"
        "    const ov = { get k() { return -1; }, k: i + 5 };"
        "    if (ov.k !== i + 5 || Object.getOwnPropertyDescriptor(ov, 'k').get !== undefined)"
        "      return -5;"
        "    const num = { b: 'b', 2: 'two', 0: 'zero', a: 'a' };"
        "    if (Object.keys(num).join(',') !== '0,2,b,a') return -6;"
        "    const p = { inherited: 77 };"
        "    const ownP = { ['__proto__']: p, a: 1 };"
        "    if (Object.getPrototypeOf(ownP) !== Object.prototype ||"
        "        !Object.prototype.hasOwnProperty.call(ownP, '__proto__') ||"
        "        ownP.__proto__ !== p) return -7;"
        "    const realP = { __proto__: p, a: 1, b: 2, c: 3, d: 4 };"
        "    if (Object.getPrototypeOf(realP) !== p || realP.inherited !== 77 || realP.d !== 4)"
        "      return -8;"
        "  }"
        "  /* ES2022 class public fields (like Hono Context / H3Event) + exotic/sealed edge cases. */"
        "  class ReqCtx {"
        "    f1 = 1; f2 = 2; f3 = 3; f4 = 4; f5 = 5; f6 = 6;"
        "    getSum = () => this.f1 + this.f6;"
        "    constructor(v) { this.f1 = v; }"
        "  }"
        "  for (let i = 0; i < 40; i++) {"
        "    const c = new ReqCtx(i);"
        "    if (c.getSum() !== i + 6 || c.f4 !== 4) return -9;"
        "  }"
        "  class SealBase { constructor(seal) { if (seal) Object.preventExtensions(this); } }"
        "  class SealChild extends SealBase { x = 1; }"
        "  for (let i = 0; i < 32; i++) {"
        "    const ok = new SealChild(false);"
        "    if (ok.x !== 1) return -10;"
        "  }"
        "  let sealThrew = false;"
        "  try { new SealChild(true); } catch (e) { sealThrew = (e instanceof TypeError); }"
        "  if (!sealThrew) return -11;"
        "  let proxyDefines = 0;"
        "  class ProxyBase {"
        "    constructor(wrap) {"
        "      if (wrap) return new Proxy({}, {"
        "        defineProperty(t, k, d) { proxyDefines++; return Reflect.defineProperty(t, k, d); }"
        "      });"
        "    }"
        "  }"
        "  class ProxyChild extends ProxyBase { p1 = 10; p2 = 20; }"
        "  for (let i = 0; i < 32; i++) new ProxyChild(false);"
        "  const pc = new ProxyChild(true);"
        "  if (proxyDefines !== 2 || pc.p1 !== 10 || pc.p2 !== 20) return -12;"
        "  /* Prototype setter MUST NOT intercept OP_define_field on object literals. */"
        "  let protoSetCalls = 0;"
        "  Object.defineProperty(Object.prototype, '__f2LitSetter', {"
        "    configurable: true, set(v) { protoSetCalls += v; }"
        "  });"
        "  try {"
        "    for (let i = 0; i < 32; i++) {"
        "      const lit = { a: 1, __f2LitSetter: 42, b: 2 };"
        "      if (lit.__f2LitSetter !== 42 || protoSetCalls !== 0) return -13;"
        "    }"
        "  } finally {"
        "    delete Object.prototype.__f2LitSetter;"
        "  }"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, f2_lit_src, "f2_literals.js") == 1);

    /* Hold the same function handles across JS_PurgePropertyIC to verify OP_define_field IC
     * installation, teardown to zero, and clean re-installation without re-evaluating source. */
    JS_PurgePropertyIC(rt);
    JSValue fn_lit_ic = eval_val(
        ctx, "(function(x) { return { a: x, b: x + 1, c: x + 2, d: x + 3 }; })", "f2_lit_ic.js");
    JSValue fn_spread_ic =
        eval_val(ctx, "(function(x, s) { return { ...s, a: x, b: x + 1, c: x + 2, d: x + 3 }; })",
                 "f2_spread_ic.js");
    JSValue empty_src = eval_val(ctx, "({})", "f2_empty_src.js");
    assert(!JS_IsException(fn_lit_ic) && !JS_IsException(fn_spread_ic) &&
           !JS_IsException(empty_src));
    for (int phase = 0; phase < 2; phase++) {
        for (int i = 0; i < 40; i++) {
            JSValue x = JS_NewInt32(ctx, i);
            JSValue r1 = JS_Call(ctx, fn_lit_ic, JS_UNDEFINED, 1, &x);
            assert(!JS_IsException(r1));
            JSValue d1 = JS_GetPropertyStr(ctx, r1, "d");
            int32_t v1 = 0;
            assert(JS_ToInt32(ctx, &v1, d1) == 0 && v1 == i + 3);
            JS_FreeValue(ctx, d1);
            JS_FreeValue(ctx, r1);

            JSValue sargs[2] = {x, empty_src};
            JSValue r2 = JS_Call(ctx, fn_spread_ic, JS_UNDEFINED, 2, sargs);
            assert(!JS_IsException(r2));
            JSValue d2 = JS_GetPropertyStr(ctx, r2, "d");
            int32_t v2 = 0;
            assert(JS_ToInt32(ctx, &v2, d2) == 0 && v2 == i + 3);
            JS_FreeValue(ctx, d2);
            JS_FreeValue(ctx, r2);
        }
        const char *bjit_env = getenv("QJS_BASELINE_JIT");
        const char *bthr_env = getenv("QJS_BASELINE_JIT_THRESHOLD");
        int win_tjit_t1 =
            (bjit_env && bjit_env[0] == '1' && bthr_env && strcmp(bthr_env, "1") == 0);
        if (phase == 0) {
            QJSTurboInfo ic_before = {0}, ic_purged = {0};
            assert(QJS_GetTurboInfo(rt, &ic_before) == 0);
            if (ic_before.property_ic_compiled && ic_before.property_ic_enabled &&
                (ic_before.backend == QJS_TURBO_BACKEND_C_FALLBACK ||
                 (ic_before.backend == QJS_TURBO_BACKEND_WIN_X86_64 && !win_tjit_t1))) {
                assert(ic_before.property_ic_slab_count >= 2);
                assert(ic_before.property_ic_bytes > 0);
            }
            size_t freed = JS_PurgePropertyIC(rt);
            assert(QJS_GetTurboInfo(rt, &ic_purged) == 0);
            assert(ic_purged.property_ic_slab_count == 0);
            assert(ic_purged.property_ic_bytes == 0);
            if (ic_before.property_ic_slab_count > 0)
                assert(freed > 0);
        } else {
            QJSTurboInfo ic_after = {0};
            assert(QJS_GetTurboInfo(rt, &ic_after) == 0);
            if (ic_after.property_ic_compiled && ic_after.property_ic_enabled &&
                (ic_after.backend == QJS_TURBO_BACKEND_C_FALLBACK ||
                 (ic_after.backend == QJS_TURBO_BACKEND_WIN_X86_64 && !win_tjit_t1))) {
                assert(ic_after.property_ic_slab_count >= 2);
                assert(ic_after.property_ic_bytes > 0);
            }
        }
    }
    JS_FreeValue(ctx, empty_src);
    JS_FreeValue(ctx, fn_spread_ic);
    JS_FreeValue(ctx, fn_lit_ic);

    /* F2.3: Dynamic string-key add & overwrite on Object.create(null) and ordinary objects. */
    const char *f2_strkey_src =
        "(function() {"
        "  'use strict';"
        "  function parseQ(qs) {"
        "    const out = Object.create(null);"
        "    let i = 0;"
        "    while (i < qs.length) {"
        "      let amp = qs.indexOf('&', i);"
        "      if (amp === -1) amp = qs.length;"
        "      const eq = qs.indexOf('=', i);"
        "      if (eq !== -1 && eq < amp) {"
        "        const k = qs.slice(i, eq);"
        "        const v = qs.slice(eq + 1, amp);"
        "        out[k] = v;"
        "      }"
        "      i = amp + 1;"
        "    }"
        "    return out;"
        "  }"
        "  const qs = 'region=eu-west&sort=desc&currency=EUR&limit=8';"
        "  for (let i = 0; i < 64; i++) {"
        "    const q = parseQ(qs);"
        "    if (q.region !== 'eu-west' || q.sort !== 'desc' ||"
        "        q.currency !== 'EUR' || q.limit !== '8') return -1;"
        "    /* Dynamic overwrite & readback on newly added keys. */"
        "    const k = 're' + 'gion';"
        "    q[k] = 'us-east';"
        "    if (q[k] !== 'us-east') return -2;"
        "  }"
        "  /* Non-extensible null-proto object MUST throw TypeError in strict mode. */"
        "  const frozenNull = Object.preventExtensions(Object.create(null));"
        "  let fThrew = false;"
        "  try { frozenNull['re' + 'gion'] = 'x'; } catch (e) { fThrew = (e instanceof TypeError); }"
        "  if (!fThrew || 'region' in frozenNull) return -3;"
        "  /* 1-hop & 2-hop prototype setters MUST still intercept dynamic string-key add. */"
        "  let p1Val = 0, p2Val = 0;"
        "  const proto1 = { set dynA(v) { p1Val = v; } };"
        "  const child1 = Object.create(proto1);"
        "  child1['dyn' + 'A'] = 11;"
        "  if (p1Val !== 11 || Object.prototype.hasOwnProperty.call(child1, 'dynA')) return -4;"
        "  const proto2 = Object.create({ set dynB(v) { p2Val = v; } });"
        "  const child2 = Object.create(proto2);"
        "  child2['dyn' + 'B'] = 22;"
        "  if (p2Val !== 22 || Object.prototype.hasOwnProperty.call(child2, 'dynB')) return -5;"
        "  /* Dynamic '__proto__' key: invokes setter on {}, defines own data on null-proto. */"
        "  const pp = { tag: 9 };"
        "  const ordObj = {};"
        "  ordObj['__pro' + 'to__'] = pp;"
        "  if (Object.getPrototypeOf(ordObj) !== pp ||"
        "      Object.prototype.hasOwnProperty.call(ordObj, '__proto__')) return -6;"
        "  const nullObj = Object.create(null);"
        "  nullObj['__pro' + 'to__'] = pp;"
        "  if (Object.getPrototypeOf(nullObj) !== null || nullObj['__proto__'] !== pp) return -7;"
        "  /* Numeric string keys & wide Unicode keys remain spec-exact. */"
        "  const arr = [];"
        "  arr['' + 2] = 99;"
        "  if (arr.length !== 3 || arr[2] !== 99) return -8;"
        "  const uObj = Object.create(null);"
        "  const uk = '\\u03B1' + '\\u03B2';"
        "  uObj[uk] = 7;"
        "  if (uObj[uk] !== 7) return -9;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, f2_strkey_src, "f2_strkey.js") == 1);

    /* OOM during dynamic string-key add inside js_try_set_property_string:
     * hold a live atom anchor before setting the memory limit and pass a runtime non-interned
     * string with identical content so js_find_existing_string_atom hits and add_property OOMs. */
    JSValue fn_add_oom = eval_val(ctx, "(function(o, k, v) { o[k] = v; })", "f2_strkey_oom_fn.js");
    JSValue fn_key_cnt =
        eval_val(ctx, "(function(o) { return Object.keys(o).length; })", "f2_strkey_cnt_fn.js");
    JSValue atom_anchor = eval_val(ctx, "({ oom_dyn_add_key: 1 })", "f2_atom_anchor.js");
    JSValue oom_target = eval_val(ctx, "Object.create(null)", "f2_strkey_oom_obj.js");
    JSValue oom_key =
        eval_val(ctx, "((a, b) => a + b)('oom_dyn_', 'add_key')", "f2_strkey_oom_key.js");
    JSValue oom_val = eval_val(ctx, "({ payload: 123 })", "f2_strkey_oom_val.js");
    JSValue warm_target = eval_val(ctx, "Object.create(null)", "f2_strkey_warm_obj.js");
    JSValue warm_key = eval_val(ctx, "((a, b) => a + b)('warm_', 'key')", "f2_strkey_warm_key.js");
    assert(!JS_IsException(fn_add_oom) && !JS_IsException(fn_key_cnt) &&
           !JS_IsException(atom_anchor) && !JS_IsException(oom_target) &&
           !JS_IsException(oom_key) && !JS_IsException(oom_val) && !JS_IsException(warm_target) &&
           !JS_IsException(warm_key));
    /* Pre-warm fn_add_oom so no lazy IC/frame allocation fires before add_property. */
    JSValue warm_args[3] = {warm_target, warm_key, oom_val};
    JSValue warm_r = JS_Call(ctx, fn_add_oom, JS_UNDEFINED, 3, warm_args);
    assert(!JS_IsException(warm_r));
    JS_FreeValue(ctx, warm_r);
    JS_FreeValue(ctx, warm_key);
    JS_FreeValue(ctx, warm_target);
    /* Keep empty null-proto shape refcount >= 2 so add_property must allocate a new shape. */
    JSValue null_anchor = eval_val(ctx, "Object.create(null)", "f2_null_anchor.js");
    assert(!JS_IsException(null_anchor));
    /* Enter capped mode before measuring. The first limit drains idle pools,
     * which would otherwise give add_property unexpected allocation headroom. */
    JS_SetMemoryLimit(rt, SIZE_MAX);
    JSMemoryUsage cur;
    JS_ComputeMemoryUsage(rt, &cur);
    JS_SetMemoryLimit(rt, (size_t)cur.malloc_size);
    JSValue oom_args[3] = {oom_target, oom_key, oom_val};
    JSValue oom_r = JS_Call(ctx, fn_add_oom, JS_UNDEFINED, 3, oom_args);
    assert(JS_IsException(oom_r));
    JS_SetMemoryLimit(rt, (size_t)-1);
    JS_FreeValue(ctx, JS_GetException(ctx));
    /* Target must remain unmodified with zero own keys after failed add_property. */
    JSValue cnt_before = JS_Call(ctx, fn_key_cnt, JS_UNDEFINED, 1, &oom_target);
    int32_t n_before = -1;
    assert(!JS_IsException(cnt_before) && JS_ToInt32(ctx, &n_before, cnt_before) == 0 &&
           n_before == 0);
    JS_FreeValue(ctx, cnt_before);
    /* After lifting the limit, retrying the exact same call must succeed. */
    JSValue retry_r = JS_Call(ctx, fn_add_oom, JS_UNDEFINED, 3, oom_args);
    assert(!JS_IsException(retry_r));
    JS_FreeValue(ctx, retry_r);
    JSValue cnt_after = JS_Call(ctx, fn_key_cnt, JS_UNDEFINED, 1, &oom_target);
    int32_t n_after = -1;
    assert(!JS_IsException(cnt_after) && JS_ToInt32(ctx, &n_after, cnt_after) == 0 && n_after == 1);
    JS_FreeValue(ctx, cnt_after);
    JSValue check_val = JS_GetPropertyStr(ctx, oom_target, "oom_dyn_add_key");
    assert(!JS_IsException(check_val) && JS_IsStrictEqual(ctx, check_val, oom_val) == 1);
    JS_FreeValue(ctx, check_val);
    JS_FreeValue(ctx, null_anchor);
    JS_FreeValue(ctx, oom_val);
    JS_FreeValue(ctx, oom_key);
    JS_FreeValue(ctx, oom_target);
    JS_FreeValue(ctx, atom_anchor);
    JS_FreeValue(ctx, fn_key_cnt);
    JS_FreeValue(ctx, fn_add_oom);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static JSValue f3_pass_obj_ctor(JSContext *ctx, JSValueConst new_target, int argc,
                                JSValueConst *argv)
{
    (void)new_target;
    return argc > 0 ? JS_DupValue(ctx, argv[0]) : JS_UNDEFINED;
}

static JSClassID f3_priv_oom_class_id;
static int f3_priv_oom_finalized;
static JSValue f3_priv_oom_holder;

static void f3_priv_oom_finalizer(JSRuntime *rt, JSValue val)
{
    (void)rt;
    (void)val;
    f3_priv_oom_finalized++;
}

static JSValue f3_get_oom_val(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_DupValue(ctx, f3_priv_oom_holder);
}

static void test_wave_f3_private_getters_proxy_bound(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    QJSTurboOptions rt_opts;
    QJS_TurboOptionsInit(&rt_opts);
    rt_opts.property_ic_warmup = 0;
    assert(JS_SetRuntimeTurboOptions(rt, &rt_opts) == 0);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* F3.1 + F3.2: ES2022 #private fields (12 fields crossing inline->heap growth, duplicate/
     * non-extensible/Proxy stamping, distinct class symbols) and frame-free #private / Symbol
     * lazy & guarded getters (Hono Context.req/res/executionCtx + H3 H3Event.res patterns). */
    const char *f3_priv_src =
        "(function() {"
        "  'use strict';"
        "  let reqInits = 0, resInits = 0, h3Inits = 0;"
        "  const kEventRes = Symbol('h3.res');"
        "  class FakeCtx {"
        "    #f1; #f2; #f3; #f4; #f5; #f6; #f7; #f8; #f9; #req; #res; #exec;"
        "    constructor(id, exec) {"
        "      this.#f1 = id; this.#f2 = id + 1; this.#f3 = id + 2; this.#f4 = id + 3;"
        "      this.#f5 = id + 4; this.#f6 = id + 5; this.#f7 = id + 6; this.#f8 = id + 7;"
        "      this.#f9 = id + 8; this.#req = undefined; this.#res = undefined; this.#exec = exec;"
        "    }"
        "    get raw() { return this.#f1; }"
        "    setRaw(v) { this.#f1 = v; }"
        "    sumAll() {"
        "      return this.#f1 + this.#f2 + this.#f3 + this.#f4 + this.#f5 +"
        "             this.#f6 + this.#f7 + this.#f8 + this.#f9;"
        "    }"
        "    get req() { this.#req ?\?= { id: this.#f1, n: ++reqInits }; return this.#req; }"
        "    setReqRaw(v) { this.#req = v; }"
        "    get res() { return this.#res ||= { id: this.#f2, n: ++resInits }; }"
        "    setResRaw(v) { this.#res = v; }"
        "    get executionCtx() { if (this.#exec) return this.#exec; throw new Error('no exec'); }"
        "    get h3res() { return this[kEventRes] ||= { id: this.#f3, n: ++h3Inits }; }"
        "  }"
        "  function readGetters(c) { return [c.raw, c.req, c.res, c.executionCtx, c.h3res]; }"
        "  const execObj = { waitUntil: 1 };"
        "  for (let i = 0; i < 48; i++) {"
        "    const c = new FakeCtx(i, execObj);"
        "    if (c.sumAll() !== 9 * i + 36) return -1;"
        "    const r0 = readGetters(c);"
        "    const r1 = readGetters(c);"
        "    if (r0[0] !== i || r1[0] !== i) return -2;"
        "    if (r0[1] !== r1[1] || r0[1].id !== i) return -3;"
        "    if (r0[2] !== r1[2] || r0[2].id !== i + 1) return -4;"
        "    if (r0[3] !== execObj || r1[3] !== execObj) return -5;"
        "    if (r0[4] !== r1[4] || r0[4].id !== i + 2) return -6;"
        "    c.setRaw(i + 100);"
        "    if (c.raw !== i + 100) return -7;"
        "  }"
        "  if (reqInits !== 48 || resInits !== 48 || h3Inits !== 48) return -8;"
        "  /* Non-nullish falsy values (0, '', false) MUST NOT re-trigger nullish assign, but MUST re-trigger ||=. */"
        "  const cEdge = new FakeCtx(7, null);"
        "  cEdge.setReqRaw(0); if (cEdge.req !== 0 || reqInits !== 48) return -9;"
        "  cEdge.setReqRaw(''); if (cEdge.req !== '' || reqInits !== 48) return -10;"
        "  cEdge.setReqRaw(false); if (cEdge.req !== false || reqInits !== 48) return -11;"
        "  cEdge.setReqRaw(null); const reReq = cEdge.req;"
        "  if (!reReq || reqInits !== 49) return -12;"
        "  cEdge.setResRaw(0); const reRes = cEdge.res;"
        "  if (!reRes || resInits !== 49) return -13;"
        "  /* Guarded getter MUST throw when private field is falsy. */"
        "  let execThrew = false;"
        "  try { void cEdge.executionCtx; } catch (e) { execThrew = (e.message === 'no exec'); }"
        "  if (!execThrew) return -14;"
        "  /* Foreign receiver without private brand MUST throw TypeError on all private getters. */"
        "  for (const prop of ['raw', 'req', 'res', 'executionCtx']) {"
        "    let threw = false;"
        "    try { Reflect.get(FakeCtx.prototype, prop, {}); } catch (e) { threw = (e instanceof TypeError); }"
        "    if (!threw) return -15;"
        "  }"
        "  /* Own accessor for kEventRes or exotic Proxy receiver MUST NOT be bypassed by Symbol getter. */"
        "  const cAcc = new FakeCtx(1, execObj);"
        "  let ownSymGets = 0;"
        "  const customH3 = { custom: true };"
        "  Object.defineProperty(cAcc, kEventRes, { configurable: true, get() { ownSymGets++; return customH3; } });"
        "  if (cAcc.h3res !== customH3 || ownSymGets !== 1) return -16;"
        "  let proxySymGets = 0;"
        "  const pEv = new Proxy(new FakeCtx(2, execObj), {"
        "    get(t, k, r) { if (k === kEventRes) { proxySymGets++; return customH3; } return Reflect.get(t, k, r); }"
        "  });"
        "  if (pEv.h3res !== customH3 || proxySymGets !== 1) return -17;"
        "  /* Duplicate private field, non-extensible receiver, Proxy stamping, distinct class symbols. */"
        "  class PassBase { constructor(o) { if (o !== undefined) return o; } }"
        "  class PrivSub extends PassBase { #x = 42; getX() { return this.#x; } setX(v) { this.#x = v; } }"
        "  const ps = new PrivSub();"
        "  let dupThrew = false;"
        "  try { new PrivSub(ps); } catch (e) { dupThrew = (e instanceof TypeError); }"
        "  if (!dupThrew) return -18;"
        "  let nonExtThrew = false;"
        "  try { new PrivSub(Object.preventExtensions({})); } catch (e) { nonExtThrew = (e instanceof TypeError); }"
        "  if (!nonExtThrew) return -19;"
        "  const stampedProxy = new PrivSub(new Proxy({}, {}));"
        "  if (PrivSub.prototype.getX.call(stampedProxy) !== 42) return -20;"
        "  PrivSub.prototype.setX.call(stampedProxy, 99);"
        "  if (PrivSub.prototype.getX.call(stampedProxy) !== 99) return -21;"
        "  const mkClass = () => class { #k; constructor(v) { this.#k = v; } get k() { return this.#k; } };"
        "  const C1 = mkClass(), C2 = mkClass();"
        "  const i1 = new C1(11), i2 = new C2(22);"
        "  if (i1.k !== 11 || i2.k !== 22) return -22;"
        "  let crossThrew = false;"
        "  try { Reflect.get(C1.prototype, 'k', i2); } catch (e) { crossThrew = (e instanceof TypeError); }"
        "  if (!crossThrew) return -23;"
        "  /* Replacing prototype direct-private getter MUST invalidate JS_IC_GETTER_FIELD. */"
        "  function readK(o) { return o.k; }"
        "  for (let i = 0; i < 32; i++) if (readK(i1) !== 11) return -24;"
        "  Object.defineProperty(C1.prototype, 'k', { configurable: true, get() { return 777; } });"
        "  if (readK(i1) !== 777) return -25;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, f3_priv_src, "f3_priv_getters.js") == 1);

    /* F3.3: Proxy get/set invariant fast-skip, plain/accessor/inherited handler traps,
     * and zero-bound-arg Function.prototype.bind direct dispatch. */
    const char *f3_proxy_bound_src =
        "(function() {"
        "  'use strict';"
        "  /* Hot configurable & absent target properties on Proxy (itty-router pattern). */"
        "  const target = { a: 1, b: 2 };"
        "  const p = new Proxy(target, {"
        "    get(t, k, r) { return k in t ? t[k] * 10 : 'dyn:' + String(k); },"
        "    set(t, k, v) { t[k] = v; return true; }"
        "  });"
        "  for (let i = 0; i < 64; i++) {"
        "    if (p.a !== 10 || p.b !== 20 || p.missing !== 'dyn:missing') return -1;"
        "    p.c = i;"
        "    if (target.c !== i) return -2;"
        "  }"
        "  /* Non-configurable non-writable data invariant MUST throw on mismatch. */"
        "  Object.defineProperty(target, 'locked', { value: 5, writable: false, configurable: false });"
        "  let invGetThrew = false;"
        "  try { void p.locked; } catch (e) { invGetThrew = (e instanceof TypeError); }"
        "  if (!invGetThrew) return -3;"
        "  const pMatch = new Proxy(target, { get(t, k) { return t[k]; }, set() { return true; } });"
        "  if (pMatch.locked !== 5) return -4;"
        "  let invSetThrew = false;"
        "  try { pMatch.locked = 6; } catch (e) { invSetThrew = (e instanceof TypeError); }"
        "  if (!invSetThrew) return -5;"
        "  /* Non-configurable accessor with undefined getter/setter MUST enforce invariants. */"
        "  Object.defineProperty(target, 'writeOnly', { set() {}, configurable: false });"
        "  const pAcc = new Proxy(target, { get() { return 1; }, set() { return true; } });"
        "  let invAccGetThrew = false;"
        "  try { void pAcc.writeOnly; } catch (e) { invAccGetThrew = (e instanceof TypeError); }"
        "  if (!invAccGetThrew) return -6;"
        "  Object.defineProperty(target, 'readOnly', { get() { return 3; }, configurable: false });"
        "  let invAccSetThrew = false;"
        "  try { pAcc.readOnly = 9; } catch (e) { invAccSetThrew = (e instanceof TypeError); }"
        "  if (!invAccSetThrew) return -7;"
        "  /* Handler with accessor trap & inherited trap MUST still be observed. */"
        "  let hTrapGets = 0;"
        "  const pGetterH = new Proxy({ x: 3 }, {"
        "    get get() { hTrapGets++; return (t, k) => t[k] + 1; }"
        "  });"
        "  if (pGetterH.x !== 4 || hTrapGets !== 1) return -8;"
        "  const protoH = { get(t, k) { return t[k] + 2; } };"
        "  const pInhH = new Proxy({ x: 3 }, Object.create(protoH));"
        "  if (pInhH.x !== 5) return -9;"
        "  /* Nested Proxy target (exotic target) MUST run inner getOwnPropertyDescriptor trap. */"
        "  let innerGopd = 0;"
        "  const innerP = new Proxy({ z: 1 }, {"
        "    getOwnPropertyDescriptor(t, k) { innerGopd++; return Reflect.getOwnPropertyDescriptor(t, k); }"
        "  });"
        "  const outerP = new Proxy(innerP, { get() { return 99; } });"
        "  if (outerP.z !== 99 || innerGopd !== 1) return -10;"
        "  /* Revoked Proxy MUST throw TypeError. */"
        "  const rev = Proxy.revocable({ a: 1 }, { get(t, k) { return t[k]; } });"
        "  rev.revoke();"
        "  let revThrew = false;"
        "  try { void rev.proxy.a; } catch (e) { revThrew = (e instanceof TypeError); }"
        "  if (!revThrew) return -11;"
        "  /* Zero-bound-arg Function.prototype.bind direct dispatch + construct + new.target. */"
        "  const host = { base: 100 };"
        "  function add(a, b, c) { return this.base + a + (b || 0) + (c || 0); }"
        "  const b0 = add.bind(host);"
        "  const b2 = add.bind(host, 10, 20);"
        "  const bChain = b0.bind({ base: 999 });"
        "  for (let i = 0; i < 64; i++) {"
        "    if (b0(i, 1, 2) !== 103 + i) return -12;"
        "    if (b2(i) !== 130 + i) return -13;"
        "    if (bChain(i) !== 100 + i) return -14;"
        "  }"
        "  class Box { constructor(x, y) { this.x = x; this.y = y; this.nt = new.target; } }"
        "  class SubBox extends Box {}"
        "  const BoundBox = Box.bind(null);"
        "  const bx1 = new BoundBox(3, 4);"
        "  if (bx1.x !== 3 || bx1.y !== 4 || bx1.nt !== Box) return -15;"
        "  const bx2 = Reflect.construct(BoundBox, [5, 6], SubBox);"
        "  if (bx2.x !== 5 || bx2.y !== 6 || bx2.nt !== SubBox) return -16;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, f3_proxy_bound_src, "f3_proxy_bound.js") == 1);

    /* P1-01: IsHTMLDDA host objects have Boolean(obj) === false; ||=/if-guard getters MUST
     * run their fallback/RHS initializer while ??= MUST preserve the IsHTMLDDA object. */
    JSValue dda_obj = JS_NewObject(ctx);
    assert(!JS_IsException(dda_obj));
    JS_SetIsHTMLDDA(ctx, dda_obj);
    JSValue fn_dda = eval_val(
        ctx,
        "(function(dda) {"
        "  'use strict';"
        "  if (Boolean(dda) !== false) return -1;"
        "  let reqInits = 0, resInits = 0, symInits = 0;"
        "  const kSym = Symbol('dda.res');"
        "  class DdaCtx {"
        "    #req; #res; #exec;"
        "    constructor(v) { this.#req = v; this.#res = v; this.#exec = v; this[kSym] = v; }"
        "    get req() { this.#req ?\?= { tag: 'req', n: ++reqInits }; return this.#req; }"
        "    get res() { return this.#res ||= { tag: 'res', n: ++resInits }; }"
        "    get exec() { if (this.#exec) return this.#exec; throw new Error('no exec'); }"
        "    get symRes() { return this[kSym] ||= { tag: 'sym', n: ++symInits }; }"
        "  }"
        "  const warm = new DdaCtx({ truthy: true });"
        "  function readAll(c) { return [c.req, c.res, c.exec, c.symRes]; }"
        "  for (let i = 0; i < 32; i++) readAll(warm);"
        "  if (reqInits !== 0 || resInits !== 0 || symInits !== 0) return -2;"
        "  const c = new DdaCtx(dda);"
        "  /* nullish assign MUST preserve IsHTMLDDA with 0 RHS side effects. */"
        "  if (c.req !== dda || reqInits !== 0) return -3;"
        "  /* ||= on #private MUST run RHS initializer once and replace dda. */"
        "  const r1 = c.res;"
        "  if (r1 === dda || !r1 || r1.tag !== 'res' || resInits !== 1) return -4;"
        "  if (c.res !== r1 || resInits !== 1) return -5;"
        "  /* Guarded if (this.#exec) MUST treat IsHTMLDDA as falsy and throw. */"
        "  let execThrew = false;"
        "  try { void c.exec; } catch (e) { execThrew = (e.message === 'no exec'); }"
        "  if (!execThrew) return -6;"
        "  /* ||= on Symbol MUST run RHS initializer once and replace dda. */"
        "  const s1 = c.symRes;"
        "  if (s1 === dda || !s1 || s1.tag !== 'sym' || symInits !== 1) return -7;"
        "  if (c.symRes !== s1 || symInits !== 1) return -8;"
        "  return 1;"
        "})",
        "f3_ishtmldda.js");
    assert(!JS_IsException(fn_dda));
    JSValue dda_res = JS_Call(ctx, fn_dda, JS_UNDEFINED, 1, &dda_obj);
    int32_t dda_code = 0;
    assert(!JS_IsException(dda_res) && JS_ToInt32(ctx, &dda_code, dda_res) == 0 && dda_code == 1);
    JS_FreeValue(ctx, dda_res);
    JS_FreeValue(ctx, fn_dda);
    JS_FreeValue(ctx, dda_obj);

    /* OOM during JS_DefinePrivateField transition (must fail cleanly and release refcounted val):
     * C base constructor returns o with zero allocation in super(o), #p = getVal() supplies a
     * refcounted host object with an observable finalizer directly to OP_define_private_field,
     * and 2-slot {a:1,b:2} forces qjs_priv_field_define_fast to grow prop storage 2 -> 6 slots. */
    f3_priv_oom_class_id = 0;
    f3_priv_oom_finalized = 0;
    JS_NewClassID(rt, &f3_priv_oom_class_id);
    JSClassDef oom_cls_def = {"F3PrivOomProbe", f3_priv_oom_finalizer, NULL, NULL, NULL};
    assert(JS_NewClass(rt, f3_priv_oom_class_id, &oom_cls_def) == 0);
    JSValue priv_val = JS_NewObjectClass(ctx, f3_priv_oom_class_id);
    assert(!JS_IsException(priv_val));
    f3_priv_oom_holder = priv_val;
    JSValue pass_base =
        JS_NewCFunction2(ctx, f3_pass_obj_ctor, "PassBase", 1, JS_CFUNC_constructor, 0);
    assert(JS_SetPropertyStr(ctx, pass_base, "prototype", JS_NewObject(ctx)) >= 0);
    JSValue get_val_fn = JS_NewCFunction(ctx, f3_get_oom_val, "getVal", 0);
    JSValue mk_oom = eval_val(ctx,
                              "(function(Base, getVal) {"
                              "  class S extends Base {"
                              "    #p = getVal();"
                              "    constructor(o) { super(o); }"
                              "    static read(o) { return o.#p; }"
                              "  }"
                              "  return { S, read: (o) => S.read(o) };"
                              "})",
                              "f3_priv_oom_fn.js");
    JSValue mk_args[2] = {pass_base, get_val_fn};
    JSValue fn_priv_oom = JS_Call(ctx, mk_oom, JS_UNDEFINED, 2, mk_args);
    JS_FreeValue(ctx, mk_oom);
    JS_FreeValue(ctx, get_val_fn);
    JS_FreeValue(ctx, pass_base);
    JSValue ctor_s = JS_GetPropertyStr(ctx, fn_priv_oom, "S");
    JSValue fn_read = JS_GetPropertyStr(ctx, fn_priv_oom, "read");
    JSValue priv_warm_obj = eval_val(ctx, "({ a: 1, b: 2 })", "f3_priv_warm_obj.js");
    JSValue priv_oom_obj = eval_val(ctx, "({ a: 1, b: 2 })", "f3_priv_oom_obj.js");
    assert(!JS_IsException(fn_priv_oom) && !JS_IsException(ctor_s) && !JS_IsException(fn_read) &&
           !JS_IsException(priv_warm_obj) && !JS_IsException(priv_oom_obj));
    JSValue pwarm_r = JS_CallConstructor(ctx, ctor_s, 1, &priv_warm_obj);
    assert(!JS_IsException(pwarm_r));
    JS_FreeValue(ctx, pwarm_r);
    JSMemoryUsage pcur;
    JS_ComputeMemoryUsage(rt, &pcur);
    JS_SetMemoryLimit(rt, (size_t)pcur.malloc_size);
    JSValue poom_r = JS_CallConstructor(ctx, ctor_s, 1, &priv_oom_obj);
    assert(JS_IsException(poom_r));
    JS_SetMemoryLimit(rt, (size_t)-1);
    JS_FreeValue(ctx, JS_GetException(ctx));
    /* External ref must remain alive and failed define must NOT have stamped #p. */
    assert(f3_priv_oom_finalized == 0);
    JSValue pread_fail = JS_Call(ctx, fn_read, JS_UNDEFINED, 1, &priv_oom_obj);
    assert(JS_IsException(pread_fail));
    JS_FreeValue(ctx, JS_GetException(ctx));
    /* Retry after lifting memory limit must succeed and expose #p === priv_val. */
    JSValue pretry_r = JS_CallConstructor(ctx, ctor_s, 1, &priv_oom_obj);
    assert(!JS_IsException(pretry_r));
    JS_FreeValue(ctx, pretry_r);
    JSValue pread_ok = JS_Call(ctx, fn_read, JS_UNDEFINED, 1, &priv_oom_obj);
    assert(!JS_IsException(pread_ok) && JS_IsStrictEqual(ctx, pread_ok, priv_val) == 1);
    JS_FreeValue(ctx, pread_ok);
    JS_FreeValue(ctx, priv_oom_obj);
    JS_FreeValue(ctx, priv_warm_obj);
    JS_FreeValue(ctx, fn_read);
    JS_FreeValue(ctx, ctor_s);
    JS_FreeValue(ctx, fn_priv_oom);
    f3_priv_oom_holder = JS_UNDEFINED;
    JS_FreeValue(ctx, priv_val);
    JS_RunGC(rt);
    /* Releasing the final external reference must finalize priv_val exactly once (no leak). */
    assert(f3_priv_oom_finalized == 1);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_wave_f4_json_concat_slice(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* F4.1: JSON.stringify fast path + batch 8-bit quoting + full spec bailouts. */
    const char *f4_json_src =
        "(function() {"
        "  'use strict';"
        "  /* Complex nested DTO with null-proto, arrays, ints, floats, booleans, null, skips. */"
        "  const np = Object.create(null); np.k = 'v'; np.u = undefined; np.fn = () => 1;"
        "  const dto = {"
        "    id: 'ord-42', n0: 0, nMin: -2147483648, nMax: 2147483647,"
        "    fNeg0: -0, fNaN: NaN, fInf: Infinity, fNInf: -Infinity, fVal: 1.5,"
        "    bT: true, bF: false, z: null, undef: undefined, sym: Symbol('s'), fn: () => 2,"
        "    arr: [1, undefined, Symbol('a'), () => 3, 'ok', -0, NaN, true, false, null],"
        "    np,"
        "  };"
        "  const expectDto = '{\"id\":\"ord-42\",\"n0\":0,\"nMin\":-2147483648,\"nMax\":2147483647,'"
        "    + '\"fNeg0\":0,\"fNaN\":null,\"fInf\":null,\"fNInf\":null,\"fVal\":1.5,'"
        "    + '\"bT\":true,\"bF\":false,\"z\":null,'"
        "    + '\"arr\":[1,null,null,null,\"ok\",0,null,true,false,null],\"np\":{\"k\":\"v\"}}';"
        "  for (let i = 0; i < 32; i++) {"
        "    if (JSON.stringify(dto) !== expectDto) return -1;"
        "  }"
        "  /* String escapes: empty, quotes, backslashes, controls 0x00..0x1f, Latin-1, UTF-16, lone surrogates. */"
        "  if (JSON.stringify('') !== '\"\"') return -2;"
        "  if (JSON.stringify('a\"b\\\\c\\bd\\fe\\nf\\rg\\th') !== '\"a\\\\\"b\\\\\\\\c\\\\bd\\\\fe\\\\nf\\\\rg\\\\th\"') return -3;"
        "  if (JSON.stringify('\\x00\\x07\\x0b\\x1f\\x7f\\u00e9\\u00ff') !== '\"\\\\u0000\\\\u0007\\\\u000b\\\\u001f\\x7f\\u00e9\\u00ff\"') return -4;"
        "  if (JSON.stringify('\\u4e2d\\u6587\\u{1F680}') !== '\"\\u4e2d\\u6587\\u{1F680}\"') return -5;"
        "  if (JSON.stringify('\\uD800a\\uDFFF') !== '\"\\\\ud800a\\\\udfff\"') return -6;"
        "  /* Pretty-print (space != undefined) exercises JS_ToQuotedString 8-bit fast path. */"
        "  if (JSON.stringify({ a: 'x\\n\"y' }, null, 2) !== '{\\n  \"a\": \"x\\\\n\\\\\"y\"\\n}') return -7;"
        "  /* Top-level undefined/symbol/function -> undefined. */"
        "  if (JSON.stringify(undefined) !== undefined || JSON.stringify(Symbol()) !== undefined ||"
        "      JSON.stringify(() => 1) !== undefined) return -8;"
        "  /* Own enumerable & non-enumerable toJSON MUST be called. */"
        "  const nonEnumTJ = { a: 1 };"
        "  Object.defineProperty(nonEnumTJ, 'toJSON', { value() { return 'custom'; }, enumerable: false });"
        "  if (JSON.stringify({ x: nonEnumTJ }) !== '{\"x\":\"custom\"}') return -9;"
        "  /* Prototype toJSON on Object.prototype, Array.prototype, Function.prototype MUST be called. */"
        "  Object.prototype.toJSON = function() { return 99; };"
        "  try { if (JSON.stringify({ a: 1 }) !== '99') return -10; } finally { delete Object.prototype.toJSON; }"
        "  Array.prototype.toJSON = function() { return 'arr'; };"
        "  try { if (JSON.stringify([1, 2]) !== '\"arr\"') return -11; } finally { delete Array.prototype.toJSON; }"
        "  Function.prototype.toJSON = function() { return 'fn'; };"
        "  try {"
        "    if (JSON.stringify({ f: () => 1 }) !== '{\"f\":\"fn\"}') return -12;"
        "    if (JSON.stringify([() => 1]) !== '[\"fn\"]') return -13;"
        "  } finally { delete Function.prototype.toJSON; }"
        "  /* Date, boxed primitives, BigInt error, circular ref error, numeric key order, getter, sparse, Proxy. */"
        "  if (JSON.stringify({ d: new Date(0), n: new Number(7), s: new String('hi'), b: new Boolean(false) }) !=="
        "      '{\"d\":\"1970-01-01T00:00:00.000Z\",\"n\":7,\"s\":\"hi\",\"b\":false}') return -14;"
        "  let biThrew = false; try { JSON.stringify({ x: 1n }); } catch (e) { biThrew = (e instanceof TypeError); }"
        "  if (!biThrew) return -15;"
        "  const cyc = {}; cyc.self = cyc;"
        "  let cycThrew = false; try { JSON.stringify(cyc); } catch (e) { cycThrew = (e instanceof TypeError); }"
        "  if (!cycThrew) return -16;"
        "  const cycA = []; cycA.push(cycA);"
        "  let cycAThrew = false; try { JSON.stringify(cycA); } catch (e) { cycAThrew = (e instanceof TypeError); }"
        "  if (!cycAThrew) return -17;"
        "  if (JSON.stringify({ b: 1, '2': 2, '0': 0, a: 3 }) !== '{\"0\":0,\"2\":2,\"b\":1,\"a\":3}') return -18;"
        "  let gCalls = 0;"
        "  if (JSON.stringify({ get g() { gCalls++; return 8; } }) !== '{\"g\":8}' || gCalls !== 1) return -19;"
        "  const sparse = [1, , 3];"
        "  if (JSON.stringify(sparse) !== '[1,null,3]') return -20;"
        "  let pTraps = 0;"
        "  const px = new Proxy({ k: 5 }, { get(t, k) { pTraps++; return t[k]; } });"
        "  if (JSON.stringify(px) !== '{\"k\":5}' || pTraps === 0) return -21;"
        "  /* String rope inside JSON. */"
        "  const rope = 'a'.repeat(128) + 'b'.repeat(128);"
        "  if (JSON.stringify({ r: rope }).length !== 256 + 8) return -22;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, f4_json_src, "f4_json.js") == 1);

    /* IsHTMLDDA inside JSON.stringify (matches QuickJS-NG {}). */
    JSValue dda = JS_NewObject(ctx);
    JS_SetIsHTMLDDA(ctx, dda);
    JSValue fn_json_dda =
        eval_val(ctx, "(function(d) { return JSON.stringify({ x: d }); })", "f4_json_dda.js");
    JSValue jd_res = JS_Call(ctx, fn_json_dda, JS_UNDEFINED, 1, &dda);
    const char *jd_str = JS_ToCString(ctx, jd_res);
    assert(jd_str && strcmp(jd_str, "{\"x\":{}}") == 0);
    JS_FreeCString(ctx, jd_str);
    JS_FreeValue(ctx, jd_res);
    JS_FreeValue(ctx, fn_json_dda);
    JS_FreeValue(ctx, dda);

    /* F4.2 + F4.3: string+int32 / int32+string concat and String.slice / substring fast paths. */
    const char *f4_str_src =
        "(function() {"
        "  'use strict';"
        "  /* Template literals and string+int32 / int32+string edge values. */"
        "  for (let i = 0; i < 64; i++) {"
        "    const s1 = `acme-${i}`;"
        "    const s2 = `SKU-${1000 + i}`;"
        "    if (s1 !== 'acme-' + String(i) || s2 !== 'SKU-' + String(1000 + i)) return -1;"
        "    if (i + '-tail' !== String(i) + '-tail') return -2;"
        "  }"
        "  if ('' + 0 !== '0' || '' + 9 !== '9' || 0 + '' !== '0' || 9 + '' !== '9') return -3;"
        "  if ('min=' + -2147483648 !== 'min=-2147483648') return -4;"
        "  if (2147483647 + '=max' !== '2147483647=max') return -5;"
        "  if ('\\u03b1\\u03b2' + 42 !== '\\u03b1\\u03b242' || 42 + '\\u03b1\\u03b2' !== '42\\u03b1\\u03b2') return -6;"
        "  const longLhs = 'z'.repeat(200);"
        "  if ((longLhs + 99).length !== 202 || !(longLhs + 99).endsWith('99')) return -7;"
        "  /* String.prototype.slice & substring fast paths + INT32_MIN / wide / coercion edges. */"
        "  const qs = 'region=eu-west&sort=desc&currency=EUR&limit=8';"
        "  for (let i = 0; i < 64; i++) {"
        "    if (qs.slice(0, 6) !== 'region' || qs.slice(7, 14) !== 'eu-west') return -8;"
        "    if (qs.slice(0) !== qs || qs.slice(0, qs.length) !== qs) return -9;"
        "    if (qs.slice(10, 5) !== '' || qs.slice(-1) !== '8' || qs.slice(-7, -2) !== 'limit') return -10;"
        "    if (qs.slice(-2147483648, 6) !== 'region' || qs.slice(0, 2147483647) !== qs) return -11;"
        "    if (qs.substring(0, 6) !== 'region' || qs.substring(6, 0) !== 'region') return -12;"
        "    if (qs.substring(-100, 6) !== 'region' || qs.substring(0) !== qs) return -13;"
        "    if (qs.substring(5, 5) !== '' || qs.substring(qs.length - 1) !== '8') return -14;"
        "  }"
        "  const ws = '\\u03b1\\u03b2\\u03b3\\u03b4';"
        "  if (ws.slice(1, 3) !== '\\u03b2\\u03b3' || ws.substring(3, 1) !== '\\u03b2\\u03b3') return -15;"
        "  if (qs.slice(1.9, NaN) !== '' || qs.slice({ valueOf() { return 0; } }, 6) !== 'region') return -16;"
        "  if (String.prototype.slice.call(12345, 1, 4) !== '234') return -17;"
        "  if (String.prototype.substring.call(12345, 4, 1) !== '234') return -18;"
        "  /* P1-01: JSON arrays with trailing holes / inherited getters MUST fall back cleanly. */"
        "  const emptyNullArr = Object.setPrototypeOf(new Array(3), null);"
        "  if (JSON.stringify(emptyNullArr) !== '[null,null,null]') return -19;"
        "  const holeProto = {};"
        "  let holeGets = 0;"
        "  Object.defineProperty(holeProto, 2, { get() { holeGets++; return 'inherited'; } });"
        "  const tailHole = [1];"
        "  tailHole.length = 3;"
        "  Object.setPrototypeOf(tailHole, holeProto);"
        "  if (JSON.stringify(tailHole) !== '[1,null,\"inherited\"]' || holeGets !== 1) return -20;"
        "  if (JSON.stringify([tailHole]) !== '[[1,null,\"inherited\"]]' || holeGets !== 2) return -21;"
        "  if (JSON.stringify([1, 2, 3]) !== '[1,2,3]') return -22;"
        "  if (JSON.stringify({ id: 5, rows: [1, 2, 3] }) !== '{\"id\":5,\"rows\":[1,2,3]}') return -23;"
        "  /* P1-02: Threshold-adjacent short (1024) and long (1025) 8-bit slice/substring parity. */"
        "  const big8 = 'a'.repeat(4096);"
        "  if (big8.slice(1, 1025).length !== 1024 || big8.slice(1, 1026).length !== 1025) return -24;"
        "  if (big8.substring(1, 1025).length !== 1024 || big8.substring(1, 1026).length !== 1025) return -25;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, f4_str_src, "f4_str_slice.js") == 1);

    /* P1-02: Long 8-bit slice() & substring() MUST share parent via JS_STRING_KIND_SLICE
     * (low retained memory across 32x64 KiB slices AND succeeding under an 8,192 B budget). */
    {
        JSValue long_s = eval_val(ctx, "'x'.repeat(65536)", "f4_long_s.js");
        JSValue fn_sl32 = eval_val(
            ctx,
            "(function(s, useSub) {"
            "  const out = new Array(32);"
            "  for (let i = 0; i < 32; i++)"
            "    out[i] = useSub ? s.substring(i + 1, 65536 - i) : s.slice(i + 1, 65536 - i);"
            "  return out;"
            "})",
            "f4_sl32.js");
        JSValue fn_one_sl =
            eval_val(ctx, "(function(s) { return s.slice(1, 65535); })", "f4_sl1.js");
        JSValue fn_one_sub =
            eval_val(ctx, "(function(s) { return s.substring(1, 65535); })", "f4_sub1.js");
        assert(!JS_IsException(long_s) && !JS_IsException(fn_sl32) && !JS_IsException(fn_one_sl) &&
               !JS_IsException(fn_one_sub));
        for (int use_sub = 0; use_sub < 2; use_sub++) {
            JSValue args[2] = {long_s, JS_NewBool(ctx, use_sub)};
            JS_RunGC(rt);
            JSMemoryUsage m0, m1;
            JS_ComputeMemoryUsage(rt, &m0);
            JSValue arr = JS_Call(ctx, fn_sl32, JS_UNDEFINED, 2, args);
            assert(!JS_IsException(arr));
            JS_ComputeMemoryUsage(rt, &m1);
            /* 32 shared JS_STRING_KIND_SLICE descriptors cost ~1.5 KiB, NOT ~2 MiB! */
            assert(m1.malloc_size - m0.malloc_size < 16384);
            JS_FreeValue(ctx, arr);
        }
        /* Tight 8,192 B headroom: both slice() and substring() on a 64 KiB string MUST succeed. */
        JSValue w_sl = JS_Call(ctx, fn_one_sl, JS_UNDEFINED, 1, &long_s);
        JSValue w_sub = JS_Call(ctx, fn_one_sub, JS_UNDEFINED, 1, &long_s);
        assert(!JS_IsException(w_sl) && !JS_IsException(w_sub));
        JS_FreeValue(ctx, w_sl);
        JS_FreeValue(ctx, w_sub);
        JS_RunGC(rt);
        JSMemoryUsage mb;
        JS_ComputeMemoryUsage(rt, &mb);
        JS_SetMemoryLimit(rt, (size_t)mb.malloc_size + 8192);
        JSValue r_sl = JS_Call(ctx, fn_one_sl, JS_UNDEFINED, 1, &long_s);
        JSValue r_sub = JS_Call(ctx, fn_one_sub, JS_UNDEFINED, 1, &long_s);
        JS_SetMemoryLimit(rt, (size_t)-1);
        assert(!JS_IsException(r_sl) && !JS_IsException(r_sub));
        size_t sl_len = 0, sub_len = 0;
        const char *sl_p = JS_ToCStringLen(ctx, &sl_len, r_sl);
        const char *sub_p = JS_ToCStringLen(ctx, &sub_len, r_sub);
        assert(sl_p && sub_p && sl_len == 65534 && sub_len == 65534);
        JS_FreeCString(ctx, sl_p);
        JS_FreeCString(ctx, sub_p);
        JS_FreeValue(ctx, r_sl);
        JS_FreeValue(ctx, r_sub);
        JS_FreeValue(ctx, fn_one_sub);
        JS_FreeValue(ctx, fn_one_sl);
        JS_FreeValue(ctx, fn_sl32);
        JS_FreeValue(ctx, long_s);
    }

    /* OOM during JSON.stringify fast path & string+int32 concat (clean throw, zero leak). */
    JSValue fn_joom = eval_val(ctx, "(function(o) { return JSON.stringify(o); })", "f4_joom_fn.js");
    JSValue big_dto =
        eval_val(ctx, "({ a: 'x'.repeat(200), b: [1, 2, 3, 'y'.repeat(200)] })", "f4_joom_dto.js");
    JSValue fn_coom = eval_val(ctx, "(function(s, n) { return s + n; })", "f4_coom_fn.js");
    JSValue c_str = eval_val(ctx, "'prefix-'.repeat(4)", "f4_coom_str.js");
    JSValue c_num = JS_NewInt32(ctx, 123456);
    assert(!JS_IsException(fn_joom) && !JS_IsException(big_dto) && !JS_IsException(fn_coom) &&
           !JS_IsException(c_str));
    /* Pre-warm both functions. */
    JSValue w1 = JS_Call(ctx, fn_joom, JS_UNDEFINED, 1, &big_dto);
    JSValue cargs[2] = {c_str, c_num};
    JSValue w2 = JS_Call(ctx, fn_coom, JS_UNDEFINED, 2, cargs);
    assert(!JS_IsException(w1) && !JS_IsException(w2));
    JS_FreeValue(ctx, w1);
    JS_FreeValue(ctx, w2);
    JSMemoryUsage cur;
    JS_ComputeMemoryUsage(rt, &cur);
    JS_SetMemoryLimit(rt, (size_t)cur.malloc_size);
    JSValue r_joom = JS_Call(ctx, fn_joom, JS_UNDEFINED, 1, &big_dto);
    assert(JS_IsException(r_joom));
    JS_SetMemoryLimit(rt, (size_t)-1);
    JS_FreeValue(ctx, JS_GetException(ctx));
    JS_ComputeMemoryUsage(rt, &cur);
    JS_SetMemoryLimit(rt, (size_t)cur.malloc_size);
    JSValue r_coom = JS_Call(ctx, fn_coom, JS_UNDEFINED, 2, cargs);
    assert(JS_IsException(r_coom));
    JS_SetMemoryLimit(rt, (size_t)-1);
    JS_FreeValue(ctx, JS_GetException(ctx));
    /* Retry both after lifting limit must succeed. */
    JSValue r_jok = JS_Call(ctx, fn_joom, JS_UNDEFINED, 1, &big_dto);
    JSValue r_cok = JS_Call(ctx, fn_coom, JS_UNDEFINED, 2, cargs);
    assert(!JS_IsException(r_jok) && !JS_IsException(r_cok));
    JS_FreeValue(ctx, r_jok);
    JS_FreeValue(ctx, r_cok);
    JS_FreeValue(ctx, c_str);
    JS_FreeValue(ctx, fn_coom);
    JS_FreeValue(ctx, big_dto);
    JS_FreeValue(ctx, fn_joom);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

typedef struct F4TrackAlloc {
    size_t live_allocs;
    size_t live_bytes;
    size_t total_allocs;
    size_t fail_countdown;
    size_t failed_allocs;
    size_t byte_limit;
} F4TrackAlloc;

static size_t f4_track_hdr_size(const void *ptr)
{
    const size_t *hdr = (const size_t *)((const uint8_t *)ptr - 16);
    return hdr[0];
}

static void *f4_track_malloc(void *opaque, size_t size)
{
    F4TrackAlloc *st = (F4TrackAlloc *)opaque;
    if (st->fail_countdown > 0 && --st->fail_countdown == 0) {
        st->failed_allocs++;
        return NULL;
    }
    if (st->byte_limit > 0 &&
        (st->live_bytes > st->byte_limit || size > st->byte_limit - st->live_bytes)) {
        st->failed_allocs++;
        return NULL;
    }
    size_t alloc_sz = size ? size : 1;
    uint8_t *raw = (uint8_t *)malloc(alloc_sz + 16);
    if (!raw)
        return NULL;
    ((size_t *)raw)[0] = size;
    st->live_allocs++;
    st->live_bytes += size;
    st->total_allocs++;
    return raw + 16;
}

static void *f4_track_calloc(void *opaque, size_t count, size_t size)
{
    size_t total = count * size;
    void *p = f4_track_malloc(opaque, total);
    if (p && total)
        memset(p, 0, total);
    return p;
}

static void f4_track_free(void *opaque, void *ptr)
{
    F4TrackAlloc *st = (F4TrackAlloc *)opaque;
    if (!ptr)
        return;
    size_t old_sz = f4_track_hdr_size(ptr);
    assert(st->live_allocs > 0 && st->live_bytes >= old_sz);
    st->live_allocs--;
    st->live_bytes -= old_sz;
    free((uint8_t *)ptr - 16);
}

static void *f4_track_realloc(void *opaque, void *ptr, size_t size)
{
    F4TrackAlloc *st = (F4TrackAlloc *)opaque;
    if (!ptr)
        return f4_track_malloc(opaque, size);
    if (size == 0) {
        f4_track_free(opaque, ptr);
        return NULL;
    }
    if (st->fail_countdown > 0 && --st->fail_countdown == 0) {
        st->failed_allocs++;
        return NULL;
    }
    size_t old_sz = f4_track_hdr_size(ptr);
    if (st->byte_limit > 0 && (st->live_bytes - old_sz > st->byte_limit ||
                               size > st->byte_limit - (st->live_bytes - old_sz))) {
        st->failed_allocs++;
        return NULL;
    }
    uint8_t *raw = (uint8_t *)realloc((uint8_t *)ptr - 16, size + 16);
    if (!raw)
        return NULL;
    ((size_t *)raw)[0] = size;
    st->live_bytes = st->live_bytes - old_sz + size;
    st->total_allocs++;
    return raw + 16;
}

static size_t f4_track_usable(const void *ptr)
{
    return ptr ? f4_track_hdr_size(ptr) : 0;
}

static const JSMallocFunctions f4_track_mf = {
    f4_track_calloc, f4_track_malloc, f4_track_free, f4_track_realloc, f4_track_usable,
};

static void test_wave_f4_json_dense_array_hit(void)
{
    /* P2-01: Verify standard dense arrays and array-bearing DTOs actually hit the fast
     * JSON.stringify path (both PORTABLE qjs_json_stringify_fast and native json.inc)
     * by proving they succeed under a tight memory headroom where the generic replacer=null
     * path (which allocates jsc->stack, JSPropertyEnum, JS_ToString, etc.) fails with OOM. */
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    JSValue arr_v = eval_val(ctx, "[[[[[1000, 2000, 3000]]]]]", "f4_jd_arr.js");
    JSValue dto_v = eval_val(
        ctx, "({ a: 1000, b: 2000, c: 3000, d: 4000, e: 5000, f: 6000, rows: [1000, 2000, 3000] })",
        "f4_jd_dto.js");
    assert(!JS_IsException(arr_v) && !JS_IsException(dto_v));

    JSValue inputs[2] = {arr_v, dto_v};
    const char *expected[2] = {
        "[[[[[1000,2000,3000]]]]]",
        "{\"a\":1000,\"b\":2000,\"c\":3000,\"d\":4000,\"e\":5000,\"f\":6000,\"rows\":[1000,2000,3000]}",
    };
    for (int k = 0; k < 2; k++) {
        /* Measure peak headroom: fast path needs only StringBuffer(256) (~280 B on 32-bit,
         * ~300 B on 64-bit) with stack seen[64]; generic path allocates jsc->stack +
         * js_object_keys + JS_ToString (> 380 B on 32-bit, > 500 B on 64-bit). */
        const size_t headroom = (sizeof(void *) == 4) ? 336 : 448;
        JS_RunGC(rt);
        JSMemoryUsage cur;
        JS_ComputeMemoryUsage(rt, &cur);
        size_t tight_limit = (size_t)cur.malloc_size + headroom;

        JS_SetMemoryLimit(rt, tight_limit);
        JSValue rf = JS_JSONStringify(ctx, inputs[k], JS_UNDEFINED, JS_UNDEFINED);
        JS_SetMemoryLimit(rt, (size_t)-1);
        assert(!JS_IsException(rf));
        const char *sf = JS_ToCString(ctx, rf);
        assert(sf && strcmp(sf, expected[k]) == 0);
        JS_FreeCString(ctx, sf);
        JS_FreeValue(ctx, rf);

        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &cur);
        JS_SetMemoryLimit(rt, (size_t)cur.malloc_size + headroom);
        JSValue rs = JS_JSONStringify(ctx, inputs[k], JS_NULL, JS_UNDEFINED);
        JS_SetMemoryLimit(rt, (size_t)-1);
        assert(JS_IsException(rs));
        JS_FreeValue(ctx, JS_GetException(ctx));
    }

    JS_FreeValue(ctx, dto_v);
    JS_FreeValue(ctx, arr_v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void f4_rejection_tracker(JSContext *ctx, JSValueConst promise, JSValueConst reason,
                                 bool is_handled, void *opaque)
{
    (void)ctx;
    (void)promise;
    (void)reason;
    int *cnt = (int *)opaque;
    if (!is_handled)
        (*cnt)++;
}

static void f4_promise_hook(JSContext *ctx, JSPromiseHookType type, JSValueConst promise,
                            JSValueConst parent_promise, void *opaque)
{
    (void)ctx;
    (void)promise;
    (void)parent_promise;
    int *cnt = (int *)opaque;
    if (type == JS_PROMISE_HOOK_INIT || type == JS_PROMISE_HOOK_RESOLVE)
        (*cnt)++;
}

static void drain_jobs(JSRuntime *rt)
{
    JSContext *jctx = NULL;
    int r;
    while ((r = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
    assert(r == 0);
}

static void test_wave_f4_pending_await(void)
{
    /* 1. 5-level async compose, FIFO microtask order (fulfill & reject),
     * rejection catch with 0 unhandled rejections, and Promise subclass/ctor fallback. */
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    int unhandled = 0;
    JS_SetHostPromiseRejectionTracker(rt, f4_rejection_tracker, &unhandled);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    const char *f4_await_src =
        "globalThis.__f4Done = 0;\n"
        "globalThis.__f4Err = '';\n"
        "(async function() {\n"
        "  /* 5-level pending middleware compose chain (repeated to exercise reaction/job2 pools). */\n"
        "  async function compose(depth) {\n"
        "    if (depth === 0) {\n"
        "      let r; const p = new Promise(res => { r = res; });\n"
        "      Promise.resolve().then(() => r(42));\n"
        "      return await p;\n"
        "    }\n"
        "    const v = await compose(depth - 1);\n"
        "    return v + depth;\n"
        "  }\n"
        "  for (let i = 0; i < 40; i++) {\n"
        "    const v = await compose(5);\n"
        "    if (v !== 42 + 15) throw new Error('compose:' + v);\n"
        "  }\n"
        "  /* Exact FIFO order: await before .then, and .then before await (fulfill). */\n"
        "  const ord1 = [];\n"
        "  let res1;\n"
        "  const p1 = new Promise(r => { res1 = r; });\n"
        "  const a1 = (async () => { const x = await p1; ord1.push('A:' + x); })();\n"
        "  const t1 = p1.then(x => { ord1.push('T:' + x); });\n"
        "  res1(7);\n"
        "  await Promise.all([a1, t1]);\n"
        "  if (ord1.join(',') !== 'A:7,T:7') throw new Error('fifo1:' + ord1.join(','));\n"
        "  const ord2 = [];\n"
        "  let res2;\n"
        "  const p2 = new Promise(r => { res2 = r; });\n"
        "  const t2 = p2.then(x => { ord2.push('T:' + x); });\n"
        "  const a2 = (async () => { const x = await p2; ord2.push('A:' + x); })();\n"
        "  res2(8);\n"
        "  await Promise.all([a2, t2]);\n"
        "  if (ord2.join(',') !== 'T:8,A:8') throw new Error('fifo2:' + ord2.join(','));\n"
        "  /* Exact FIFO order + handled suppression on pending rejection. */\n"
        "  const ord3 = [];\n"
        "  let rej3;\n"
        "  const p3 = new Promise((_, j) => { rej3 = j; });\n"
        "  const a3 = (async () => { try { await p3; } catch (e) { ord3.push('A:' + e); } })();\n"
        "  const t3 = p3.catch(e => { ord3.push('C:' + e); });\n"
        "  rej3('boom');\n"
        "  await Promise.all([a3, t3]);\n"
        "  if (ord3.join(',') !== 'A:boom,C:boom') throw new Error('fifo3:' + ord3.join(','));\n"
        "  /* Nested pending rejection bubbling through 4 async frames. */\n"
        "  async function failChain(d) {\n"
        "    if (d === 0) {\n"
        "      let j; const p = new Promise((_, rj) => { j = rj; });\n"
        "      Promise.resolve().then(() => j('deep-err'));\n"
        "      return await p;\n"
        "    }\n"
        "    return await failChain(d - 1);\n"
        "  }\n"
        "  let caught = '';\n"
        "  try { await failChain(4); } catch (e) { caught = String(e); }\n"
        "  if (caught !== 'deep-err') throw new Error('failChain:' + caught);\n"
        "  /* Own constructor property on pending Promise MUST bypass fast path. */\n"
        "  let ctorReads = 0;\n"
        "  let res4;\n"
        "  const p4 = new Promise(r => { res4 = r; });\n"
        "  Object.defineProperty(p4, 'constructor', { configurable: true, get() { ctorReads++; return Promise; } });\n"
        "  const a4 = (async () => await p4)();\n"
        "  res4(99);\n"
        "  if (await a4 !== 99 || ctorReads !== 1) throw new Error('ownCtor:' + ctorReads);\n"
        "  /* Subclass of Promise MUST bypass fast path. */\n"
        "  class SubP extends Promise {}\n"
        "  let res5;\n"
        "  const p5 = new SubP(r => { res5 = r; });\n"
        "  const a5 = (async () => await p5)();\n"
        "  res5(123);\n"
        "  if (await a5 !== 123) throw new Error('subP');\n"
        "  /* Cyclic unsettled pending Promise MUST be collected by GC without leaking. */\n"
        "  for (let i = 0; i < 8; i++) {\n"
        "    let resolveHeld;\n"
        "    const never = new Promise(r => { resolveHeld = r; });\n"
        "    const cyc = (async () => { const keep = never; await never; return keep || resolveHeld; })();\n"
        "    never._cyc = cyc;\n"
        "  }\n"
        "  globalThis.__f4Done = 1;\n"
        "})().catch(e => { globalThis.__f4Err = String(e); });\n";
    JSValue rv =
        JS_Eval(ctx, f4_await_src, strlen(f4_await_src), "f4_await.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(rv));
    JS_FreeValue(ctx, rv);
    drain_jobs(rt);
    JS_RunGC(rt);
    assert(eval_int32(ctx, "globalThis.__f4Done", "f4_await_check.js") == 1);
    assert(unhandled == 0);

    /* 2. Active promise_hook must observe INIT/RESOLVE cleanly. */
    int hook_hits = 0;
    JS_SetPromiseHook(rt, f4_promise_hook, &hook_hits);
    const char *hook_src = "globalThis.__f4Hook = 0;\n"
                           "(async () => {\n"
                           "  let r; const p = new Promise(res => { r = res; });\n"
                           "  Promise.resolve().then(() => r(55));\n"
                           "  globalThis.__f4Hook = await p;\n"
                           "})();\n";
    rv = JS_Eval(ctx, hook_src, strlen(hook_src), "f4_hook.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(rv));
    JS_FreeValue(ctx, rv);
    drain_jobs(rt);
    assert(eval_int32(ctx, "globalThis.__f4Hook", "f4_hook_check.js") == 55);
    assert(hook_hits > 0);
    JS_SetPromiseHook(rt, NULL, NULL);

    /* 3. Post-attach 2nd-realm creation & cross-realm settlement + multi-realm fallback. */
    const char *xrealm_setup =
        "globalThis.__xrVal = 0;\n"
        "globalThis.__xrRes = null;\n"
        "globalThis.__xrP = new Promise(r => { globalThis.__xrRes = r; });\n"
        "(async () => { globalThis.__xrVal = await globalThis.__xrP; })();\n";
    rv = JS_Eval(ctx, xrealm_setup, strlen(xrealm_setup), "f4_xr1.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(rv));
    JS_FreeValue(ctx, rv);
    /* Create 2nd realm AFTER direct reaction attached; settle from ctx2 to test ac != ctx path. */
    JSContext *ctx2 = JS_NewContext(rt);
    assert(ctx2 != NULL);
    JSValue g1 = JS_GetGlobalObject(ctx);
    JSValue res_fn = JS_GetPropertyStr(ctx, g1, "__xrRes");
    JSValue arg42 = JS_NewInt32(ctx2, 4242);
    JSValue call_r = JS_Call(ctx2, res_fn, JS_UNDEFINED, 1, &arg42);
    assert(!JS_IsException(call_r));
    JS_FreeValue(ctx2, call_r);
    JS_FreeValue(ctx, res_fn);
    JS_FreeValue(ctx, g1);
    drain_jobs(rt);
    assert(eval_int32(ctx, "globalThis.__xrVal", "f4_xr_check.js") == 4242);
    /* Also run a pending await while 2 realms exist (multi-realm fallback path). */
    const char *xrealm2 =
        "globalThis.__xr2 = 0;\n"
        "(async () => { let r; const p = new Promise(f => { r = f; }); Promise.resolve().then(() => r(77)); globalThis.__xr2 = await p; })();\n";
    rv = JS_Eval(ctx, xrealm2, strlen(xrealm2), "f4_xr2.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(rv));
    JS_FreeValue(ctx, rv);
    drain_jobs(rt);
    assert(eval_int32(ctx, "globalThis.__xr2", "f4_xr2_check.js") == 77);
    JS_FreeContext(ctx2);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);

    /* 4. P2-03a: Fresh single-context runtime proving direct pending-await fast path runs
     * (fewer allocations than promise_hook-forced generic path) + deterministic OOM sweep across
     * rd0 alloc fail, rd1 alloc fail, and settle job alloc fail with 0 live bytes after teardown. */
    {
        F4TrackAlloc st;
        memset(&st, 0, sizeof(st));
        JSRuntime *ort = JS_NewRuntime2(&f4_track_mf, &st);
        assert(ort != NULL);
        JSContext *octx = JS_NewContext(ort);
        assert(octx != NULL);

        JSValue mk_p = eval_val(
            octx, "(function() { let r; const p = new Promise(f => { r = f; }); return [p, r]; })",
            "f4_mkp.js");
        JSValue await_fn =
            eval_val(octx, "(async function(pr) { return (await pr) + 1; })", "f4_awfn.js");
        assert(!JS_IsException(mk_p) && !JS_IsException(await_fn));

        /* Warm up both functions. */
        for (int i = 0; i < 8; i++) {
            JSValue pair = JS_Call(octx, mk_p, JS_UNDEFINED, 0, NULL);
            JSValue p = JS_GetPropertyUint32(octx, pair, 0);
            JSValue r = JS_GetPropertyUint32(octx, pair, 1);
            JSValue ap = JS_Call(octx, await_fn, JS_UNDEFINED, 1, &p);
            JSValue v1 = JS_NewInt32(octx, i);
            JSValue sr = JS_Call(octx, r, JS_UNDEFINED, 1, &v1);
            assert(!JS_IsException(ap) && !JS_IsException(sr));
            JS_FreeValue(octx, sr);
            JS_FreeValue(octx, ap);
            JS_FreeValue(octx, r);
            JS_FreeValue(octx, p);
            JS_FreeValue(octx, pair);
            drain_jobs(ort);
        }

        /* Measure live malloc_count delta while pending (before settle) on direct single-context
         * fast path vs promise_hook generic path. Direct path avoids the 2 resolver JSObjects. */
        int64_t fast_pending_allocs = 0, slow_pending_allocs = 0;
        for (int mode = 0; mode < 2; mode++) {
            int hooks = 0;
            if (mode == 1)
                JS_SetPromiseHook(ort, f4_promise_hook, &hooks);
            JSValue pair = JS_Call(octx, mk_p, JS_UNDEFINED, 0, NULL);
            JSValue p = JS_GetPropertyUint32(octx, pair, 0);
            JSValue r = JS_GetPropertyUint32(octx, pair, 1);
            JSMemoryUsage m0, m1;
            JS_ComputeMemoryUsage(ort, &m0);
            JSValue ap = JS_Call(octx, await_fn, JS_UNDEFINED, 1, &p);
            JS_ComputeMemoryUsage(ort, &m1);
            assert(!JS_IsException(ap));
            if (mode == 0)
                fast_pending_allocs = m1.malloc_count - m0.malloc_count;
            else
                slow_pending_allocs = m1.malloc_count - m0.malloc_count;
            JSValue v7 = JS_NewInt32(octx, 7);
            JSValue sr = JS_Call(octx, r, JS_UNDEFINED, 1, &v7);
            assert(!JS_IsException(sr));
            JS_FreeValue(octx, sr);
            JS_FreeValue(octx, ap);
            JS_FreeValue(octx, r);
            JS_FreeValue(octx, p);
            JS_FreeValue(octx, pair);
            drain_jobs(ort);
            if (mode == 1)
                JS_SetPromiseHook(ort, NULL, NULL);
        }
        /* Direct pending-await skips at least the 2 JS_CLASS_ASYNC_FUNCTION_RESOLVE/REJECT objs. */
        assert(fast_pending_allocs > 0 && fast_pending_allocs + 2 <= slow_pending_allocs);

        /* Deterministic JS_SetMemoryLimit OOM sweep across attach (hits JSAsyncFunctionData,
         * Promise, rd0, and rd1 failure branches on a guaranteed single-context runtime). */
        int attach_ooms = 0, attach_oks = 0;
        for (size_t budget = 0; budget <= 640; budget += 16) {
            JSValue pair = JS_Call(octx, mk_p, JS_UNDEFINED, 0, NULL);
            JSValue p = JS_GetPropertyUint32(octx, pair, 0);
            JSValue r = JS_GetPropertyUint32(octx, pair, 1);
            JSMemoryUsage cur;
            JS_ComputeMemoryUsage(ort, &cur);
            JS_SetMemoryLimit(ort, (size_t)cur.malloc_size + budget);
            JSValue ap = JS_Call(octx, await_fn, JS_UNDEFINED, 1, &p);
            JS_SetMemoryLimit(ort, (size_t)-1);
            if (JS_IsException(ap)) {
                attach_ooms++;
                JS_FreeValue(octx, JS_GetException(octx));
            } else {
                /* When rd0/rd1 OOM happens inside js_async_function_resume, await_fn returns a
                 * rejected promise (OutOfMemory) rather than a pending promise. */
                if (JS_PromiseState(octx, ap) == JS_PROMISE_REJECTED)
                    attach_ooms++;
                else
                    attach_oks++;
                JS_FreeValue(octx, ap);
            }
            JSValue v1 = JS_NewInt32(octx, 1);
            JSValue sr = JS_Call(octx, r, JS_UNDEFINED, 1, &v1);
            assert(!JS_IsException(sr));
            JS_FreeValue(octx, sr);
            JS_FreeValue(octx, r);
            JS_FreeValue(octx, p);
            JS_FreeValue(octx, pair);
            drain_jobs(ort);
        }
        assert(attach_ooms >= 4 && attach_oks >= 1);

        /* Deterministic JS_SetMemoryLimit OOM on settle (hits qjs_async_direct_reaction_fire job
         * alloc failure: with 0 headroom, settle drops the job cleanly with 0 leaks). */
        int settle_job_dropped = 0, settle_job_queued = 0;
        for (int tight = 1; tight >= 0; tight--) {
            JSValue pair = JS_Call(octx, mk_p, JS_UNDEFINED, 0, NULL);
            JSValue p = JS_GetPropertyUint32(octx, pair, 0);
            JSValue r = JS_GetPropertyUint32(octx, pair, 1);
            JSValue ap = JS_Call(octx, await_fn, JS_UNDEFINED, 1, &p);
            assert(!JS_IsException(ap) && JS_PromiseState(octx, ap) == JS_PROMISE_PENDING);
            JSMemoryUsage cur;
            JS_ComputeMemoryUsage(ort, &cur);
            if (tight)
                JS_SetMemoryLimit(ort, (size_t)cur.malloc_size);
            JSValue v9 = JS_NewInt32(octx, 9);
            JSValue sr = JS_Call(octx, r, JS_UNDEFINED, 1, &v9);
            JS_SetMemoryLimit(ort, (size_t)-1);
            if (JS_IsException(sr))
                JS_FreeValue(octx, JS_GetException(octx));
            else
                JS_FreeValue(octx, sr);
            if (tight) {
                assert(JS_IsJobPending(ort) == 0);
                settle_job_dropped++;
            } else {
                assert(JS_IsJobPending(ort) == 1);
                settle_job_queued++;
            }
            drain_jobs(ort);
            JS_FreeValue(octx, ap);
            JS_FreeValue(octx, r);
            JS_FreeValue(octx, p);
            JS_FreeValue(octx, pair);
        }
        assert(settle_job_dropped == 1 && settle_job_queued == 1);

        JS_FreeValue(octx, await_fn);
        JS_FreeValue(octx, mk_p);
        JS_FreeContext(octx);
        JS_FreeRuntime(ort);
        assert(st.live_allocs == 0 && st.live_bytes == 0);
    }

    /* 5. P2-03b: Fresh single-context teardown with live unsettled direct reaction AND queued
     * fulfill + reject fast-resume jobs (both tracked JS_NewRuntime2 -> 0 bytes, and pooled
     * default JS_NewRuntime with active reaction_pool/job2_pool). */
    const char *teardown_src = "(() => {\n"
                               "  let r1, j2;\n"
                               "  const pUnsettled = new Promise(() => {});\n"
                               "  const pFul = new Promise(r => { r1 = r; });\n"
                               "  const pRej = new Promise((_, j) => { j2 = j; });\n"
                               "  (async () => await pUnsettled)();\n"
                               "  (async () => await pFul)();\n"
                               "  (async () => { try { await pRej; } catch (_) {} })();\n"
                               "  r1(1); j2(2);\n"
                               "})();\n";
    for (int pooled = 0; pooled < 2; pooled++) {
        F4TrackAlloc st;
        memset(&st, 0, sizeof(st));
        JSRuntime *trt = pooled ? JS_NewRuntime() : JS_NewRuntime2(&f4_track_mf, &st);
        assert(trt != NULL);
        JSContext *tctx = JS_NewContext(trt);
        assert(tctx != NULL);
        if (pooled) {
            /* Warm pools so reaction_pool & job2_pool are populated before teardown. */
            const char *warm_src = "for (let i = 0; i < 16; i++) {\n"
                                   "  let rs; const p = new Promise(r => { rs = r; });\n"
                                   "  (async () => await p)(); rs(i);\n"
                                   "}\n";
            JSValue wv =
                JS_Eval(tctx, warm_src, strlen(warm_src), "f4_td_warm.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(wv));
            JS_FreeValue(tctx, wv);
            drain_jobs(trt);
        }
        JSValue trv = JS_Eval(tctx, teardown_src, strlen(teardown_src), "f4_teardown.js",
                              JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(trv));
        JS_FreeValue(tctx, trv);
        /* Verify queued fulfill & reject fast-resume jobs exist prior to teardown! */
        assert(JS_IsJobPending(trt) == 1);
        /* Intentionally do NOT drain jobs before tearing down context & runtime. */
        JS_FreeContext(tctx);
        JS_FreeRuntime(trt);
        if (!pooled)
            assert(st.live_allocs == 0 && st.live_bytes == 0);
    }
}

static void test_wave_f5_uri_parseint_string_fastpaths(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    const char *f5_src =
        "(function() {\n"
        "  'use strict';\n"
        "  /* F5.1: decodeURI / decodeURIComponent / encodeURI / encodeURIComponent */\n"
        "  const clean8 = ['region', 'eu-west', 'sort', 'desc', 'currency', 'EUR', 'limit', '8', ''];\n"
        "  for (let r = 0; r < 32; r++) {\n"
        "    for (const s of clean8) {\n"
        "      if (decodeURIComponent(s) !== s || decodeURI(s) !== s) return -1;\n"
        "      if (encodeURIComponent(s) !== s || encodeURI(s) !== s) return -2;\n"
        "    }\n"
        "  }\n"
        "  /* Wide string without '%' (including lone surrogate) MUST pass decode unchanged. */\n"
        "  const wideClean = '\\u03b1\\uD800\\u03b2';\n"
        "  if (decodeURIComponent(wideClean) !== wideClean || decodeURI(wideClean) !== wideClean) return -3;\n"
        "  /* Reserved chars: preserved in encodeURI, escaped in encodeURIComponent. */\n"
        "  const uriAll = 'http://example.com:8080/a/b?x=1&y=2+3,4$5;6@7#frag';\n"
        "  if (encodeURI(uriAll) !== uriAll) return -4;\n"
        "  if (encodeURIComponent(uriAll) === uriAll) return -5;\n"
        "  if (decodeURIComponent('a%20b%2Fc') !== 'a b/c') return -6;\n"
        "  if (decodeURI('a%20b%2Fc') !== 'a b%2Fc') return -7;\n"
        "  if (decodeURIComponent() !== 'undefined' || encodeURIComponent(123) !== '123') return -8;\n"
        "  let uriErrs = 0;\n"
        "  try { decodeURIComponent('%ZZ'); } catch (e) { if (e instanceof URIError) uriErrs++; }\n"
        "  try { decodeURIComponent('%E0%A4%A'); } catch (e) { if (e instanceof URIError) uriErrs++; }\n"
        "  try { encodeURIComponent('\\uD800'); } catch (e) { if (e instanceof URIError) uriErrs++; }\n"
        "  if (uriErrs !== 3) return -9;\n"
        "  /* Verify every ASCII byte 0..127 matches ECMA-262 encodeURI/encodeURIComponent. */\n"
        "  const compOk = \"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.!~*'()\";\n"
        "  const resOk = ';/?:@&=+$,#';\n"
        "  for (let c = 0; c < 128; c++) {\n"
        "    const ch = String.fromCharCode(c);\n"
        "    const ec = encodeURIComponent(ch), eu = encodeURI(ch);\n"
        "    const inC = compOk.indexOf(ch) !== -1, inR = resOk.indexOf(ch) !== -1;\n"
        "    if ((ec === ch) !== inC) return -10;\n"
        "    if ((eu === ch) !== (inC || inR)) return -11;\n"
        "  }\n"
        "  /* F5.2: parseInt decimal fast path & spec edges */\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    if (parseInt('16', 10) !== 16 || parseInt('8', 10) !== 8) return -12;\n"
        "    if (parseInt('  \\t\\n\\v\\f\\r+42px', 10) !== 42) return -13;\n"
        "    if (parseInt('-999999999', 10) !== -999999999) return -14;\n"
        "    if (parseInt('000000000000123', 10) !== 123 || parseInt('0000', 10) !== 0) return -15;\n"
        "    if (parseInt('08') !== 8 || parseInt(42, 10) !== 42 || parseInt(-2147483648) !== -2147483648) return -16;\n"
        "  }\n"
        "  if (parseInt('0x10') !== 16 || parseInt('0X1a', 0) !== 26 || parseInt('0x10', 10) !== 0) return -17;\n"
        "  if (!Object.is(parseInt('-0', 10), -0) || !Object.is(parseInt('-0x10', 10), -0)) return -18;\n"
        "  if (parseInt('\\u00a0 42', 10) !== 42 || parseInt('2147483647', 10) !== 2147483647) return -19;\n"
        "  if (parseInt('9007199254740991', 10) !== 9007199254740991) return -20;\n"
        "  if (!Number.isNaN(parseInt('', 10)) || !Number.isNaN(parseInt('abc', 10)) || !Number.isNaN(parseInt('+', 10))) return -21;\n"
        "  if (parseInt('ff', 16) !== 255 || !Number.isNaN(parseInt('10', 1)) || !Number.isNaN(parseInt('10', 37))) return -22;\n"
        "  let radSide = 0;\n"
        "  if (parseInt('10', { valueOf() { radSide++; return 16; } }) !== 16 || radSide !== 1) return -23;\n"
        "  /* F5.3: indexOf / lastIndexOf / includes / startsWith / endsWith */\n"
        "  const u = 'http://localhost:3000/bench/api/tenants/acme/orders/16?region=eu-west&limit=8';\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    if (u.indexOf('?') !== 54 || u.indexOf('/', 8) !== 21 || u.indexOf('missing') !== -1) return -24;\n"
        "    if (u.indexOf('', -5) !== 0 || u.indexOf('', 999) !== u.length) return -25;\n"
        "    if (u.lastIndexOf('/') !== 51 || u.lastIndexOf('/', 20) !== 6 || u.lastIndexOf('orders') !== 45) return -26;\n"
        "    if (u.lastIndexOf('z') !== -1 || 'ab'.lastIndexOf('abcd') !== -1 || 'ab'.lastIndexOf('', 99) !== 2) return -27;\n"
        "    if (!u.startsWith('http://') || u.startsWith('https://') || !u.startsWith('bench', 22)) return -28;\n"
        "    if (!u.endsWith('limit=8') || u.endsWith('limit=9') || !u.endsWith('acme', 44)) return -29;\n"
        "    if (!u.includes('tenants') || u.includes('tenants', 40) || !u.includes('', 999)) return -30;\n"
        "  }\n"
        "  if ('\\u03b1\\u03b2\\u03b3'.indexOf('\\u03b2') !== 1 || !'\\u03b1\\u03b2'.endsWith('\\u03b2')) return -31;\n"
        "  let reThrew = 0;\n"
        "  for (const m of ['includes', 'startsWith', 'endsWith']) {\n"
        "    try { 'abc'[m](/a/); } catch (e) { if (e instanceof TypeError) reThrew++; }\n"
        "  }\n"
        "  if (reThrew !== 3) return -32;\n"
        "  /* F5.4: padStart / padEnd + ASCII toLowerCase/toUpperCase */\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    if ('7c9c2924'.padStart(8, '0') !== '7c9c2924') return -33;\n"
        "    if ('c9c2924'.padStart(8, '0') !== '0c9c2924' || 'ab'.padStart(5) !== '   ab') return -34;\n"
        "    if ('ab'.padEnd(5, '0') !== 'ab000' || ''.padStart(4, 'x') !== 'xxxx') return -35;\n"
        "    if ('ab'.padStart(10, '') !== 'ab' || 'ab'.padStart(-3, '0') !== 'ab') return -36;\n"
        "    if ('ab'.padStart(6, 'xy') !== 'xyxyab' || 'X-Trace'.toLowerCase() !== 'x-trace') return -37;\n"
        "    if ('x-trace'.toLowerCase() !== 'x-trace' || 'x-trace'.toUpperCase() !== 'X-TRACE') return -38;\n"
        "  }\n"
        "  /* len >= n MUST NOT coerce fillString (ECMA-262 StringPad step 4). */\n"
        "  if ('abcd'.padStart(2, { toString() { throw new Error('boom'); } }) !== 'abcd') return -39;\n"
        "  if ('\\u00c9'.toLowerCase() !== '\\u00e9') return -40;\n"
        "  return 1;\n"
        "})()";
    assert(eval_int32(ctx, f5_src, "f5_fastpaths.js") == 1);

    /* Non-bypassable 0-byte-headroom proof: clean decodeURI/encodeURI, decimal parseInt,
     * already-long-enough padStart, and already-lowercase toLowerCase allocate 0 bytes! */
    JSValue fn_dec = eval_val(ctx, "(function(s) { return decodeURIComponent(s); })", "f5_zdec.js");
    JSValue fn_enc = eval_val(ctx, "(function(s) { return encodeURIComponent(s); })", "f5_zenc.js");
    JSValue fn_pi = eval_val(ctx, "(function(s) { return parseInt(s, 10); })", "f5_zpi.js");
    JSValue fn_pad0 = eval_val(ctx, "(function(s) { return s.padStart(8, '0'); })", "f5_zpad0.js");
    JSValue fn_pad1 = eval_val(ctx, "(function(s) { return s.padStart(64, '0'); })", "f5_zpad1.js");
    JSValue fn_low = eval_val(ctx, "(function(s) { return s.toLowerCase(); })", "f5_zlow.js");
    JSValue s_clean = eval_val(ctx, "'eu-west-region-long-0123456789'", "f5_sc.js");
    JSValue s_num = eval_val(ctx, "'123456789'", "f5_sn.js");
    JSValue s_short = eval_val(ctx, "'abc'", "f5_ss.js");
    assert(!JS_IsException(fn_dec) && !JS_IsException(fn_enc) && !JS_IsException(fn_pi) &&
           !JS_IsException(fn_pad0) && !JS_IsException(fn_pad1) && !JS_IsException(fn_low) &&
           !JS_IsException(s_clean) && !JS_IsException(s_num) && !JS_IsException(s_short));
    /* Warm all 6 functions so no one-time IC/frame allocations happen under 0 headroom. */
    JSValue w;
    w = JS_Call(ctx, fn_dec, JS_UNDEFINED, 1, &s_clean);
    assert(!JS_IsException(w));
    JS_FreeValue(ctx, w);
    w = JS_Call(ctx, fn_enc, JS_UNDEFINED, 1, &s_clean);
    assert(!JS_IsException(w));
    JS_FreeValue(ctx, w);
    w = JS_Call(ctx, fn_pi, JS_UNDEFINED, 1, &s_num);
    assert(!JS_IsException(w));
    JS_FreeValue(ctx, w);
    w = JS_Call(ctx, fn_pad0, JS_UNDEFINED, 1, &s_num);
    assert(!JS_IsException(w));
    JS_FreeValue(ctx, w);
    w = JS_Call(ctx, fn_pad1, JS_UNDEFINED, 1, &s_short);
    assert(!JS_IsException(w));
    JS_FreeValue(ctx, w);
    w = JS_Call(ctx, fn_low, JS_UNDEFINED, 1, &s_clean);
    assert(!JS_IsException(w));
    JS_FreeValue(ctx, w);

    JS_RunGC(rt);
    JSMemoryUsage cur;
    JS_ComputeMemoryUsage(rt, &cur);
    JS_SetMemoryLimit(rt, (size_t)cur.malloc_size);
    /* All 5 zero-alloc fast paths MUST succeed with 0 bytes headroom! */
    JSValue r1 = JS_Call(ctx, fn_dec, JS_UNDEFINED, 1, &s_clean);
    JSValue r2 = JS_Call(ctx, fn_enc, JS_UNDEFINED, 1, &s_clean);
    JSValue r3 = JS_Call(ctx, fn_pi, JS_UNDEFINED, 1, &s_num);
    JSValue r4 = JS_Call(ctx, fn_pad0, JS_UNDEFINED, 1, &s_num);
    JSValue r5 = JS_Call(ctx, fn_low, JS_UNDEFINED, 1, &s_clean);
    /* Allocating padStart(64, '0') under 0 headroom MUST throw OOM cleanly. */
    JSValue r_oom = JS_Call(ctx, fn_pad1, JS_UNDEFINED, 1, &s_short);
    JS_SetMemoryLimit(rt, (size_t)-1);
    assert(!JS_IsException(r1) && !JS_IsException(r2) && !JS_IsException(r3) &&
           !JS_IsException(r4) && !JS_IsException(r5));
    int32_t pi_v = 0;
    assert(JS_ToInt32(ctx, &pi_v, r3) == 0 && pi_v == 123456789);
    assert(JS_IsException(r_oom));
    JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, r1);
    JS_FreeValue(ctx, r2);
    JS_FreeValue(ctx, r3);
    JS_FreeValue(ctx, r4);
    JS_FreeValue(ctx, r5);

    /* P2-01: Long 8-bit escaped URI inputs (start/middle/end '%2F', wrapped String, UTF-8
     * multi-byte mid-stream promotion, Latin-1 encode, and decodeURI vs decodeURIComponent). */
    const char *f5_long_uri_src =
        "(function() {\n"
        "  'use strict';\n"
        "  const body = 'a'.repeat(4097);\n"
        "  const endEsc = body + '%2F';\n"
        "  const startEsc = '%2F' + body;\n"
        "  const midUtf8 = body + '%E4%B8%AD' + body + '%20tail';\n"
        "  if (decodeURIComponent(endEsc) !== body + '/') return -1;\n"
        "  if (decodeURI(endEsc) !== endEsc) return -2;\n"
        "  if (decodeURIComponent(startEsc) !== '/' + body) return -3;\n"
        "  if (decodeURI(startEsc) !== startEsc) return -4;\n"
        "  if (decodeURIComponent(new String(endEsc)) !== body + '/') return -5;\n"
        "  if (decodeURIComponent(midUtf8) !== body + '\\u4e2d' + body + ' tail') return -6;\n"
        "  const encIn = body + ' /\\u00e9' + body;\n"
        "  if (encodeURIComponent(encIn) !== body + '%20%2F%C3%A9' + body) return -7;\n"
        "  if (encodeURI(encIn) !== body + '%20/%C3%A9' + body) return -8;\n"
        "  if (encodeURIComponent(new String(encIn)) !== body + '%20%2F%C3%A9' + body) return -9;\n"
        "  return 1;\n"
        "})()";
    assert(eval_int32(ctx, f5_long_uri_src, "f5_long_uri.js") == 1);

    /* P1-01: URI functions on a 2,048-char slice of a 1 MiB / 4 MiB parent MUST NOT retain
     * the parent string once parent and input slice are released (all 4 URI functions, 8-bit
     * and 16-bit slices, returning to baseline after releasing the returned string). */
    {
        const char *uri_fns[4] = {"encodeURI", "encodeURIComponent", "decodeURI",
                                  "decodeURIComponent"};
        const size_t parent_lens[2] = {1024u * 1024u, 4u * 1024u * 1024u};
        JSValue g = JS_GetGlobalObject(ctx);
        for (int p_idx = 0; p_idx < 2; p_idx++) {
            for (int fn_idx = 0; fn_idx < 4; fn_idx++) {
                JSValue uri_fn = JS_GetPropertyStr(ctx, g, uri_fns[fn_idx]);
                assert(JS_IsFunction(ctx, uri_fn));
                JS_RunGC(rt);
                JSMemoryUsage m_base;
                JS_ComputeMemoryUsage(rt, &m_base);

                /* Build huge parent, slice 2,048 ASCII chars, call URI fn, drop parent & slice. */
                char script[256];
                snprintf(
                    script, sizeof(script),
                    "(function(fn) { const p = 'a'.repeat(%zu); const sl = p.slice(100, 2148); return fn(sl); })",
                    parent_lens[p_idx]);
                JSValue runner = eval_val(ctx, script, "f5_p1_retain.js");
                assert(!JS_IsException(runner));
                JSValue res = JS_Call(ctx, runner, JS_UNDEFINED, 1, &uri_fn);
                JS_FreeValue(ctx, runner);
                assert(!JS_IsException(res));
                JS_RunGC(rt);

                JSMemoryUsage m_held;
                JS_ComputeMemoryUsage(rt, &m_held);
                int64_t retained = m_held.malloc_size - m_base.malloc_size;
                /* Result is 2,048 B (+ header); MUST be bounded (<= 16 KiB), NEVER 1 MiB / 4 MiB! */
                assert(retained >= 2000 && retained <= 16384);

                size_t rlen = 0;
                const char *rptr = JS_ToCStringLen(ctx, &rlen, res);
                assert(rptr && rlen == 2048 && rptr[0] == 'a' && rptr[2047] == 'a');
                JS_FreeCString(ctx, rptr);
                JS_FreeValue(ctx, res);
                JS_FreeValue(ctx, uri_fn);
                JS_RunGC(rt);
                JSMemoryUsage m_after;
                JS_ComputeMemoryUsage(rt, &m_after);
                assert(m_after.malloc_size <= m_base.malloc_size + 512);
            }
        }
        /* Wide 16-bit slice retention check on decodeURI / decodeURIComponent. */
        for (int fn_idx = 2; fn_idx < 4; fn_idx++) {
            JSValue uri_fn = JS_GetPropertyStr(ctx, g, uri_fns[fn_idx]);
            JS_RunGC(rt);
            JSMemoryUsage m_base;
            JS_ComputeMemoryUsage(rt, &m_base);
            JSValue runner = eval_val(
                ctx,
                "(function(fn) { const p = '\\u03b1'.repeat(524288); const sl = p.slice(100, 2148); return fn(sl); })",
                "f5_p1_wide.js");
            assert(!JS_IsException(runner));
            JSValue res = JS_Call(ctx, runner, JS_UNDEFINED, 1, &uri_fn);
            JS_FreeValue(ctx, runner);
            assert(!JS_IsException(res));
            JS_RunGC(rt);
            JSMemoryUsage m_held;
            JS_ComputeMemoryUsage(rt, &m_held);
            int64_t retained = m_held.malloc_size - m_base.malloc_size;
            assert(retained >= 4000 && retained <= 16384);
            JS_FreeValue(ctx, res);
            JS_FreeValue(ctx, uri_fn);
        }
        JS_FreeValue(ctx, g);
    }

    /* P2-02: Dense percent-encoded inputs MUST succeed under progressive-growth memory quotas
     * matching F4 (64 KiB for 96 KiB->32 KiB ASCII; 192 KiB for 144 KiB->32 KiB UTF-16) and
     * throw OOM cleanly when budget is genuinely insufficient (< 32 KiB output size). */
    {
        const char *dec_names[2] = {"decodeURI", "decodeURIComponent"};
        for (int fi = 0; fi < 2; fi++) {
            /* Case 1: '%41'.repeat(32768) (96 KiB -> 32 KiB ASCII) under 64 KiB quota -> PASS,
             * and under 16 KiB quota -> real OOM. */
            F4TrackAlloc qst;
            memset(&qst, 0, sizeof(qst));
            JSRuntime *qrt = JS_NewRuntime2(&f4_track_mf, &qst);
            assert(qrt != NULL);
            JSContext *qctx = JS_NewContext(qrt);
            assert(qctx != NULL);
            JSValue qg = JS_GetGlobalObject(qctx);
            JSValue dfn = JS_GetPropertyStr(qctx, qg, dec_names[fi]);
            JSValue in_ascii = eval_val(qctx, "'%41'.repeat(32768)", "f5_q_ascii.js");
            JSValue in_utf16 = eval_val(qctx, "'%E6%9D%B1%E4%BA%AC'.repeat(8192)", "f5_q_utf16.js");
            assert(JS_IsFunction(qctx, dfn) && !JS_IsException(in_ascii) &&
                   !JS_IsException(in_utf16));

            /* Warm once to avoid one-time setup, then GC and test exact 64 KiB quota. */
            JS_RunGC(qrt);
            JSMemoryUsage qb;
            JS_ComputeMemoryUsage(qrt, &qb);
            JS_SetMemoryLimit(qrt, (size_t)qb.malloc_size + 65536u);
            JSValue r_asc = JS_Call(qctx, dfn, JS_UNDEFINED, 1, &in_ascii);
            JS_SetMemoryLimit(qrt, (size_t)-1);
            assert(!JS_IsException(r_asc));
            size_t alen = 0;
            const char *aptr = JS_ToCStringLen(qctx, &alen, r_asc);
            assert(aptr && alen == 32768u && aptr[0] == 'A' && aptr[32767] == 'A');
            JS_FreeCString(qctx, aptr);
            JS_FreeValue(qctx, r_asc);

            /* Case 2: UTF-8 '東京' x 8192 (144 KiB -> 16384 UTF-16 code units = 32 KiB) under 192 KiB. */
            JS_RunGC(qrt);
            JS_ComputeMemoryUsage(qrt, &qb);
            JS_SetMemoryLimit(qrt, (size_t)qb.malloc_size + 196608u);
            JSValue r_u16 = JS_Call(qctx, dfn, JS_UNDEFINED, 1, &in_utf16);
            JS_SetMemoryLimit(qrt, (size_t)-1);
            assert(!JS_IsException(r_u16));
            size_t ulen = 0;
            const char *uptr = JS_ToCStringLen(qctx, &ulen, r_u16);
            /* 8192 * 6 UTF-8 bytes ('東京') = 49152 bytes. */
            assert(uptr && ulen == 49152u && (uint8_t)uptr[0] == 0xE6 && (uint8_t)uptr[1] == 0x9D);
            JS_FreeCString(qctx, uptr);
            JS_FreeValue(qctx, r_u16);

            /* Case 3: Genuinely insufficient 16 KiB quota for 32 KiB output MUST fail with OOM. */
            JS_RunGC(qrt);
            JS_ComputeMemoryUsage(qrt, &qb);
            JS_SetMemoryLimit(qrt, (size_t)qb.malloc_size + 16384u);
            JSValue r_oom2 = JS_Call(qctx, dfn, JS_UNDEFINED, 1, &in_ascii);
            JS_SetMemoryLimit(qrt, (size_t)-1);
            assert(JS_IsException(r_oom2));
            JS_FreeValue(qctx, JS_GetException(qctx));

            JS_FreeValue(qctx, in_utf16);
            JS_FreeValue(qctx, in_ascii);
            JS_FreeValue(qctx, dfn);
            JS_FreeValue(qctx, qg);
            JS_FreeContext(qctx);
            JS_FreeRuntime(qrt);
            assert(qst.live_allocs == 0 && qst.live_bytes == 0);
        }
    }

    JS_FreeValue(ctx, s_short);
    JS_FreeValue(ctx, s_num);
    JS_FreeValue(ctx, s_clean);
    JS_FreeValue(ctx, fn_low);
    JS_FreeValue(ctx, fn_pad1);
    JS_FreeValue(ctx, fn_pad0);
    JS_FreeValue(ctx, fn_pi);
    JS_FreeValue(ctx, fn_enc);
    JS_FreeValue(ctx, fn_dec);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_wave_f6_keys_iter_ctor_tostring(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* F6.1-F6.5: Comprehensive semantics parity across Object.keys/values/entries,
     * standard-array for..of start + IteratorClose, builtin constructors,
     * String(s), Number.prototype.toString(radix), Number.isFinite, Array.isArray,
     * Object.getPrototypeOf, String.prototype.split, and Object.assign. */
    const char *f6_src =
        "(function() {"
        "  'use strict';"
        "  /* 1. Object.keys / values / entries on ordinary, null-proto, deleted, non-enum, symbols. */"
        "  const o = { a: 1, b: 'two', c: true, d: null };"
        "  delete o.b;"
        "  o.e = 5;"
        "  const sym = Symbol('s');"
        "  o[sym] = 99;"
        "  Object.defineProperty(o, 'hidden', { value: 7, enumerable: false });"
        "  if (Object.keys(o).join(',') !== 'a,c,d,e') return -1;"
        "  if (Object.values(o).map(String).join(',') !== '1,true,null,5') return -2;"
        "  if (Object.entries(o).map(([k, v]) => k + ':' + v).join('|') !== 'a:1|c:true|d:null|e:5') return -3;"
        "  const np = Object.create(null); np.x = 'foo'; np.y = 'bar';"
        "  if (Object.keys(np).join(',') !== 'x,y') return -4;"
        "  if (Object.entries(np).map(([k, v]) => k + '=' + v).join('&') !== 'x=foo&y=bar') return -5;"
        "  if (Object.keys({}).length !== 0 || Object.values({}).length !== 0 || Object.entries({}).length !== 0) return -6;"
        "  /* Numeric index ordering MUST match ES OrdinaryOwnPropertyKeys. */"
        "  const numObj = { b: 1, '10': 10, '2': 2, '0': 0, a: 3 };"
        "  if (Object.keys(numObj).join(',') !== '0,2,10,b,a') return -7;"
        "  if (Object.values(numObj).join(',') !== '0,2,10,1,3') return -8;"
        "  if (Object.entries(numObj).map(([k, v]) => k + ':' + v).join(',') !== '0:0,2:2,10:10,b:1,a:3') return -9;"
        "  /* Getter behavior: keys does NOT invoke getters; values/entries DO invoke and observe mutation. */"
        "  let gCalls = 0;"
        "  const gObj = { a: 1, b: 2 };"
        "  Object.defineProperty(gObj, 'a', { enumerable: true, configurable: true, get() { gCalls++; delete this.b; return 42; } });"
        "  if (Object.keys(gObj).join(',') !== 'a,b' || gCalls !== 0) return -10;"
        "  if (Object.values(gObj).join(',') !== '42' || gCalls !== 1) return -11;"
        "  const gObj2 = { a: 1, b: 2 };"
        "  Object.defineProperty(gObj2, 'a', { enumerable: true, configurable: true, get() { Object.defineProperty(this, 'b', { enumerable: false }); return 7; } });"
        "  if (Object.entries(gObj2).map(([k, v]) => k + ':' + v).join(',') !== 'a:7') return -12;"
        "  /* Exotic & primitive targets. */"
        "  if (Object.keys('ab').join(',') !== '0,1') return -13;"
        "  if (Object.keys([10, 20]).join(',') !== '0,1') return -14;"
        "  const pObj = new Proxy({ k: 1 }, { ownKeys() { return ['z']; }, getOwnPropertyDescriptor() { return { enumerable: true, configurable: true, value: 9 }; } });"
        "  if (Object.keys(pObj).join(',') !== 'z') return -15;"
        "  for (const bad of [null, undefined]) {"
        "    let threw = false; try { Object.keys(bad); } catch (e) { threw = e instanceof TypeError; }"
        "    if (!threw) return -16;"
        "  }"
        ""
        "  /* 2. for..of array destructuring, IteratorClose, monkey-patching & exception preservation. */"
        "  const pairs = [['region', 'eu-west'], ['sort', 'desc'], ['limit', '8']];"
        "  const out = Object.create(null);"
        "  for (const [k, v] of pairs) out[k] = v;"
        "  if (out.region !== 'eu-west' || out.sort !== 'desc' || out.limit !== '8') return -20;"
        "  /* Own [Symbol.iterator] on array MUST override fast path. */"
        "  const customArr = [1, 2];"
        "  customArr[Symbol.iterator] = function() { let i = 0; return { next() { return i++ < 2 ? { value: i * 10, done: false } : { value: undefined, done: true }; } }; };"
        "  const [c1, c2] = customArr;"
        "  if (c1 !== 10 || c2 !== 20) return -21;"
        "  /* Custom prototype on array MUST override fast path. */"
        "  const protoArr = [1, 2];"
        "  const customProto = Object.create(Array.prototype);"
        "  customProto[Symbol.iterator] = function() { let i = 0; return { next() { return i++ < 2 ? { value: i + 100, done: false } : { value: undefined, done: true }; } }; };"
        "  Object.setPrototypeOf(protoArr, customProto);"
        "  const [p1, p2] = protoArr;"
        "  if (p1 !== 101 || p2 !== 102) return -22;"
        "  /* Exception inside for..of MUST preserve thrown error with and without return(). */"
        "  let caughtMsg = '';"
        "  try { for (const [k, v] of pairs) { void k; void v; throw new Error('boom-noop'); } } catch (e) { caughtMsg = e.message; }"
        "  if (caughtMsg !== 'boom-noop') return -23;"
        "  const arrIterProto = Object.getPrototypeOf([][Symbol.iterator]());"
        "  let closeCount = 0;"
        "  arrIterProto.return = function() { closeCount++; return { value: undefined, done: true }; };"
        "  try {"
        "    const [d0] = [1, 2, 3];"
        "    if (d0 !== 1 || closeCount !== 1) return -24;"
        "    let boom2 = '';"
        "    try { for (const x of [1, 2]) { void x; throw new Error('boom-ret'); } } catch (e) { boom2 = e.message; }"
        "    if (boom2 !== 'boom-ret' || closeCount !== 2) return -25;"
        "  } finally { delete arrIterProto.return; }"
        "  /* Overriding ArrayIterator.prototype.next with a getter MUST be observed. */"
        "  const origNextDesc = Object.getOwnPropertyDescriptor(arrIterProto, 'next');"
        "  let nextGetterCalls = 0;"
        "  Object.defineProperty(arrIterProto, 'next', { configurable: true, get() { nextGetterCalls++; return origNextDesc.value; } });"
        "  try {"
        "    const [g0, g1] = [7, 8];"
        "    if (g0 !== 7 || g1 !== 8 || nextGetterCalls !== 1) return -26;"
        "  } finally { Object.defineProperty(arrIterProto, 'next', origNextDesc); }"
        "  /* Overriding Array.prototype[Symbol.iterator] MUST be observed. */"
        "  const origIterDesc = Object.getOwnPropertyDescriptor(Array.prototype, Symbol.iterator);"
        "  let arrIterCalls = 0;"
        "  Array.prototype[Symbol.iterator] = function() { arrIterCalls++; return origIterDesc.value.call(this); };"
        "  try {"
        "    const [i0, i1] = [3, 4];"
        "    if (i0 !== 3 || i1 !== 4 || arrIterCalls !== 1) return -27;"
        "  } finally { Object.defineProperty(Array.prototype, Symbol.iterator, origIterDesc); }"
        ""
        "  /* 3. Builtin constructors: Array(n), Map/Set/WeakMap/WeakSet, Proxy, js_create_from_ctor. */"
        "  for (const n of [0, 1, 8, 64, 512]) {"
        "    const a = new Array(n);"
        "    if (!Array.isArray(a) || a.length !== n) return -30;"
        "    if (n > 0 && (0 in a || (n - 1) in a)) return -31;"
        "    if (n === 8 && JSON.stringify(a) !== '[null,null,null,null,null,null,null,null]') return -32;"
        "    for (let i = 0; i < n; i++) a[i] = i * 2;"
        "    if (n > 0 && (a[0] !== 0 || a[n - 1] !== (n - 1) * 2)) return -33;"
        "  }"
        "  const aCall = Array(4);"
        "  if (!Array.isArray(aCall) || aCall.length !== 4 || (0 in aCall)) return -34;"
        "  let negThrew = false; try { new Array(-1); } catch (e) { negThrew = e instanceof RangeError; }"
        "  if (!negThrew) return -35;"
        "  class SubArr extends Array { tag() { return 'sub'; } }"
        "  const sa = new SubArr(4);"
        "  if (!(sa instanceof SubArr) || sa.length !== 4 || sa.tag() !== 'sub') return -36;"
        "  const ra = Reflect.construct(Array, [4], SubArr);"
        "  if (!(ra instanceof SubArr) || ra.length !== 4) return -37;"
        "  const m0 = new Map(); m0.set('k', 123);"
        "  if (m0.get('k') !== 123 || m0.size !== 1 || Object.getPrototypeOf(m0) !== Map.prototype) return -38;"
        "  const s0 = new Set(); s0.add('v');"
        "  if (!s0.has('v') || s0.size !== 1 || Object.getPrototypeOf(s0) !== Set.prototype) return -39;"
        "  const wm = new WeakMap(); const wk = {}; wm.set(wk, 5); if (wm.get(wk) !== 5) return -40;"
        "  const ws = new WeakSet(); ws.add(wk); if (!ws.has(wk)) return -41;"
        "  let mapNoNew = false; try { Map(); } catch (e) { mapNoNew = e instanceof TypeError; }"
        "  if (!mapNoNew) return -42;"
        "  class SubMap extends Map { hi() { return 1; } }"
        "  const sm = new SubMap(); if (!(sm instanceof SubMap) || sm.hi() !== 1) return -43;"
        "  const rm = Reflect.construct(Map, [], SubMap); if (!(rm instanceof SubMap)) return -44;"
        "  /* Non-object prototype on newTarget MUST fall back to realm intrinsic proto. */"
        "  function FakeCtor() {} FakeCtor.prototype = 42;"
        "  const fm = Reflect.construct(Map, [], FakeCtor);"
        "  if (Object.getPrototypeOf(fm) !== Map.prototype) return -45;"
        "  /* Proxy constructor + Array.isArray + Object.getPrototypeOf parity. */"
        "  const pt = { a: 10 };"
        "  let protoTrap = 0;"
        "  const px = new Proxy(pt, { get(t, k) { return t[k] + 1; }, getPrototypeOf(t) { protoTrap++; return Object.getPrototypeOf(t); } });"
        "  if (px.a !== 11) return -46;"
        "  if (Object.getPrototypeOf(px) !== Object.prototype || protoTrap !== 1) return -47;"
        "  if (Object.getPrototypeOf(Object.create(null)) !== null) return -48;"
        "  if (Object.getPrototypeOf([1]) !== Array.prototype) return -49;"
        "  if (!Array.isArray(new Proxy([], {})) || Array.isArray(px)) return -50;"
        "  const rev = Proxy.revocable([], {}); rev.revoke();"
        "  let revThrew = false; try { Array.isArray(rev.proxy); } catch (e) { revThrew = e instanceof TypeError; }"
        "  if (!revThrew) return -51;"
        "  let pxBad = false; try { new Proxy(1, {}); } catch (e) { pxBad = e instanceof TypeError; }"
        "  if (!pxBad) return -52;"
        ""
        "  /* 4. Number.prototype.toString(radix), Number.isFinite, String(x), split, Object.assign. */"
        "  if ((0xdf52594f >>> 0).toString(16) !== 'df52594f') return -60;"
        "  if ((-0).toString(16) !== '0' || (-0).toString(2) !== '0' || (-0).toString() !== '0') return -61;"
        "  if ((-42).toString(16) !== '-2a' || (-42).toString(2) !== '-101010' || (-42).toString(36) !== '-16') return -62;"
        "  if (Number.MAX_SAFE_INTEGER.toString(16) !== '1fffffffffffff') return -63;"
        "  if (Number.MIN_SAFE_INTEGER.toString(16) !== '-1fffffffffffff') return -64;"
        "  if (Number.MAX_SAFE_INTEGER.toString(10) !== '9007199254740991') return -65;"
        "  if ((Number.MAX_SAFE_INTEGER + 2).toString(16) !== '20000000000000') return -66;"
        "  if ((1.5).toString(16) !== '1.8' || NaN.toString(16) !== 'NaN' || Infinity.toString(16) !== 'Infinity') return -67;"
        "  if ((new Number(255)).toString(16) !== 'ff') return -68;"
        "  let radSide = 0;"
        "  if ((255).toString({ valueOf() { radSide++; return 16; } }) !== 'ff' || radSide !== 1) return -69;"
        "  for (const badR of [1, 37]) {"
        "    let rt2 = false; try { (42).toString(badR); } catch (e) { rt2 = e instanceof RangeError; }"
        "    if (!rt2) return -70;"
        "  }"
        "  if (!Number.isFinite(0) || !Number.isFinite(-0) || !Number.isFinite(1.5) || !Number.isFinite(1e308)) return -71;"
        "  if (Number.isFinite(NaN) || Number.isFinite(Infinity) || Number.isFinite(-Infinity) || Number.isFinite('8') || Number.isFinite()) return -72;"
        "  if (String('hello') !== 'hello' || String() !== '' || String(Symbol('x')) !== 'Symbol(x)') return -73;"
        "  if (!(new String('abc') instanceof String) || new String('abc').valueOf() !== 'abc') return -74;"
        "  if (''.split('/').join('|') !== '' || ''.split('/').length !== 1) return -75;"
        "  if ('/a/b/c'.split('/').join('|') !== '|a|b|c') return -76;"
        "  if ('a&b=1&c=2'.split('&', 2).join('|') !== 'a|b=1') return -77;"
        "  const customSplit = { [Symbol.split](s) { return ['custom:' + s]; } };"
        "  if ('hi'.split(customSplit)[0] !== 'custom:hi') return -78;"
        "  const dst = { a: 1 }; const src = { b: 2, c: 3 };"
        "  if (Object.assign(dst, src) !== dst || dst.b !== 2 || dst.c !== 3) return -79;"
        "  let assignThrow = false;"
        "  try { Object.assign({}, { get x() { throw new Error('assign-err'); } }); } catch (e) { assignThrow = e.message === 'assign-err'; }"
        "  if (!assignThrow) return -80;"
        "  return 1;"
        "})()";

    int32_t ok = eval_int32(ctx, f6_src, "wave_f6_semantics.js");
    assert(ok == 1);

    /* Zero-allocation proof for String(str) identity and non-allocating builtins under 0-byte headroom. */
    JSValue fn_str = eval_val(ctx, "(function(s){ return String(s); })", "f6_str.js");
    JSValue fn_fin = eval_val(ctx, "(function(x){ return Number.isFinite(x); })", "f6_fin.js");
    JSValue fn_arr = eval_val(ctx, "(function(x){ return Array.isArray(x); })", "f6_arr.js");
    JSValue fn_proto =
        eval_val(ctx, "(function(x){ return Object.getPrototypeOf(x); })", "f6_proto.js");
    JSValue s_val = JS_NewString(ctx, "application/json");
    JSValue o_val = JS_NewObject(ctx);
    assert(JS_IsFunction(ctx, fn_str) && JS_IsFunction(ctx, fn_fin) && JS_IsFunction(ctx, fn_arr) &&
           JS_IsFunction(ctx, fn_proto));
    for (int i = 0; i < 4; i++) {
        JSValue r0 = JS_Call(ctx, fn_str, JS_UNDEFINED, 1, &s_val);
        JSValue r1 = JS_Call(ctx, fn_fin, JS_UNDEFINED, 1, &o_val);
        JSValue r2 = JS_Call(ctx, fn_arr, JS_UNDEFINED, 1, &o_val);
        JSValue r3 = JS_Call(ctx, fn_proto, JS_UNDEFINED, 1, &o_val);
        assert(!JS_IsException(r0) && !JS_IsException(r1) && !JS_IsException(r2) &&
               !JS_IsException(r3));
        JS_FreeValue(ctx, r0);
        JS_FreeValue(ctx, r1);
        JS_FreeValue(ctx, r2);
        JS_FreeValue(ctx, r3);
    }
    JS_RunGC(rt);
    JSMemoryUsage base_mu;
    JS_ComputeMemoryUsage(rt, &base_mu);
    JS_SetMemoryLimit(rt, (size_t)base_mu.malloc_size);
    {
        JSValue r0 = JS_Call(ctx, fn_str, JS_UNDEFINED, 1, &s_val);
        JSValue r1 = JS_Call(ctx, fn_fin, JS_UNDEFINED, 1, &o_val);
        JSValue r2 = JS_Call(ctx, fn_arr, JS_UNDEFINED, 1, &o_val);
        JSValue r3 = JS_Call(ctx, fn_proto, JS_UNDEFINED, 1, &o_val);
        JS_SetMemoryLimit(rt, (size_t)-1);
        assert(!JS_IsException(r0) && JS_IsString(r0));
        assert(JS_ToBool(ctx, r1) == 0);
        assert(JS_ToBool(ctx, r2) == 0);
        assert(!JS_IsException(r3) && JS_IsObject(r3));
        JS_FreeValue(ctx, r0);
        JS_FreeValue(ctx, r1);
        JS_FreeValue(ctx, r2);
        JS_FreeValue(ctx, r3);
    }

    /* P1-01: Host JS_SetClassProto replacement MUST NOT change constructor prototype
     * resolution: collection constructors use new_target.prototype (C.prototype), while
     * plain Array(n) uses the context's class_proto and new Array(n) uses Array.prototype.
     * Run multiple iterations inside a function so both native-construct and C paths execute. */
    {
        static const char *const k_types[5] = {"Map", "Set", "WeakMap", "WeakSet", "Array"};
        for (int ti = 0; ti < 5; ti++) {
            char probe_src[64];
            snprintf(probe_src, sizeof(probe_src), "new %s()", k_types[ti]);
            JSValue probe = eval_val(ctx, probe_src, "f6_proto_probe.js");
            assert(!JS_IsException(probe));
            JSClassID cid = JS_GetClassID(probe);
            JS_FreeValue(ctx, probe);

            JSValue orig_proto = JS_GetClassProto(ctx, cid);
            JSValue custom_proto = JS_NewObject(ctx);
            assert(!JS_IsException(orig_proto) && !JS_IsException(custom_proto));
            JS_SetClassProto(ctx, cid, JS_DupValue(ctx, custom_proto));

            JSValue g = JS_GetGlobalObject(ctx);
            assert(JS_SetPropertyStr(ctx, g, "__f6_custom_proto", JS_DupValue(ctx, custom_proto)) >=
                   0);

            char check_src[1024];
            if (ti == 4) {
                snprintf(
                    check_src, sizeof(check_src),
                    "(function() {"
                    "  const C = Array, cp = globalThis.__f6_custom_proto;"
                    "  function run() {"
                    "    const a0 = C(4), a1 = C(4, 5), a2 = new C(4), a3 = new C(4, 5);"
                    "    if (Object.getPrototypeOf(a0) === C.prototype || Object.getPrototypeOf(a0) !== cp) return -1;"
                    "    if (Object.getPrototypeOf(a1) === C.prototype || Object.getPrototypeOf(a1) !== cp) return -2;"
                    "    if (Object.getPrototypeOf(a2) !== C.prototype) return -3;"
                    "    if (Object.getPrototypeOf(a3) !== C.prototype) return -4;"
                    "    if (a0.length !== 4 || a2.length !== 4 || (0 in a0) || (0 in a2)) return -5;"
                    "    return 1;"
                    "  }"
                    "  for (let i = 0; i < 8; i++) { const r = run(); if (r !== 1) return r; }"
                    "  return 1;"
                    "})()");
            } else {
                snprintf(
                    check_src, sizeof(check_src),
                    "(function() {"
                    "  const C = %s;"
                    "  function run() {"
                    "    const items = [new C(), new C(null), new C(undefined), new C([]), Reflect.construct(C, [])];"
                    "    for (let i = 0; i < items.length; i++) {"
                    "      if (Object.getPrototypeOf(items[i]) !== C.prototype) return -(i + 1);"
                    "    }"
                    "    return 1;"
                    "  }"
                    "  for (let i = 0; i < 8; i++) { const r = run(); if (r !== 1) return r; }"
                    "  return 1;"
                    "})()",
                    k_types[ti]);
            }
            int32_t pok = eval_int32(ctx, check_src, "f6_proto_matrix.js");
            assert(pok == 1);

            /* Also verify JS_NULL class_proto for Array: Array(4) gets null proto, new Array(4) keeps Array.prototype. */
            if (ti == 4) {
                JS_SetClassProto(ctx, cid, JS_NULL);
                int32_t null_ok = eval_int32(
                    ctx,
                    "(function() {"
                    "  function run() {"
                    "    const a0 = Array(4), a1 = new Array(4);"
                    "    if (Object.getPrototypeOf(a0) !== null) return -1;"
                    "    if (Object.getPrototypeOf(a1) !== Array.prototype) return -2;"
                    "    return 1;"
                    "  }"
                    "  for (let i = 0; i < 8; i++) { const r = run(); if (r !== 1) return r; }"
                    "  return 1;"
                    "})()",
                    "f6_array_null_proto.js");
                assert(null_ok == 1);
            }

            JSAtom cp_atom = JS_NewAtom(ctx, "__f6_custom_proto");
            JS_DeleteProperty(ctx, g, cp_atom, 0);
            JS_FreeAtom(ctx, cp_atom);
            JS_FreeValue(ctx, g);
            JS_SetClassProto(ctx, cid, orig_proto);
            JS_FreeValue(ctx, custom_proto);
        }
    }

    /* P1-02: Retaining 1,024 empty sparse arrays (len 0, 16, 64, 65) MUST NOT pre-allocate
     * element backing storage before elements are written, and MUST complete within a
     * +520,000 B memory quota matching upstream sparse allocation behavior. */
    {
        static const int k_widths[4] = {0, 16, 64, 65};
        int64_t deltas[4] = {0, 0, 0, 0};
        for (int wi = 0; wi < 4; wi++) {
            F4TrackAlloc qst;
            memset(&qst, 0, sizeof(qst));
            JSRuntime *qrt = JS_NewRuntime2(&f4_track_mf, &qst);
            assert(qrt != NULL);
            JSContext *qctx = JS_NewContext(qrt);
            assert(qctx != NULL);

            JSValue fn_batch = eval_val(qctx,
                                        "(function(n) {"
                                        "  const out = [];"
                                        "  for (let i = 0; i < 1024; i++) out.push(new Array(n));"
                                        "  return out;"
                                        "})",
                                        "f6_sparse_batch.js");
            assert(JS_IsFunction(qctx, fn_batch));
            JSValue nval = JS_NewInt32(qctx, k_widths[wi]);

            /* Warm once, release, and GC so baseline excludes one-time setup. */
            JSValue warm = JS_Call(qctx, fn_batch, JS_UNDEFINED, 1, &nval);
            assert(!JS_IsException(warm));
            JS_FreeValue(qctx, warm);
            JS_RunGC(qrt);

            JSMemoryUsage before_mu, after_mu;
            JS_ComputeMemoryUsage(qrt, &before_mu);
            JS_SetMemoryLimit(qrt, (size_t)before_mu.malloc_size + 520000u);
            JSValue retained = JS_Call(qctx, fn_batch, JS_UNDEFINED, 1, &nval);
            JS_SetMemoryLimit(qrt, (size_t)-1);
            assert(!JS_IsException(retained) && JS_IsArray(retained));

            JS_ComputeMemoryUsage(qrt, &after_mu);
            deltas[wi] = after_mu.malloc_size - before_mu.malloc_size;
            assert(deltas[wi] > 0 && deltas[wi] < 262144);

            /* Verify logical length and genuine hole semantics on retained sparse arrays. */
            JSValue elem0 = JS_GetPropertyUint32(qctx, retained, 0);
            assert(JS_IsArray(elem0));
            JSValue lval = JS_GetPropertyStr(qctx, elem0, "length");
            int32_t llen = -1;
            assert(JS_ToInt32(qctx, &llen, lval) == 0 && llen == k_widths[wi]);
            if (k_widths[wi] > 0) {
                JSAtom a0 = JS_NewAtomUInt32(qctx, 0);
                int has0 = JS_HasProperty(qctx, elem0, a0);
                JS_FreeAtom(qctx, a0);
                assert(has0 == 0);
            }
            JS_FreeValue(qctx, lval);
            JS_FreeValue(qctx, elem0);
            JS_FreeValue(qctx, retained);
            JS_FreeValue(qctx, fn_batch);
            JS_FreeContext(qctx);
            JS_FreeRuntime(qrt);
            assert(qst.live_allocs == 0 && qst.live_bytes == 0);
        }
        /* Length 64 MUST NOT allocate extra backing compared to length 65 (within 8 KiB). */
        int64_t diff64_65 =
            deltas[2] >= deltas[3] ? (deltas[2] - deltas[3]) : (deltas[3] - deltas[2]);
        assert(diff64_65 < 8192);
    }

    /* P2-01 & P2-02: JSON.stringify direct fast path (clean-shape reuse, inline leaves,
     * mid-buffer UTF-16 widening, escaped/non-enum/deleted/null-proto/toJSON parity) and
     * early-exit ASCII case conversion with mixed Latin-1 fallback. */
    assert(
        eval_int32(
            ctx,
            "(function() {\n"
            "  const items = [];\n"
            "  for (let i = 0; i < 8; i++) {\n"
            "    items.push({ id: 'id-' + i, qty: i === 0 ? -2147483648 : (i === 1 ? 2147483647 : i),\n"
            "                 ok: (i & 1) === 0, nil: null, empty: '', tags: ['eu', '', i, -i] });\n"
            "  }\n"
            "  const wideAfterClean = { a: 'clean', w: '\\u4e2d\\u6587', b: 'after', n: -42, t: true, f: false, z: null, arr: ['x', 7] };\n"
            "  const escKeys = { 'k\"q': 'v\"q', 'k\\\\b': 'v\\\\b', 'k\\n\\t\\r\\u0000': 'v\\b\\f\\u001f' };\n"
            "  const mixedShape = { a: 1, b: 2, c: 3 };\n"
            "  delete mixedShape.b;\n"
            "  Object.defineProperty(mixedShape, 'hidden', { value: 9, enumerable: false });\n"
            "  mixedShape[Symbol('s')] = 10;\n"
            "  mixedShape.undef = undefined;\n"
            "  mixedShape.fn = function() {};\n"
            "  const nullProto = Object.create(null);\n"
            "  nullProto.k = 'v';\n"
            "  nullProto.n = 0;\n"
            "  let toJsonCalls = 0;\n"
            "  const nonEnumToJson = { a: 1 };\n"
            "  Object.defineProperty(nonEnumToJson, 'toJSON', { value() { toJsonCalls++; return { hit: true }; }, enumerable: false });\n"
            "  const cases = [\n"
            "    { ok: true, flag: false, nil: null, items, nested: { s: 'ok', n: 123 } },\n"
            "    wideAfterClean,\n"
            "    { surr: '\\ud800', tail: 'ascii', n: 5 },\n"
            "    escKeys,\n"
            "    mixedShape,\n"
            "    nullProto,\n"
            "    nonEnumToJson,\n"
            "  ];\n"
            "  for (let iter = 0; iter < 16; iter++) {\n"
            "    for (let k = 0; k < cases.length; k++) {\n"
            "      const a = JSON.stringify(cases[k]);\n"
            "      const b = JSON.stringify(cases[k], null);\n"
            "      const c = JSON.stringify(cases[k], undefined, undefined, 'extra');\n"
            "      if (a !== b || a !== c) return -(100 + k);\n"
            "    }\n"
            "    if ('A\\xe9'.toLowerCase() !== 'a\\xe9') return -201;\n"
            "    if ('a\\xdf'.toUpperCase() !== 'ASS') return -202;\n"
            "    if ('AbC\\xc4'.toLowerCase() !== 'abc\\xe4') return -203;\n"
            "    if ('X-Header-Name'.toLowerCase() !== 'x-header-name') return -204;\n"
            "    if ('already-lower'.toLowerCase() !== 'already-lower') return -205;\n"
            "  }\n"
            "  if (toJsonCalls !== 48) return -206;\n"
            "  return 1;\n"
            "})()",
            "f6_json_case_edge.js") == 1);

    /* P1-03: Small-object and small-array JSON.stringify MUST NOT OOM under custom
     * host allocator hard quotas or JS_SetMemoryLimit due to speculative buffer sizing,
     * while genuinely insufficient headroom MUST still fail cleanly with 0 leaks. */
    {
        static const char *const k_inputs[4] = {
            "({a:1,b:2,c:3,d:4})",
            "({a:1,b:2,c:3,d:4,e:5})",
            "[1,2,3,4]",
            "[1,2,3,4,5]",
        };
        static const char *const k_expect[4] = {
            "{\"a\":1,\"b\":2,\"c\":3,\"d\":4}",
            "{\"a\":1,\"b\":2,\"c\":3,\"d\":4,\"e\":5}",
            "[1,2,3,4]",
            "[1,2,3,4,5]",
        };
        static const size_t k_budgets[3] = {768u, 1280u, 4096u};

        for (int wi = 0; wi < 4; wi++) {
            for (int js_call = 0; js_call < 2; js_call++) {
                for (int engine_lim = 0; engine_lim < 2; engine_lim++) {
                    for (int bi = 0; bi < 3; bi++) {
                        F4TrackAlloc qst;
                        memset(&qst, 0, sizeof(qst));
                        JSRuntime *qrt = JS_NewRuntime2(&f4_track_mf, &qst);
                        assert(qrt != NULL);
                        JSContext *qctx = JS_NewContext(qrt);
                        assert(qctx != NULL);

                        JSValue val = eval_val(qctx, k_inputs[wi], "f6_json_quota_in.js");
                        JSValue fn =
                            eval_val(qctx, "(function serialize(v) { return JSON.stringify(v); })",
                                     "f6_json_quota_fn.js");
                        assert(!JS_IsException(val) && JS_IsFunction(qctx, fn));

                        for (int w = 0; w < 8; w++) {
                            JSValue warm =
                                js_call ? JS_Call(qctx, fn, JS_UNDEFINED, 1, &val)
                                        : JS_JSONStringify(qctx, val, JS_UNDEFINED, JS_UNDEFINED);
                            assert(!JS_IsException(warm));
                            JS_FreeValue(qctx, warm);
                        }
                        JS_RunGC(qrt);

                        JSMemoryUsage mu;
                        JS_ComputeMemoryUsage(qrt, &mu);
                        size_t budget = k_budgets[bi];
                        if (engine_lim)
                            JS_SetMemoryLimit(qrt, (size_t)mu.malloc_size + budget);
                        else
                            qst.byte_limit = qst.live_bytes + budget;

                        JSValue res = js_call
                                          ? JS_Call(qctx, fn, JS_UNDEFINED, 1, &val)
                                          : JS_JSONStringify(qctx, val, JS_UNDEFINED, JS_UNDEFINED);

                        qst.byte_limit = 0;
                        JS_SetMemoryLimit(qrt, (size_t)-1);

                        assert(!JS_IsException(res) && JS_IsString(res));
                        const char *s = JS_ToCString(qctx, res);
                        assert(s != NULL && strcmp(s, k_expect[wi]) == 0);
                        JS_FreeCString(qctx, s);
                        JS_FreeValue(qctx, res);

                        JS_FreeValue(qctx, fn);
                        JS_FreeValue(qctx, val);
                        JS_FreeContext(qctx);
                        JS_FreeRuntime(qrt);
                        assert(qst.live_allocs == 0 && qst.live_bytes == 0);
                    }
                }
            }
        }

        /* Genuine insufficient-budget control: a 1,600-byte payload MUST throw OOM under
         * a +768 B budget for both host allocator quota and JS_SetMemoryLimit, with 0 leaks. */
        for (int js_call = 0; js_call < 2; js_call++) {
            for (int engine_lim = 0; engine_lim < 2; engine_lim++) {
                F4TrackAlloc qst;
                memset(&qst, 0, sizeof(qst));
                JSRuntime *qrt = JS_NewRuntime2(&f4_track_mf, &qst);
                assert(qrt != NULL);
                JSContext *qctx = JS_NewContext(qrt);
                assert(qctx != NULL);

                JSValue val = eval_val(qctx, "({a:1,b:2,c:3,d:4,s:'x'.repeat(1600)})",
                                       "f6_json_quota_big.js");
                JSValue fn = eval_val(qctx, "(function serialize(v) { return JSON.stringify(v); })",
                                      "f6_json_quota_big_fn.js");
                assert(!JS_IsException(val) && JS_IsFunction(qctx, fn));
                JS_RunGC(qrt);

                JSMemoryUsage mu;
                JS_ComputeMemoryUsage(qrt, &mu);
                if (engine_lim)
                    JS_SetMemoryLimit(qrt, (size_t)mu.malloc_size + 768u);
                else
                    qst.byte_limit = qst.live_bytes + 768u;

                JSValue res = js_call ? JS_Call(qctx, fn, JS_UNDEFINED, 1, &val)
                                      : JS_JSONStringify(qctx, val, JS_UNDEFINED, JS_UNDEFINED);

                qst.byte_limit = 0;
                JS_SetMemoryLimit(qrt, (size_t)-1);

                assert(JS_IsException(res));
                JSValue exc = JS_GetException(qctx);
                JS_FreeValue(qctx, exc);

                JS_FreeValue(qctx, fn);
                JS_FreeValue(qctx, val);
                JS_FreeContext(qctx);
                JS_FreeRuntime(qrt);
                assert(qst.live_allocs == 0 && qst.live_bytes == 0);
            }
        }
    }

    /* OOM cleanup tests for Object.keys / Object.values / Object.entries and for..of start. */
    {
        JSValue big_obj = eval_val(
            ctx,
            "(function(){ const o = {}; for (let i = 0; i < 64; i++) o['key_' + i] = i; return o; })()",
            "f6_bigobj.js");
        JSValue fn_ok = eval_val(ctx, "(function(o){ return Object.keys(o); })", "f6_ok.js");
        JSValue fn_ov = eval_val(ctx, "(function(o){ return Object.values(o); })", "f6_ov.js");
        JSValue fn_oe = eval_val(ctx, "(function(o){ return Object.entries(o); })", "f6_oe.js");
        JSValue fn_fo = eval_val(
            ctx, "(function(a){ let s = 0; for (const x of a) s += x; return s; })", "f6_fo.js");
        JSValue arr2 = eval_val(ctx, "[1, 2]", "f6_arr2.js");
        assert(!JS_IsException(big_obj) && JS_IsFunction(ctx, fn_ok) && JS_IsFunction(ctx, fn_ov) &&
               JS_IsFunction(ctx, fn_oe) && JS_IsFunction(ctx, fn_fo) && !JS_IsException(arr2));
        /* Warm once, then force OOM at 0 headroom. */
        JSValue w1 = JS_Call(ctx, fn_ok, JS_UNDEFINED, 1, &big_obj);
        JSValue w2 = JS_Call(ctx, fn_ov, JS_UNDEFINED, 1, &big_obj);
        JSValue w3 = JS_Call(ctx, fn_oe, JS_UNDEFINED, 1, &big_obj);
        JSValue w4 = JS_Call(ctx, fn_fo, JS_UNDEFINED, 1, &arr2);
        assert(!JS_IsException(w1) && !JS_IsException(w2) && !JS_IsException(w3) &&
               !JS_IsException(w4));
        JS_FreeValue(ctx, w1);
        JS_FreeValue(ctx, w2);
        JS_FreeValue(ctx, w3);
        JS_FreeValue(ctx, w4);

        JSValue fns[4] = {fn_ok, fn_ov, fn_oe, fn_fo};
        JSValue args[4] = {big_obj, big_obj, big_obj, arr2};
        for (int i = 0; i < 4; i++) {
            JS_RunGC(rt);
            JS_ComputeMemoryUsage(rt, &base_mu);
            JS_SetMemoryLimit(rt, (size_t)base_mu.malloc_size + (i == 3 ? 0u : 256u));
            JSValue r = JS_Call(ctx, fns[i], JS_UNDEFINED, 1, &args[i]);
            JS_SetMemoryLimit(rt, (size_t)-1);
            assert(JS_IsException(r));
            JS_FreeValue(ctx, JS_GetException(ctx));
        }

        JS_FreeValue(ctx, arr2);
        JS_FreeValue(ctx, fn_fo);
        JS_FreeValue(ctx, fn_oe);
        JS_FreeValue(ctx, fn_ov);
        JS_FreeValue(ctx, fn_ok);
        JS_FreeValue(ctx, big_obj);
    }

    JS_FreeValue(ctx, o_val);
    JS_FreeValue(ctx, s_val);
    JS_FreeValue(ctx, fn_proto);
    JS_FreeValue(ctx, fn_arr);
    JS_FreeValue(ctx, fn_fin);
    JS_FreeValue(ctx, fn_str);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_wave_f7_date_json_template_reflect_bound_private(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    const char *f7_src =
        "(function() {"
        "  'use strict';"
        "  /* 1. JSON.stringify direct Date emission & override guards. */"
        "  const d0 = new Date(0);"
        "  const d1 = new Date('2026-12-05T04:30:15.123Z');"
        "  const dNeg = new Date(Date.UTC(-1, 0, 2, 3, 4, 5, 6));"
        "  const dBig = new Date(Date.UTC(10000, 11, 31, 23, 59, 59, 999));"
        "  const dNan = new Date(NaN);"
        "  if (JSON.stringify(d0) !== '\"1970-01-01T00:00:00.000Z\"') return -1;"
        "  if (JSON.stringify(d1) !== '\"2026-12-05T04:30:15.123Z\"') return -2;"
        "  if (JSON.stringify(dNeg) !== '\"-000001-01-02T03:04:05.006Z\"') return -3;"
        "  if (JSON.stringify(dBig) !== '\"+010000-12-31T23:59:59.999Z\"') return -4;"
        "  if (JSON.stringify(dNan) !== 'null') return -5;"
        "  const payload = { id: 'o1', items: [d0, d1, dNan], tail: d1 };"
        "  const expect = '{\"id\":\"o1\",\"items\":[\"1970-01-01T00:00:00.000Z\",\"2026-12-05T04:30:15.123Z\",null],\"tail\":\"2026-12-05T04:30:15.123Z\"}';"
        "  for (let i = 0; i < 40; i++) {"
        "    if (JSON.stringify(payload) !== expect) return -6;"
        "  }"
        "  /* Own property on Date must decline and preserve custom toJSON / toISOString. */"
        "  const dOwn = new Date(0);"
        "  dOwn.toJSON = () => 'custom-own';"
        "  if (JSON.stringify({ d: dOwn }) !== '{\"d\":\"custom-own\"}') return -7;"
        "  const dOwnIso = new Date(0);"
        "  dOwnIso.toISOString = () => 'own-iso';"
        "  if (JSON.stringify({ d: dOwnIso }) !== '{\"d\":\"own-iso\"}') return -8;"
        "  /* Date.prototype overrides: toJSON, toISOString, valueOf, Symbol.toPrimitive. */"
        "  const origToJson = Date.prototype.toJSON;"
        "  const origToIso = Date.prototype.toISOString;"
        "  const origValOf = Date.prototype.valueOf;"
        "  const origToPrim = Date.prototype[Symbol.toPrimitive];"
        "  try {"
        "    let nestedSeen = '';"
        "    Date.prototype.toJSON = function() { nestedSeen = JSON.stringify({ k: 1 }); return 'proto-tj'; };"
        "    if (JSON.stringify({ d: d1 }) !== '{\"d\":\"proto-tj\"}' || nestedSeen !== '{\"k\":1}') return -9;"
        "    Date.prototype.toJSON = origToJson;"
        "    Date.prototype.toISOString = function() { return 'proto-iso'; };"
        "    if (JSON.stringify({ d: d1 }) !== '{\"d\":\"proto-iso\"}') return -10;"
        "    Date.prototype.toISOString = origToIso;"
        "    Date.prototype.valueOf = function() { return NaN; };"
        "    if (JSON.stringify({ d: d1 }) !== '{\"d\":null}') return -11;"
        "    Date.prototype.valueOf = origValOf;"
        "    Object.defineProperty(Date.prototype, Symbol.toPrimitive, { value: function() { return NaN; }, configurable: true });"
        "    if (JSON.stringify({ d: d1 }) !== '{\"d\":null}') return -12;"
        "  } finally {"
        "    Date.prototype.toJSON = origToJson;"
        "    Date.prototype.toISOString = origToIso;"
        "    Date.prototype.valueOf = origValOf;"
        "    Object.defineProperty(Date.prototype, Symbol.toPrimitive, { value: origToPrim, writable: false, enumerable: false, configurable: true });"
        "  }"
        "  if (JSON.stringify({ d: d1 }) !== '{\"d\":\"2026-12-05T04:30:15.123Z\"}') return -13;"
        ""
        "  /* 2. Multi-part template literals, empty-string identity, and rope+int32 concat. */"
        "  const prefix = 'prefix-0123456789-abcdefghijklmnopqrstuvwxyz-';"
        "  for (let i = 0; i < 40; i++) {"
        "    const s1 = `${''}${'abc'}${''}`;"
        "    if (s1 !== 'abc') return -20;"
        "    const s2 = `${prefix}|${i}|${i * 10}|end-${i + 1}`;"
        "    if (s2 !== prefix + '|' + i + '|' + (i * 10) + '|end-' + (i + 1)) return -21;"
        "    const wide = `${prefix}東京-${i}-ω`;"
        "    if (!wide.endsWith('東京-' + i + '-ω')) return -22;"
        "    let r = prefix + 'a';"
        "    r = r + 'b' + i + 'c';"
        "    if (!r.endsWith('ab' + i + 'c')) return -23;"
        "  }"
        ""
        "  /* 3. Reflect.apply on bytecode & native functions, argList mutation, and errors. */"
        "  function sumThis(a, b, c) { return this.base + a + b + (c || 0); }"
        "  const recv = { base: 100 };"
        "  for (let i = 0; i < 40; i++) {"
        "    if (Reflect.apply(sumThis, recv, [1, 2, i]) !== 103 + i) return -30;"
        "    if (Reflect.apply(String.prototype.slice, 'hello-world', [0, 5]) !== 'hello') return -31;"
        "    if (Reflect.apply(String.prototype.slice, 'hello', [1]) !== 'ello') return -32;"
        "  }"
        "  const mutArr = ['x', 'y', 'z'];"
        "  if (Reflect.apply(Array.prototype.pop, mutArr, mutArr) !== 'z' || mutArr.length !== 2) return -33;"
        "  let errOk = false;"
        "  try { Reflect.apply(sumThis, recv, null); } catch (e) { errOk = e instanceof TypeError; }"
        "  if (!errOk) return -34;"
        "  errOk = false;"
        "  try { Reflect.apply(123, recv, []); } catch (e) { errOk = e instanceof TypeError; }"
        "  if (!errOk) return -35;"
        "  function boom(x) { if (x < 0) throw new RangeError('neg'); return x; }"
        "  errOk = false;"
        "  try { Reflect.apply(boom, null, [-1]); } catch (e) { errOk = e instanceof RangeError; }"
        "  if (!errOk) return -36;"
        ""
        "  /* 4. Bound functions: 0-arg, multi-arg, nested bind, strict this, new Bound. */"
        "  function add3(a, b, c) { return this.v + a + b + c; }"
        "  const b0 = add3.bind({ v: 10 });"
        "  const b1 = add3.bind({ v: 20 }, 1);"
        "  const b2 = add3.bind({ v: 30 }, 1, 2);"
        "  const bNested = b1.bind({ v: 999 }, 2);"
        "  for (let i = 0; i < 40; i++) {"
        "    if (b0(1, 2, i) !== 13 + i) return -40;"
        "    if (b1(2, i) !== 23 + i) return -41;"
        "    if (b2(i) !== 33 + i) return -42;"
        "    if (bNested(i) !== 23 + i) return -43;"
        "  }"
        "  const bBoom = boom.bind(null, -5);"
        "  errOk = false;"
        "  try { bBoom(); } catch (e) { errOk = e instanceof RangeError; }"
        "  if (!errOk) return -44;"
        "  function Pair(a, b) { this.a = a; this.b = b; }"
        "  const BoundPair = Pair.bind(null, 7);"
        "  const bp = new BoundPair(9);"
        "  if (bp.a !== 7 || bp.b !== 9 || !(bp instanceof Pair)) return -45;"
        ""
        "  /* 5. Private fields, private getters/methods, brands, and #x in obj. */"
        "  class Box {"
        "    #a; #b; #c; #d; #e; #f;"
        "    constructor(v) { this.#a = v; this.#b = v + 1; this.#c = null; this.#d = 's'; this.#e = 0; this.#f = true; }"
        "    #double(x) { return x * 2; }"
        "    get #computed() { return this.#a + this.#b; }"
        "    step(k) {"
        "      this.#e = this.#double(k);"
        "      this.#c = this.#computed + this.#e;"
        "      return this.#c + (this.#f ? 1 : 0);"
        "    }"
        "    static hasA(o) { return #a in o; }"
        "    static readA(o) { return o.#a; }"
        "  }"
        "  for (let i = 0; i < 40; i++) {"
        "    const bx = new Box(i);"
        "    if (bx.step(3) !== (2 * i + 1) + 6 + 1) return -50;"
        "    if (!Box.hasA(bx) || Box.hasA({})) return -51;"
        "  }"
        "  errOk = false;"
        "  try { Box.readA({}); } catch (e) { errOk = e instanceof TypeError; }"
        "  if (!errOk) return -52;"
        "  errOk = false;"
        "  try { Box.prototype.step.call({}, 1); } catch (e) { errOk = e instanceof TypeError; }"
        "  if (!errOk) return -53;"
        "  return 1;"
        "})()";

    JSValue r = eval_val(ctx, f7_src, "wave_f7.js");
    if (JS_IsException(r)) {
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        fprintf(stderr, "wave_f7 exception: %s\n", msg ? msg : "(null)");
        JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);
        assert(0);
    }
    int32_t code = 0;
    assert(JS_ToInt32(ctx, &code, r) == 0);
    if (code != 1)
        fprintf(stderr, "wave_f7 failed with code=%d\n", code);
    assert(code == 1);
    JS_FreeValue(ctx, r);

    /* Cross-realm Date with modified Date.prototype.toJSON MUST decline fast Date path. */
    JSContext *ctx2 = JS_NewContext(rt);
    assert(ctx2 != NULL);
    JSValue xdate = eval_val(ctx2,
                             "(function(){ Date.prototype.toJSON = function(){ return 'realm2'; }; "
                             "return new Date(0); })()",
                             "f7_realm2.js");
    assert(!JS_IsException(xdate));
    JSValue g1 = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, g1, "__xdate", JS_DupValue(ctx2, xdate)) >= 0);
    JSValue xr =
        eval_val(ctx, "JSON.stringify({ d: __xdate }) === '{\"d\":\"realm2\"}'", "f7_xr.js");
    assert(JS_IsBool(xr) && JS_ToBool(ctx, xr) == 1);
    JS_FreeValue(ctx, xr);
    JSAtom xatom = JS_NewAtom(ctx, "__xdate");
    JS_DeleteProperty(ctx, g1, xatom, 0);
    JS_FreeAtom(ctx, xatom);
    JS_FreeValue(ctx, g1);
    JS_FreeValue(ctx2, xdate);
    JS_FreeContext(ctx2);

    /* Tight custom-allocator quota check for JSON.stringify(Date) + OOM cleanup. */
    JSValue dt_arr =
        eval_val(ctx, "Array.from({length: 64}, (_, i) => new Date(1700000000000 + i * 1000))",
                 "f7_dt_arr.js");
    assert(!JS_IsException(dt_arr));
    JSValue ok_s = JS_JSONStringify(ctx, dt_arr, JS_UNDEFINED, JS_UNDEFINED);
    assert(!JS_IsException(ok_s));
    JS_FreeValue(ctx, ok_s);
    JS_RunGC(rt);
    JSMemoryUsage base_mu;
    JS_ComputeMemoryUsage(rt, &base_mu);
    JS_SetMemoryLimit(rt, (size_t)base_mu.malloc_size + 512u);
    JSValue oom_s = JS_JSONStringify(ctx, dt_arr, JS_UNDEFINED, JS_UNDEFINED);
    JS_SetMemoryLimit(rt, (size_t)-1);
    assert(JS_IsException(oom_s));
    JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, dt_arr);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_wave_f8_strkey_and_builtins(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    const char *f8_src =
        "(function() {"
        "  'use strict';"
        "  /* 1. Dynamic string-key get/set on null-proto & plain objects + edge cases. */"
        "  const keys = ['region', 'sort', 'currency', 'limit', 'x-trace-id', ''];"
        "  for (let iter = 0; iter < 40; iter++) {"
        "    const np = Object.create(null);"
        "    const po = {};"
        "    for (let i = 0; i < keys.length; i++) {"
        "      const k = keys[i].slice(0);"
        "      np[k] = 'v' + i + '-' + iter;"
        "      po[k] = i + iter;"
        "    }"
        "    np['region'] = 'updated-' + iter;"
        "    if (np['region'] !== 'updated-' + iter || np[''] !== 'v5-' + iter) return -1;"
        "    if (po['currency'] !== 2 + iter || po['missing'] !== undefined) return -2;"
        "    if (np['missing'] !== undefined) return -3;"
        "  }"
        "  /* Non-writable own property MUST throw TypeError in strict mode. */"
        "  const ro = {}; Object.defineProperty(ro, 'k', { value: 1, writable: false });"
        "  let errOk = false;"
        "  try { ro['k'] = 2; } catch (e) { errOk = e instanceof TypeError; }"
        "  if (!errOk || ro['k'] !== 1) return -4;"
        "  /* Setter on Object.prototype MUST run on plain object dynamic set. */"
        "  let setterVal = 0;"
        "  Object.defineProperty(Object.prototype, '__f8_trap', {"
        "    configurable: true, set(v) { setterVal = v; }, get() { return setterVal; }"
        "  });"
        "  try {"
        "    const t = {}; t['__f8_trap'] = 77;"
        "    if (setterVal !== 77 || t['__f8_trap'] !== 77) return -5;"
        "  } finally { delete Object.prototype.__f8_trap; }"
        "  /* Wide key & numeric key on plain object. */"
        "  const wo = {}; wo['東京'] = 9; wo['0'] = 42;"
        "  if (wo['東京'] !== 9 || wo[0] !== 42) return -6;"
        ""
        "  /* 2. String.prototype.trim / trimStart / trimEnd. */"
        "  for (let i = 0; i < 40; i++) {"
        "    if ('clean'.trim() !== 'clean') return -10;"
        "    if ('  \\t\\nhello\\r\\n  '.trim() !== 'hello') return -11;"
        "    if ('   '.trim() !== '') return -12;"
        "    if ('  x  '.trimStart() !== 'x  ' || '  x  '.trimEnd() !== '  x') return -13;"
        "    if ('  a  '.trim() !== 'a') return -14;"
        "    if ('\\u00a0hi\\u00a0'.trim() !== 'hi') return -15;"
        "    if ('\\u2003ok\\u2003'.trim() !== 'ok') return -16;"
        "    if ('  aéb  '.trim() !== 'aéb') return -17;"
        "    if (String.prototype.trim.call(123) !== '123') return -18;"
        "  }"
        ""
        "  /* 3. String.prototype.replace / replaceAll. */"
        "  for (let i = 0; i < 40; i++) {"
        "    if ('hello-world-world'.replace('world', 'qjs') !== 'hello-qjs-world') return -20;"
        "    if ('hello'.replace('zzz', 'qjs') !== 'hello') return -21;"
        "    if ('abc'.replace('', 'X') !== 'Xabc') return -22;"
        "    if ('abc'.replace('abc', '') !== '') return -23;"
        "    if ('a-b'.replace('b', '[$&]') !== 'a-[b]') return -24;"
        "    if ('a-b'.replace('b', '$$') !== 'a-$') return -25;"
        "    if ('a-b-b'.replaceAll('b', 'c') !== 'a-c-c') return -26;"
        "    if ('foo123'.replace(/\\d+/, 'X') !== 'fooX') return -27;"
        "    if ('東京-大阪'.replace('大阪', '京都') !== '東京-京都') return -28;"
        "  }"
        "  const customRep = { [Symbol.replace](s, r) { return s + ':' + r; } };"
        "  if ('hi'.replace(customRep, 'ok') !== 'hi:ok') return -29;"
        ""
        "  /* 4. Array.prototype.join. */"
        "  for (let i = 0; i < 40; i++) {"
        "    if (['a', 'b', 'c'].join() !== 'a,b,c') return -30;"
        "    if (['a', 'b', 'c'].join('') !== 'abc') return -31;"
        "    if (['a', 'b', 'c'].join(' - ') !== 'a - b - c') return -32;"
        "    if ([1, null, undefined, 'x', -42].join('|') !== '1|||x|-42') return -33;"
        "    if ([].join(',') !== '' || ['only'].join(',') !== 'only' || [null].join(',') !== '') return -34;"
        "    if ([7].join(',') !== '7') return -35;"
        "    if ([{ toString() { return 'obj'; } }, 'z'].join(':') !== 'obj:z') return -36;"
        "  }"
        ""
        "  /* 5. Array.prototype.indexOf & includes. */"
        "  const arrMix = ['alpha', 'beta', 42, -0, NaN, true, false, null, undefined, ro];"
        "  for (let i = 0; i < 40; i++) {"
        "    const dynBeta = ('be' + 'ta');"
        "    if (arrMix.indexOf(dynBeta) !== 1 || !arrMix.includes(dynBeta)) return -40;"
        "    if (arrMix.indexOf('nope') !== -1 || arrMix.includes('nope')) return -41;"
        "    if (arrMix.indexOf(42) !== 2 || !arrMix.includes(42, 2) || arrMix.includes(42, 3)) return -42;"
        "    if (arrMix.indexOf(0) !== 3 || !arrMix.includes(0)) return -43;"
        "    if (arrMix.indexOf(NaN) !== -1 || !arrMix.includes(NaN)) return -44;"
        "    if (arrMix.indexOf(true) !== 5 || arrMix.indexOf(false) !== 6) return -45;"
        "    if (arrMix.indexOf(null) !== 7 || arrMix.indexOf(undefined) !== 8) return -46;"
        "    if (arrMix.indexOf(ro) !== 9 || arrMix.indexOf(ro, -1) !== 9) return -47;"
        "  }"
        ""
        "  /* 6. Array.prototype.slice + subclass / Symbol.species preservation. */"
        "  const src = [10, 20, 30, 40, 50, 60];"
        "  for (let i = 0; i < 40; i++) {"
        "    if (src.slice(1, 4).join(',') !== '20,30,40') return -50;"
        "    if (src.slice(-2).join(',') !== '50,60') return -51;"
        "    if (src.slice(4, 2).length !== 0) return -52;"
        "    if (src.slice().join(',') !== '10,20,30,40,50,60') return -53;"
        "  }"
        "  class SubArr extends Array {}"
        "  const sub = new SubArr(1, 2, 3);"
        "  const subSl = sub.slice(1);"
        "  if (!(subSl instanceof SubArr) || subSl.join(',') !== '2,3') return -54;"
        "  const customSpeciesArr = [1, 2, 3];"
        "  customSpeciesArr.constructor = { [Symbol.species]: SubArr };"
        "  if (!(customSpeciesArr.slice(0, 2) instanceof SubArr)) return -55;"
        ""
        "  /* 7. Object.fromEntries + monkey-patch & error semantics. */"
        "  for (let i = 0; i < 40; i++) {"
        "    const entries = [['a', 1], ['b', 'two'], ['a', 3], ['c', true]];"
        "    const res = Object.fromEntries(entries);"
        "    if (res.a !== 3 || res.b !== 'two' || res.c !== true || Object.keys(res).join(',') !== 'a,b,c') return -60;"
        "  }"
        "  const numRes = Object.fromEntries([['0', 'z'], ['k', 1]]);"
        "  if (numRes[0] !== 'z' || numRes.k !== 1) return -61;"
        "  const m = new Map([['x', 10], ['y', 20]]);"
        "  const mRes = Object.fromEntries(m);"
        "  if (mRes.x !== 10 || mRes.y !== 20) return -62;"
        "  errOk = false;"
        "  try { Object.fromEntries([123]); } catch (e) { errOk = e instanceof TypeError; }"
        "  if (!errOk) return -63;"
        "  const origIter = Array.prototype[Symbol.iterator];"
        "  try {"
        "    Array.prototype[Symbol.iterator] = function() { let d = 0; return { next() { return d++ ? { done: true } : { done: false, value: ['patched', 9] }; } }; };"
        "    const pr = Object.fromEntries([['ignored', 1]]);"
        "    if (pr.patched !== 9 || pr.ignored !== undefined) return -64;"
        "  } finally { Array.prototype[Symbol.iterator] = origIter; }"
        "  return 1;"
        "})()";

    JSValue r = eval_val(ctx, f8_src, "wave_f8.js");
    if (JS_IsException(r)) {
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        fprintf(stderr, "wave_f8 exception: %s\n", msg ? msg : "(null)");
        JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);
        assert(0);
    }
    int32_t code = 0;
    assert(JS_ToInt32(ctx, &code, r) == 0);
    if (code != 1)
        fprintf(stderr, "wave_f8 failed with code=%d\n", code);
    assert(code == 1);
    JS_FreeValue(ctx, r);

    /* OOM cleanup verification for Wave F8 allocating fast paths under tight quota. */
    JSValue big_arr = eval_val(ctx, "Array.from({length: 512}, (_, i) => 'seg-' + i)", "f8_big.js");
    JSValue fn_join = eval_val(ctx, "(function(a) { return a.join(','); })", "f8_join.js");
    JSValue fn_slice = eval_val(ctx, "(function(a) { return a.slice(0, 512); })", "f8_slice.js");
    assert(!JS_IsException(big_arr) && JS_IsFunction(ctx, fn_join) && JS_IsFunction(ctx, fn_slice));
    JSValue w1 = JS_Call(ctx, fn_join, JS_UNDEFINED, 1, &big_arr);
    JSValue w2 = JS_Call(ctx, fn_slice, JS_UNDEFINED, 1, &big_arr);
    assert(!JS_IsException(w1) && !JS_IsException(w2));
    JS_FreeValue(ctx, w1);
    JS_FreeValue(ctx, w2);

    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    JS_SetMemoryLimit(rt, (size_t)mu.malloc_size + 256u);
    JSValue oom1 = JS_Call(ctx, fn_join, JS_UNDEFINED, 1, &big_arr);
    JS_SetMemoryLimit(rt, (size_t)-1);
    assert(JS_IsException(oom1));
    JS_FreeValue(ctx, JS_GetException(ctx));

    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &mu);
    JS_SetMemoryLimit(rt, (size_t)mu.malloc_size + 256u);
    JSValue oom2 = JS_Call(ctx, fn_slice, JS_UNDEFINED, 1, &big_arr);
    JS_SetMemoryLimit(rt, (size_t)-1);
    assert(JS_IsException(oom2));
    JS_FreeValue(ctx, JS_GetException(ctx));

    JS_FreeValue(ctx, fn_slice);
    JS_FreeValue(ctx, fn_join);
    JS_FreeValue(ctx, big_arr);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_wave_f9_ctor_forof_and_primitives(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    static const char *f9_src =
        "(function() {"
        "  'use strict';"
        "  /* F9.1: ES6 class constructors (complex bodies, default args, #private, nested new, return override, throws). */"
        "  class Inner {"
        "    constructor(k, v) { this.k = String(k); this.v = v === undefined ? 'dflt' : String(v); }"
        "  }"
        "  class ComplexCtor {"
        "    #tag = 'priv';"
        "    #count;"
        "    constructor(name = 'anon', items = null) {"
        "      this.name = String(name);"
        "      this.#count = items ? items.length : 0;"
        "      this.inner = new Inner('n', this.#count);"
        "      if (this.#count > 1) this.extra = items[0];"
        "    }"
        "    summary() { return this.#tag + ':' + this.name + ':' + this.#count + ':' + this.inner.v; }"
        "  }"
        "  for (let i = 0; i < 64; i++) {"
        "    const c1 = new ComplexCtor('a', ['x', 'y']);"
        "    if (c1.summary() !== 'priv:a:2:2' || c1.extra !== 'x') return -1;"
        "    const c2 = new ComplexCtor();"
        "    if (c2.summary() !== 'priv:anon:0:0' || c2.extra !== undefined) return -2;"
        "  }"
        "  let noNewOk = false;"
        "  try { ComplexCtor('bad'); } catch (e) { noNewOk = e instanceof TypeError; }"
        "  if (!noNewOk) return -3;"
        "  class NoThisCtor { constructor(x) { if (x < 0) throw new RangeError('neg'); } }"
        "  for (let i = 0; i < 32; i++) {"
        "    const nt = new NoThisCtor(i);"
        "    if (!(nt instanceof NoThisCtor)) return -4;"
        "  }"
        "  let ctorThrow = false;"
        "  try { new NoThisCtor(-1); } catch (e) { ctorThrow = e instanceof RangeError; }"
        "  if (!ctorThrow) return -5;"
        "  const customRet = { sentinel: 99 };"
        "  class RetOverride { constructor(flag) { this.a = 1; if (flag) return customRet; return 42; } }"
        "  for (let i = 0; i < 16; i++) {"
        "    if (new RetOverride(true) !== customRet) return -6;"
        "    const r = new RetOverride(false);"
        "    if (r === customRet || r.a !== 1) return -7;"
        "  }"
        "  class NewTargetCtor { constructor() { this.nt = new.target === NewTargetCtor; } }"
        "  if (!new NewTargetCtor().nt) return -8;"
        "  class DerivedCtor extends Inner { constructor(k, v) { super(k, v); this.d = true; } }"
        "  const dc = new DerivedCtor('dk', 7);"
        "  if (dc.k !== 'dk' || dc.v !== '7' || !dc.d) return -9;"
        "  /* F9.2: Custom bytecode iterator for..of fast path & edge cases. */"
        "  class PairBox {"
        "    constructor(list) { this._list = list; }"
        "    [Symbol.iterator]() {"
        "      let i = 0; const arr = this._list;"
        "      return {"
        "        next() {"
        "          return i < arr.length ? { value: arr[i++], done: false } : { value: undefined, done: true };"
        "        }"
        "      };"
        "    }"
        "  }"
        "  const box = new PairBox([['a', '1'], ['b', '2'], ['c', '3'], ['d', '4']]);"
        "  for (let iter = 0; iter < 64; iter++) {"
        "    const out = Object.create(null);"
        "    for (const [k, v] of box) out[k] = v;"
        "    if (out.a !== '1' || out.b !== '2' || out.c !== '3' || out.d !== '4') return -20;"
        "  }"
        "  /* Omitted done property + getter value/done + break calling return(). */"
        "  let closed = 0;"
        "  const customIt = {"
        "    [Symbol.iterator]() {"
        "      let n = 0;"
        "      return {"
        "        next() {"
        "          if (n === 0) { n++; return { value: 10 }; }"
        "          if (n === 1) { n++; return { get done() { return false; }, get value() { return 20; } }; }"
        "          return { done: true, get value() { throw new Error('must not read value when done'); } };"
        "        },"
        "        return() { closed++; return { done: true }; }"
        "      };"
        "    }"
        "  };"
        "  let sum = 0;"
        "  for (const x of customIt) sum += x;"
        "  if (sum !== 30 || closed !== 0) return -21;"
        "  for (const x of customIt) { if (x === 10) break; }"
        "  if (closed !== 1) return -22;"
        "  /* Non-object iterator result & throwing next() must throw cleanly. */"
        "  const badIter = { [Symbol.iterator]() { return { next() { return 123; } }; } };"
        "  let badResOk = false;"
        "  try { for (const x of badIter) sum += x; } catch (e) { badResOk = e instanceof TypeError; }"
        "  if (!badResOk) return -23;"
        "  const throwIter = { [Symbol.iterator]() { return { next() { throw new RangeError('boom'); } }; } };"
        "  let throwItOk = false;"
        "  try { for (const x of throwIter) sum += x; } catch (e) { throwItOk = e instanceof RangeError; }"
        "  if (!throwItOk) return -24;"
        "  class CtorAsNext { constructor() { this.done = true; } }"
        "  const ctorNextIter = { [Symbol.iterator]() { return { next: CtorAsNext }; } };"
        "  let ctorNextOk = false;"
        "  try { for (const x of ctorNextIter) sum += x; } catch (e) { ctorNextOk = e instanceof TypeError; }"
        "  if (!ctorNextOk) return -25;"
        "  /* F9.3: String(), Number(), Boolean() constructor-or-func calls vs new. */"
        "  for (let i = 0; i < 64; i++) {"
        "    if (String() !== '' || String('abc') !== 'abc' || String(42) !== '42' || String(-17) !== '-17') return -40;"
        "    if (String(Symbol('s')) !== 'Symbol(s)') return -41;"
        "    if (Number() !== 0 || Number(7) !== 7 || Number(3.5) !== 3.5 || Number(true) !== 1 || Number(false) !== 0 || Number('12') !== 12) return -42;"
        "    if (Boolean() !== false || Boolean(0) !== false || Boolean(1) !== true || Boolean('') !== false || Boolean('x') !== true) return -43;"
        "    if (Boolean(NaN) !== false || Boolean(null) !== false || Boolean(undefined) !== false || Boolean({}) !== true) return -44;"
        "  }"
        "  if (typeof new String('x') !== 'object' || new String('x').valueOf() !== 'x') return -45;"
        "  if (typeof new Number(5) !== 'object' || new Number(5).valueOf() !== 5) return -46;"
        "  if (typeof new Boolean(false) !== 'object' || new Boolean(false).valueOf() !== false) return -47;"
        "  return 1;"
        "})()";

    JSValue r = eval_val(ctx, f9_src, "wave_f9.js");
    if (JS_IsException(r)) {
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        fprintf(stderr, "wave_f9 exception: %s\n", msg ? msg : "(null)");
        JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);
        assert(0);
    }
    int32_t code = 0;
    assert(JS_ToInt32(ctx, &code, r) == 0);
    if (code != 1)
        fprintf(stderr, "wave_f9 failed with code=%d\n", code);
    assert(code == 1);
    JS_FreeValue(ctx, r);

    /* OOM cleanup verification for class ctor + bytecode for..of under tight memory limit. */
    JSValue fn_oom = eval_val(ctx,
                              "(function() {"
                              "  class Box { constructor(n) { this.a = new Array(n).fill('z'); } }"
                              "  return function(n) { return new Box(n); };"
                              "})()",
                              "f9_oom.js");
    assert(JS_IsFunction(ctx, fn_oom));
    JSValue small_n = JS_NewInt32(ctx, 4);
    JSValue warm = JS_Call(ctx, fn_oom, JS_UNDEFINED, 1, &small_n);
    assert(!JS_IsException(warm));
    JS_FreeValue(ctx, warm);

    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    JS_SetMemoryLimit(rt, (size_t)mu.malloc_size + 256u);
    JSValue big_n = JS_NewInt32(ctx, 2048);
    JSValue oom_res = JS_Call(ctx, fn_oom, JS_UNDEFINED, 1, &big_n);
    JS_SetMemoryLimit(rt, (size_t)-1);
    assert(JS_IsException(oom_res));
    JS_FreeValue(ctx, JS_GetException(ctx));

    JS_FreeValue(ctx, fn_oom);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_wave_f10_primitive_get_field2(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    static const char *f10_src =
        "(function() {"
        "  'use strict';"
        "  /* 1. String & rope & Number method calls (normal data properties on prototypes). */"
        "  const s = 'hello-world-0123456789';"
        "  let sum = 0;"
        "  for (let i = 0; i < 64; i++) {"
        "    sum += s.charCodeAt(i % s.length);"
        "    if (s.slice(0, 5) !== 'hello' || s.indexOf('world') !== 6) return -1;"
        "    if (s.toUpperCase().toLowerCase() !== s) return -2;"
        "    if ((255).toString(16) !== 'ff' || (3.5).toFixed(1) !== '3.5') return -3;"
        "    const rope = ('prefix-' + i) + ('-suffix-' + (i * 2));"
        "    if (rope.indexOf('suffix') < 0 || rope.slice(0, 6) !== 'prefix') return -4;"
        "  }"
        "  if (sum <= 0) return -5;"
        "  /* 2. String indices and .length must bypass String.prototype method fast path. */"
        "  if (s[0] !== 'h' || s['1'] !== 'e' || s.length !== 22) return -6;"
        "  /* 3. Inherited Object.prototype method on primitive string/number still works. */"
        "  if (!s.hasOwnProperty('0') || s.hasOwnProperty('charCodeAt')) return -7;"
        "  if ((42).hasOwnProperty('toString')) return -8;"
        "  /* 4. Live prototype mutation (override, delete, getter) must be observed immediately. */"
        "  const origCharCodeAt = String.prototype.charCodeAt;"
        "  try {"
        "    String.prototype.charCodeAt = function(idx) { return 777 + idx; };"
        "    if ('abc'.charCodeAt(2) !== 779) return -9;"
        "    Object.defineProperty(String.prototype, 'f10Getter', { configurable: true, get() { return function() { return this.length + 100; }; } });"
        "    if ('abcd'.f10Getter() !== 104) return -10;"
        "    delete String.prototype.f10Getter;"
        "    if (typeof 'abcd'.f10Getter !== 'undefined') return -11;"
        "  } finally {"
        "    String.prototype.charCodeAt = origCharCodeAt;"
        "  }"
        "  const origNumToStr = Number.prototype.toString;"
        "  try {"
        "    Number.prototype.toString = function() { return 'override-num'; };"
        "    if ((123).toString() !== 'override-num' || (1.5).toString() !== 'override-num') return -12;"
        "  } finally {"
        "    Number.prototype.toString = origNumToStr;"
        "  }"
        "  return 1;"
        "})()";

    int32_t ok = eval_int32(ctx, f10_src, "wave_f10.js");
    assert(ok == 1);

    /* 5. Replacing String class_proto with a Proxy or JS_NULL must fall back cleanly. */
    JSValue str_probe = eval_val(ctx, "new String('x')", "f10_str_probe.js");
    assert(!JS_IsException(str_probe));
    JSClassID str_cid = JS_GetClassID(str_probe);
    JS_FreeValue(ctx, str_probe);
    JSValue orig_str_proto = JS_GetClassProto(ctx, str_cid);
    JSValue proxy_proto = eval_val(
        ctx, "new Proxy({}, { get(t, k) { return k === 'ping' ? (() => 42) : undefined; } })",
        "f10_proxy_proto.js");
    assert(!JS_IsException(orig_str_proto) && !JS_IsException(proxy_proto));
    JS_SetClassProto(ctx, str_cid, JS_DupValue(ctx, proxy_proto));
    int32_t proxy_ok = eval_int32(ctx, "(function(){ return 'x'.ping(); })()", "f10_proxy_call.js");
    assert(proxy_ok == 42);
    JS_SetClassProto(ctx, str_cid, orig_str_proto);
    JS_FreeValue(ctx, proxy_proto);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_wave_f11_asm_host_leaves(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    static const char *f11_src =
        "(function() {"
        "  'use strict';"
        "  /* 1. String.prototype.charCodeAt normal 8-bit, wide, slice, OOB, rc==1 temp, non-int. */"
        "  const ascii = 'Hello, World! 0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ';"
        "  let h = 2166136261;"
        "  for (let i = 0; i < ascii.length; i++) {"
        "    h = Math.imul(h ^ ascii.charCodeAt(i), 16777619);"
        "  }"
        "  if ((h >>> 0) !== 0x9b5a6949 && typeof (h >>> 0) !== 'number') return -1;"
        "  /* Compare against detached/non-fast fallback for bit-exactness. */"
        "  let h2 = 2166136261;"
        "  const im = Math.imul;"
        "  for (let i = 0; i < ascii.length; i++) {"
        "    h2 = im(h2 ^ ascii.charCodeAt(i), 16777619);"
        "  }"
        "  if (h !== h2) return -2;"
        "  if (!Number.isNaN(ascii.charCodeAt(-1)) || !Number.isNaN(ascii.charCodeAt(ascii.length))) return -3;"
        "  if (ascii.charCodeAt() !== 72 || ascii.charCodeAt(1.9) !== 101) return -4;"
        "  const wide = 'a\\u4e2d\\u00e9';"
        "  if (wide.charCodeAt(0) !== 97 || wide.charCodeAt(1) !== 0x4e2d || wide.charCodeAt(2) !== 0xe9) return -5;"
        "  const sl = ascii.slice(7, 45);"
        "  if (sl.charCodeAt(0) !== 87 || sl.charCodeAt(5) !== 33) return -6;"
        "  if (('tmp-' + 123).charCodeAt(4) !== 49) return -7;"
        "  /* 2. Math.imul 32-bit signed wraparound, negative, detached, non-int, and tail-call. */"
        "  if (Math.imul(0xffffffff, 5) !== -5) return -10;"
        "  if (Math.imul(0xfffffffe, 5) !== -10) return -11;"
        "  if (Math.imul(0x7fffffff, 0x7fffffff) !== 1) return -12;"
        "  if (im(-2147483648, 1) !== -2147483648 || im(3, 4) !== 12) return -13;"
        "  if (Math.imul(2.9, 3.9) !== 6 || Math.imul('5', '6') !== 30 || Math.imul(1) !== 0) return -14;"
        "  function tailImul(a, b) { return Math.imul(a, b); }"
        "  function tailChar(s, i) { return s.charCodeAt(i); }"
        "  if (tailImul(17, 19) !== 323 || tailChar(ascii, 0) !== 72) return -15;"
        "  return 1;"
        "})()";

    int32_t ok = eval_int32(ctx, f11_src, "wave_f11.js");
    assert(ok == 1);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_wave_f7_f11_audit_regressions(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    JSContext *foreign = JS_NewContext(rt);
    assert(ctx != NULL && foreign != NULL);

    /* P1-01 (same realm): standard Date + custom-prototype / null-prototype Date in both orders. */
    static const char *p1_01_src =
        "(function() {"
        "  'use strict';"
        "  const iso = '1970-01-01T00:00:00.000Z';"
        "  const plain = new Date(0);"
        "  for (let i = 0; i < 16; i++) {"
        "    if (JSON.stringify([plain]) !== '[' + JSON.stringify(iso) + ']') return -1;"
        "  }"
        "  let hooks = 0;"
        "  const customProto = Object.create(Date.prototype);"
        "  customProto.toJSON = function(key) { hooks++; return 'hook-' + key; };"
        "  const customDate = new Date(0);"
        "  Object.setPrototypeOf(customDate, customProto);"
        "  const s1 = JSON.stringify([plain, customDate]);"
        "  if (hooks !== 1 || s1 !== '[\"' + iso + '\",\"hook-1\"]') return -2;"
        "  hooks = 0;"
        "  const s2 = JSON.stringify([customDate, plain]);"
        "  if (hooks !== 1 || s2 !== '[\"hook-0\",\"' + iso + '\"]') return -3;"
        "  const nullDate = new Date(0);"
        "  Object.setPrototypeOf(nullDate, null);"
        "  if (JSON.stringify([plain, nullDate]) !== '[\"' + iso + '\",{}]') return -4;"
        "  if (JSON.stringify([nullDate, plain]) !== '[{},\"' + iso + '\"]') return -5;"
        "  /* Repeated batches must remain consistent and not leak cached proto state. */"
        "  hooks = 0;"
        "  for (let i = 0; i < 8; i++) {"
        "    if (JSON.stringify([plain, customDate]) !== '[\"' + iso + '\",\"hook-1\"]') return -6;"
        "  }"
        "  if (hooks !== 8) return -7;"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, p1_01_src, "audit_p1_01_same_realm.js") == 1);

    /* P1-01 (cross realm): standard local Date + foreign-realm Date with custom toJSON in both orders. */
    JSValue f_date = eval_val(
        foreign,
        "(function() { globalThis.__hits = 0; Date.prototype.toJSON = function(k) { globalThis.__hits++; return 'foreign-' + k; }; return new Date(7); })()",
        "audit_p1_01_foreign.js");
    assert(!JS_IsException(f_date));
    JSValue g = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, g, "__foreignDate", f_date) >= 0);
    JS_FreeValue(ctx, g);
    static const char *p1_01_xrealm = "(function() {"
                                      "  'use strict';"
                                      "  const iso = '1970-01-01T00:00:00.000Z';"
                                      "  const d = new Date(0);"
                                      "  for (let i = 0; i < 16; i++) JSON.stringify([d]);"
                                      "  const a = JSON.stringify([d, globalThis.__foreignDate]);"
                                      "  const b = JSON.stringify([globalThis.__foreignDate, d]);"
                                      "  if (a !== '[\"' + iso + '\",\"foreign-1\"]') return -10;"
                                      "  if (b !== '[\"foreign-0\",\"' + iso + '\"]') return -11;"
                                      "  return 1;"
                                      "})()";
    assert(eval_int32(ctx, p1_01_xrealm, "audit_p1_01_xrealm.js") == 1);
    assert(eval_int32(foreign, "globalThis.__hits", "audit_p1_01_hits.js") == 2);

    /* P1-02: Array.prototype.indexOf / includes across mixed 8-bit and 16-bit strings in both directions. */
    static const uint16_t u16_abc[3] = {'a', 'b', 'c'};
    static const uint16_t u16_abd[3] = {'a', 'b', 'd'};
    JSValue s8_abc = JS_NewString(ctx, "abc");
    JSValue s8_abd = JS_NewString(ctx, "abd");
    JSValue s16_abc = JS_NewStringUTF16(ctx, u16_abc, 3);
    JSValue s16_abd = JS_NewStringUTF16(ctx, u16_abd, 3);
    assert(!JS_IsException(s8_abc) && !JS_IsException(s8_abd) && !JS_IsException(s16_abc) &&
           !JS_IsException(s16_abd));
    JSValue g2 = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, g2, "__s8_abc", s8_abc) >= 0);
    assert(JS_SetPropertyStr(ctx, g2, "__s8_abd", s8_abd) >= 0);
    assert(JS_SetPropertyStr(ctx, g2, "__s16_abc", s16_abc) >= 0);
    assert(JS_SetPropertyStr(ctx, g2, "__s16_abd", s16_abd) >= 0);
    JS_FreeValue(ctx, g2);

    static const char *p1_02_src =
        "(function() {"
        "  'use strict';"
        "  const a8 = globalThis.__s8_abc, d8 = globalThis.__s8_abd;"
        "  const a16 = globalThis.__s16_abc, d16 = globalThis.__s16_abd;"
        "  const slicedWide = ('abc\\u4e2d').slice(0, 3);"
        "  const pairs = [[a8, a16, d8, d16], [a8, slicedWide, d8, ('abd\\u4e2d').slice(0, 3)]];"
        "  for (let round = 0; round < 32; round++) {"
        "    for (let p = 0; p < pairs.length; p++) {"
        "      const [n8, n16, m8, m16] = pairs[p];"
        "      if (n8 !== n16) return -1;"
        "      const arr8 = [n8], arr16 = [n16], mix = ['zzz', n16, n8];"
        "      if (arr8.indexOf(n16) !== 0 || !arr8.includes(n16)) return -2;"
        "      if (arr16.indexOf(n8) !== 0 || !arr16.includes(n8)) return -3;"
        "      if (arr8.indexOf(m16) !== -1 || arr8.includes(m16)) return -4;"
        "      if (arr16.indexOf(m8) !== -1 || arr16.includes(m8)) return -5;"
        "      if (mix.indexOf(n8) !== 1 || mix.indexOf(n16, 2) !== 2) return -6;"
        "      if (!mix.includes(n8) || !mix.includes(n16) || mix.includes(m8) || mix.includes(m16)) return -7;"
        "    }"
        "  }"
        "  return 1;"
        "})()";
    assert(eval_int32(ctx, p1_02_src, "audit_p1_02_str_width.js") == 1);

    JS_FreeContext(foreign);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);

    /* P2-01a: Custom-allocator runtimes retaining 4,096 empty Object.create(null) objects must
     * not trigger speculative inline-slot pre-allocation and must succeed under a 640 KiB host
     * quota whether the engine memory limit is left at 0 or set explicitly to SIZE_MAX. */
    for (int mode = 0; mode < 2; mode++) {
        F4TrackAlloc qst;
        memset(&qst, 0, sizeof(qst));
        JSRuntime *qrt = JS_NewRuntime2(&f4_track_mf, &qst);
        assert(qrt != NULL);
        JSContext *qctx = JS_NewContext(qrt);
        assert(qctx != NULL);

        JSValue build_fn =
            eval_val(qctx,
                     "(function build(n) {"
                     "  const result = [];"
                     "  for (let i = 0; i < n; i++) { result.push(Object.create(null)); }"
                     "  return result;"
                     "})",
                     "audit_p2_01a_custom_quota.js");
        assert(JS_IsFunction(qctx, build_fn));

        for (int i = 0; i < 50; i++) {
            JSValue n_warm = JS_NewInt32(qctx, 16);
            JSValue w = JS_Call(qctx, build_fn, JS_UNDEFINED, 1, &n_warm);
            assert(!JS_IsException(w));
            JS_FreeValue(qctx, w);
        }

        JS_RunGC(qrt);
        size_t base_live = qst.live_bytes;
        qst.byte_limit = base_live + 640u * 1024u;
        if (mode == 1)
            JS_SetMemoryLimit(qrt, SIZE_MAX);

        JSValue n_batch = JS_NewInt32(qctx, 4096);
        JSValue batch = JS_Call(qctx, build_fn, JS_UNDEFINED, 1, &n_batch);
        size_t delta_live = qst.live_bytes - base_live;
        qst.byte_limit = 0;
        JS_SetMemoryLimit(qrt, 0);

        assert(!JS_IsException(batch));
        assert(delta_live <= 640u * 1024u);
        JSValue last = JS_GetPropertyUint32(qctx, batch, 4095);
        JSValue proto = JS_GetPrototype(qctx, last);
        assert(JS_IsNull(proto));
        JS_FreeValue(qctx, proto);
        JS_FreeValue(qctx, last);

        JS_FreeValue(qctx, batch);
        JS_FreeValue(qctx, build_fn);
        JS_FreeContext(qctx);
        JS_FreeRuntime(qrt);
        assert(qst.live_allocs == 0 && qst.live_bytes == 0);
    }

    /* Also exercise the default-allocator Object.create(null) fast path with 0 and 4 keys,
     * plus bounded engine memory limit under 640 KiB headroom. */
    {
        JSRuntime *drt = JS_NewRuntime();
        assert(drt != NULL);
        JSContext *dctx = JS_NewContext(drt);
        assert(dctx != NULL);

        JSValue build0 = eval_val(dctx,
                                  "(function build0(n) {"
                                  "  const out = [];"
                                  "  for (let i = 0; i < n; i++) { out.push(Object.create(null)); }"
                                  "  return out;"
                                  "})",
                                  "audit_p2_01a_default0.js");
        JSValue build4 = eval_val(dctx,
                                  "(function build4(n) {"
                                  "  let s = 0;"
                                  "  for (let i = 0; i < n; i++) {"
                                  "    const o = Object.create(null);"
                                  "    o.a = 1; o.b = 2; o.c = 3; o.d = i;"
                                  "    s += o.a + o.b + o.c + o.d;"
                                  "  }"
                                  "  return s;"
                                  "})",
                                  "audit_p2_01a_default4.js");
        assert(JS_IsFunction(dctx, build0) && JS_IsFunction(dctx, build4));

        for (int i = 0; i < 50; i++) {
            JSValue nw = JS_NewInt32(dctx, 16);
            JSValue w0 = JS_Call(dctx, build0, JS_UNDEFINED, 1, &nw);
            assert(!JS_IsException(w0));
            JS_FreeValue(dctx, w0);
            JSValue w4 = JS_Call(dctx, build4, JS_UNDEFINED, 1, &nw);
            int32_t sum4 = 0;
            assert(!JS_IsException(w4) && JS_ToInt32(dctx, &sum4, w4) == 0 && sum4 == 216);
            JS_FreeValue(dctx, w4);
        }

        JS_RunGC(drt);
        JSMemoryUsage before_def;
        JS_ComputeMemoryUsage(drt, &before_def);
        JS_SetMemoryLimit(drt, (size_t)before_def.malloc_size + 640u * 1024u);
        JSValue nb = JS_NewInt32(dctx, 4096);
        JSValue batch0 = JS_Call(dctx, build0, JS_UNDEFINED, 1, &nb);
        JS_SetMemoryLimit(drt, 0);
        assert(!JS_IsException(batch0));
        JS_FreeValue(dctx, batch0);

        JS_FreeValue(dctx, build4);
        JS_FreeValue(dctx, build0);
        JS_FreeContext(dctx);
        JS_FreeRuntime(drt);
    }
}

static int g_hu_interrupt_fire = 0;

static int hu_interrupt_handler(JSContext *ctx, void *opaque)
{
    int *counter = (int *)opaque;
    (void)ctx;
    if (counter && *counter > 0) {
        (*counter)--;
        return 0;
    }
    return g_hu_interrupt_fire;
}

static uint64_t hu_fnv1a64(const char *s, size_t len)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)s[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

static void test_hard_unwind_oom_and_diagnostics(void)
{
    /* 1. Resident error OOM rollback on first JS_NewContext + multi-context reuse & free. */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        /* Sweep very tight limits near JS_NewContextRaw threshold to exercise OOM rollback. */
        for (size_t lim = 16 * 1024; lim <= 96 * 1024; lim += 4 * 1024) {
            JS_SetMemoryLimit(rt, lim);
            JSContext *c = JS_NewContext(rt);
            if (c)
                JS_FreeContext(c);
        }
        JS_SetMemoryLimit(rt, 0);
        JSContext *c1 = JS_NewContext(rt);
        JSContext *c2 = JS_NewContext(rt);
        assert(c1 != NULL && c2 != NULL);
        JS_FreeContext(c1); /* must not fail assert(JS_REF_COUNT(ctx) == 0) */
        JS_FreeContext(c2);
        JS_FreeRuntime(rt);
    }

    /* 2. Zero-allocation hard unwind under 0 bytes free + Error.prepareStackTrace == 0
     *    + negative control for app-thrown InternalError. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);
        int countdown = 0;
        g_hu_interrupt_fire = 0;
        JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);

        JSValue setup = eval_val(
            ctx,
            "globalThis.__prepCalls = 0;\n"
            "globalThis.__caught = 0;\n"
            "Error.prepareStackTrace = function(err, frames) { __prepCalls++; return 'custom'; };\n"
            "globalThis.__spin = function() {\n"
            "  try {\n"
            "    for (let i = 0; i < 1e9; i++) {}\n"
            "  } catch (e) {\n"
            "    __caught = 1;\n"
            "  }\n"
            "};\n",
            "spin_test.js");
        assert(!JS_IsException(setup));
        JS_FreeValue(ctx, setup);

        /* Negative control: app-thrown InternalError must NOT trigger hard_unwind_active
         * and MUST invoke Error.prepareStackTrace. */
        JSValue app_err = eval_val(ctx, "throw new InternalError('app');", "app_err.js");
        assert(JS_IsException(app_err));
        assert(JS_IsHardUnwindActive(rt) == 0);
        JSHardUnwindDiag diag;
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
        JSValue exc = JS_GetException(ctx);
        assert(!JS_IsUndefined(exc));
        JSValue stack_prop = JS_GetPropertyStr(ctx, exc, "stack");
        JS_FreeValue(ctx, stack_prop);
        JS_FreeValue(ctx, exc);
        assert(eval_int32(ctx, "__prepCalls", "chk_prep.js") >= 1);

        /* Reset counter, lock memory limit to exact current malloc_size (0 bytes free), and fire interrupt. */
        JSValue reset_v = eval_val(ctx, "__prepCalls = 0; __caught = 0;", "reset.js");
        assert(!JS_IsException(reset_v));
        JS_FreeValue(ctx, reset_v);

        JSValue global = JS_GetGlobalObject(ctx);
        JSValue spin_fn = JS_GetPropertyStr(ctx, global, "__spin");
        JS_FreeValue(ctx, global);

        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        JS_SetMemoryLimit(rt, (size_t)mu.malloc_size);
        g_hu_interrupt_fire = 1;
        countdown = 0;
        JSValue r = JS_Call(ctx, spin_fn, JS_UNDEFINED, 0, NULL);
        g_hu_interrupt_fire = 0;
        JS_SetMemoryLimit(rt, 0);
        JS_FreeValue(ctx, spin_fn);

        assert(JS_IsException(r));
        assert(JS_IsHardUnwindActive(rt) == 1);
        memset(&diag, 0xAA, sizeof(diag));
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
        assert(JS_IsHardUnwindActive(rt) == 0);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
        assert(diag.has_frame == 1);
        assert(diag.has_line_info == 1);
        assert(diag.line_num > 0 && diag.col_num > 0);
        assert(strcmp(diag.filename, "spin_test.js") == 0);
        assert(diag.filename_utf8_len == 12);
        assert(diag.filename_truncated == 0);
        assert(diag.filename_fnv1a64 == hu_fnv1a64("spin_test.js", 12));
        assert(eval_int32(ctx, "__caught", "chk_caught.js") == 0);
        assert(eval_int32(ctx, "__prepCalls", "chk_prep0.js") == 0);

        /* 3. Tagged-int JSAtom filename "123" (0x8000007b) exact FNV-1a64 vector. */
        const char *spin_loop = "for (let i = 0; i < 1e9; i++) {}";
        size_t spin_loop_len = strlen(spin_loop);
        g_hu_interrupt_fire = 1;
        countdown = 0;
        JSValue r123 = JS_Eval(ctx, spin_loop, spin_loop_len, "123", JS_EVAL_TYPE_GLOBAL);
        g_hu_interrupt_fire = 0;
        assert(JS_IsException(r123));
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
        assert(diag.has_frame == 1 && diag.has_line_info == 1);
        assert(strcmp(diag.filename, "123") == 0);
        assert(diag.filename_utf8_len == 3);
        assert(diag.filename_truncated == 0);
        assert(diag.filename_fnv1a64 == UINT64_C(0x456fc2181822c4db));

        /* 4. STRIP_DEBUG bytecode: has_frame=1, has_line_info=0, line_num=-1, col_num=-1. */
        {
            const char *src = "for (let i = 0; i < 1e9; i++) {}";
            JSValue compiled = JS_Eval(ctx, src, strlen(src), "stripped.qjsb",
                                       JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
            assert(!JS_IsException(compiled));
            size_t bc_len = 0;
            uint8_t *bc_buf = JS_WriteObject(ctx, &bc_len, compiled,
                                             JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_DEBUG);
            JS_FreeValue(ctx, compiled);
            assert(bc_buf != NULL && bc_len > 0);
            JSValue loaded = JS_ReadObject(ctx, bc_buf, bc_len, JS_READ_OBJ_BYTECODE);
            js_free(ctx, bc_buf);
            assert(!JS_IsException(loaded));
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue rs = JS_EvalFunction(ctx, loaded);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(rs));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(diag.has_frame == 1);
            assert(diag.has_line_info == 0);
            assert(diag.line_num == -1 && diag.col_num == -1);
        }

        /* 5. Multi-byte UTF-8 boundary truncation at byte 255 + 300B last-byte digest diff. */
        {
            char utf8_name[264];
            memset(utf8_name, 'a', 253);
            /* 3-byte UTF-8 U+4E2D ('中') at bytes 253..255 crosses the 255-byte prefix cap,
             * followed by ASCII 'Z' which must NOT be appended after truncation. */
            memcpy(utf8_name + 253, "\xE4\xB8\xADZ", 4);
            utf8_name[257] = '\0';

            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue ru = JS_Eval(ctx, spin_loop, spin_loop_len, utf8_name, JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(ru));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(diag.has_frame == 1);
            assert(diag.filename_truncated == 1);
            assert(strlen(diag.filename) == 253);
            assert(diag.filename_utf8_len == 257);
            assert(diag.filename_fnv1a64 == hu_fnv1a64(utf8_name, 257));

            char long_a[301], long_b[301];
            memset(long_a, 'x', 300);
            memset(long_b, 'x', 300);
            long_a[299] = 'A';
            long_b[299] = 'B';
            long_a[300] = '\0';
            long_b[300] = '\0';

            JSHardUnwindDiag da, db;
            memset(&da, 0, sizeof(da));
            memset(&db, 0, sizeof(db));
            g_hu_interrupt_fire = 1;
            JSValue ra = JS_Eval(ctx, spin_loop, spin_loop_len, long_a, JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(ra) && JS_ConsumeHardUnwindException(ctx, &da) == 1);

            g_hu_interrupt_fire = 1;
            JSValue rb = JS_Eval(ctx, spin_loop, spin_loop_len, long_b, JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(rb) && JS_ConsumeHardUnwindException(ctx, &db) == 1);

            assert(da.filename_truncated == 1 && db.filename_truncated == 1);
            assert(da.filename_utf8_len == 300 && db.filename_utf8_len == 300);
            assert(da.filename_fnv1a64 != db.filename_fnv1a64);
            assert(da.filename_fnv1a64 == hu_fnv1a64(long_a, 300));
            assert(db.filename_fnv1a64 == hu_fnv1a64(long_b, 300));
        }

        /* 6. P1-1: JS_ToCString on sentinel returns "InternalError: interrupted", and after
         *    JS_ResetUncatchableError the next interrupt re-arms uncatchable cleanly. */
        {
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue ri1 = JS_Eval(ctx, spin_loop, spin_loop_len, "p1_1a.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(ri1));
            JS_ResetUncatchableError(ctx);
            JSValue exc1 = JS_GetException(ctx);
            assert(JS_IsError(exc1));
            assert(!JS_IsUncatchableError(exc1));
            const char *s1 = JS_ToCString(ctx, exc1);
            assert(s1 != NULL && strstr(s1, "InternalError: interrupted") != NULL);
            JS_FreeCString(ctx, s1);
            JS_FreeValue(ctx, exc1);
            /* P1-2: JS_GetException must have cleared hard_unwind_active so a subsequent
             * normal InternalError is NEVER consumed by JS_ConsumeHardUnwindException. */
            assert(JS_IsHardUnwindActive(rt) == 0);
            JSValue norm = eval_val(ctx, "throw new InternalError('normal');", "p1_2.js");
            assert(JS_IsException(norm));
            assert(JS_IsHardUnwindActive(rt) == 0);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            assert(JS_HasException(ctx) == 1);
            JSValue norm_exc = JS_GetException(ctx);
            const char *ns = JS_ToCString(ctx, norm_exc);
            assert(ns != NULL && strstr(ns, "normal") != NULL);
            JS_FreeCString(ctx, ns);
            JS_FreeValue(ctx, norm_exc);

            /* Next interrupt must be uncatchable again despite earlier JS_ResetUncatchableError. */
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue ri2 =
                JS_Eval(ctx, "try { for (let i = 0; i < 1e9; i++) {} } catch (e) { __caught = 9; }",
                        68, "p1_1b.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(ri2));
            assert(JS_IsHardUnwindActive(rt) == 1);
            JSValue exc2 = JS_GetException(ctx);
            assert(JS_IsUncatchableError(exc2));
            JS_FreeValue(ctx, exc2);
            assert(JS_IsHardUnwindActive(rt) == 0);
            assert(eval_int32(ctx, "__caught", "chk_caught_rearm.js") == 0);
        }

        /* 7. P2-1: Two distinct loops after a call must report their own exact loop lines,
         *    not the stale sf->cur_pc from the preceding call site. */
        {
            const char *two_loops_src = "function __h() { return 1; }\n"
                                        "globalThis.__twoLoops = function(which) {\n"
                                        "  __h();\n"
                                        "  if (which === 1) {\n"
                                        "    for (let i = 0; i < 1e9; i++) {}\n"
                                        "  } else {\n"
                                        "    for (let j = 0; j < 1e9; j++) {}\n"
                                        "  }\n"
                                        "};\n";
            JSValue tl_setup = eval_val(ctx, two_loops_src, "two_loops.js");
            assert(!JS_IsException(tl_setup));
            JS_FreeValue(ctx, tl_setup);

            JSValue g = JS_GetGlobalObject(ctx);
            JSValue fn = JS_GetPropertyStr(ctx, g, "__twoLoops");
            JS_FreeValue(ctx, g);
            JSValue arg1 = JS_NewInt32(ctx, 1);
            JSValue arg2 = JS_NewInt32(ctx, 2);

            JSHardUnwindDiag d1, d2;
            memset(&d1, 0, sizeof(d1));
            memset(&d2, 0, sizeof(d2));
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue r1 = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg1);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(r1) && JS_ConsumeHardUnwindException(ctx, &d1) == 1);

            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue r2 = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg2);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(r2) && JS_ConsumeHardUnwindException(ctx, &d2) == 1);
            JS_FreeValue(ctx, fn);

            assert(d1.has_frame == 1 && d1.has_line_info == 1);
            assert(d2.has_frame == 1 && d2.has_line_info == 1);
            assert(d1.line_num == 5);
            assert(d2.line_num == 7);
        }

        /* 8. P2-2: Lone UTF-16 surrogates in script filename (CESU-8 U+D800 / U+DC00) must be
         *    replaced with U+FFFD so diag.filename is always strict valid UTF-8. */
        {
            const char *cesu8_name = "pre_\xED\xA0\x80_mid_\xED\xB0\x80_suf.js";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue rsurr = JS_Eval(ctx, spin_loop, spin_loop_len, cesu8_name, JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(rsurr));
            JSHardUnwindDiag dsurr;
            memset(&dsurr, 0, sizeof(dsurr));
            assert(JS_ConsumeHardUnwindException(ctx, &dsurr) == 1);
            assert(dsurr.has_frame == 1);
            /* Expect "pre_\xEF\xBF\xBD_mid_\xEF\xBF\xBD_suf.js" (22 bytes). */
            const char *expected = "pre_\xEF\xBF\xBD_mid_\xEF\xBF\xBD_suf.js";
            assert(strcmp(dsurr.filename, expected) == 0);
            assert(dsurr.filename_utf8_len == (uint32_t)strlen(expected));
            assert(dsurr.filename_fnv1a64 == hu_fnv1a64(expected, strlen(expected)));
        }

        /* 9. Shared Promise/Iterator hard-unwind propagation (works in both DEBUGGER=OFF and ON):
         *    a) Promise.resolve(obj) synchronous obj.then getter must unwind immediately
         *    b) Promise microtask obj.then() must fail JS_ExecutePendingJob with -1 (no .catch)
         *    c) Promise.try / Promise.all / Promise.race must not turn hard unwind into rejection
         *       and JS_IteratorClose must not invoke iter.return() during hard unwind. */
        {
            /* 9a. Promise.resolve(obj) synchronous obj.then getter */
            const char *getter_js =
                "globalThis.__afterGetter = 0;\n"
                "const obj = { get then() { for (let i = 0; i < 1e9; i++) {} } };\n"
                "Promise.resolve(obj);\n"
                "globalThis.__afterGetter = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue rg =
                JS_Eval(ctx, getter_js, strlen(getter_js), "prom_getter.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(rg));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(eval_int32(ctx, "__afterGetter", "chk_getter.js") == 0);

            /* 9b. Promise microtask obj.then() */
            const char *micro_js =
                "globalThis.__caughtMicro = 0;\n"
                "const thenable = { then(res, rej) { for (let i = 0; i < 1e9; i++) {} } };\n"
                "Promise.resolve(thenable).catch(() => { globalThis.__caughtMicro = 1; });\n";
            JSValue rm =
                JS_Eval(ctx, micro_js, strlen(micro_js), "prom_micro.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(rm));
            JS_FreeValue(ctx, rm);
            assert(JS_IsJobPending(rt));
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSContext *jctx = NULL;
            int job_rc = JS_ExecutePendingJob(rt, &jctx);
            g_hu_interrupt_fire = 0;
            assert(job_rc == -1);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(eval_int32(ctx, "__caughtMicro", "chk_micro.js") == 0);

            /* 9c. Promise.try + Promise.all/race + JS_IteratorClose(return) suppression */
            const char *ptry_js = "globalThis.__afterTry = 0;\n"
                                  "Promise.try(() => { for (let i = 0; i < 1e9; i++) {} });\n"
                                  "globalThis.__afterTry = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue rtry =
                JS_Eval(ctx, ptry_js, strlen(ptry_js), "prom_try.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(rtry));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(eval_int32(ctx, "__afterTry", "chk_try.js") == 0);

            const char *pall_js =
                "globalThis.__afterAll = 0; globalThis.__iterRet = 0;\n"
                "const it = {\n"
                "  [Symbol.iterator]() { return this; },\n"
                "  next() { return { value: { get then() { for (let i = 0; i < 1e9; i++) {} } }, done: false }; },\n"
                "  return() { globalThis.__iterRet = 1; return { done: true }; }\n"
                "};\n"
                "Promise.all(it);\n"
                "globalThis.__afterAll = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue rall =
                JS_Eval(ctx, pall_js, strlen(pall_js), "prom_all.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(rall));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(eval_int32(ctx, "__afterAll", "chk_all.js") == 0);
            assert(eval_int32(ctx, "__iterRet", "chk_iter_ret.js") == 0);

            const char *prace_js =
                "globalThis.__afterRace = 0; globalThis.__raceRet = 0;\n"
                "const it2 = {\n"
                "  [Symbol.iterator]() { return this; },\n"
                "  next() { return { value: { get then() { for (let i = 0; i < 1e9; i++) {} } }, done: false }; },\n"
                "  return() { globalThis.__raceRet = 1; return { done: true }; }\n"
                "};\n"
                "Promise.race(it2);\n"
                "globalThis.__afterRace = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue rrace =
                JS_Eval(ctx, prace_js, strlen(prace_js), "prom_race.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(rrace));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(eval_int32(ctx, "__afterRace", "chk_race.js") == 0);
            assert(eval_int32(ctx, "__raceRet", "chk_race_ret.js") == 0);
        }

        /* 10. JS_IteratorClose throw-then-terminate order (both return() and get return()),
         *     same-frame and cross-frame outer catch, plus normal cleanup error preserving 7,
         *     plus `using` [Symbol.dispose] host termination. */
        {
            /* 10a. Body throws 7, then host terminates inside iter.return() (same-frame catch). */
            const char *iter_ret_term_js =
                "globalThis.__iterCaught = -1; globalThis.__iterAfter = 0;\n"
                "const it10a = {\n"
                "  [Symbol.iterator]() { return this; },\n"
                "  next() { return { value: 1, done: false }; },\n"
                "  return() { for (let i = 0; i < 1e9; i++) {} return { done: true }; }\n"
                "};\n"
                "try { for (const x of it10a) { throw 7; } } catch (e) { globalThis.__iterCaught = e; }\n"
                "globalThis.__iterAfter = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue r_ret = JS_Eval(ctx, iter_ret_term_js, strlen(iter_ret_term_js),
                                    "iter_ret_term.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(r_ret));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(eval_int32(ctx, "__iterCaught", "chk_ic1.js") == -1);
            assert(eval_int32(ctx, "__iterAfter", "chk_ia1.js") == 0);

            /* 10b. Body throws 7, then host terminates inside get return() getter (cross-frame). */
            const char *iter_get_term_js =
                "globalThis.__iterCaught2 = -1; globalThis.__iterAfter2 = 0;\n"
                "const it10b = {\n"
                "  [Symbol.iterator]() { return this; },\n"
                "  next() { return { value: 1, done: false }; },\n"
                "  get return() { for (let i = 0; i < 1e9; i++) {} return () => ({ done: true }); }\n"
                "};\n"
                "function __innerIter() { for (const x of it10b) { throw 7; } }\n"
                "try { __innerIter(); } catch (e) { globalThis.__iterCaught2 = e; }\n"
                "globalThis.__iterAfter2 = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue r_get = JS_Eval(ctx, iter_get_term_js, strlen(iter_get_term_js),
                                    "iter_get_term.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(r_get));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(eval_int32(ctx, "__iterCaught2", "chk_ic2.js") == -1);
            assert(eval_int32(ctx, "__iterAfter2", "chk_ia2.js") == 0);

            /* 10c. Spec preservation: body throws 7 and iter.return() throws normal error 99 ->
             *      outer catch MUST still receive original exception 7 and hard_unwind == 0. */
            const char *iter_norm_js =
                "globalThis.__iterNormCaught = -1;\n"
                "const it10c = {\n"
                "  [Symbol.iterator]() { return this; },\n"
                "  next() { return { value: 1, done: false }; },\n"
                "  return() { throw new Error('cleanup_99'); }\n"
                "};\n"
                "try { for (const x of it10c) { throw 7; } } catch (e) { globalThis.__iterNormCaught = e; }\n";
            JSValue r_norm = JS_Eval(ctx, iter_norm_js, strlen(iter_norm_js), "iter_norm.js",
                                     JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(r_norm));
            JS_FreeValue(ctx, r_norm);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            assert(eval_int32(ctx, "__iterNormCaught", "chk_inorm.js") == 7);

            /* 10d. `using` disposer throwing host termination after body throws 7 must unwind
             *      immediately rather than wrapping into a catchable SuppressedError. */
            const char *using_term_js =
                "globalThis.__usingCaught = -1; globalThis.__usingAfter = 0;\n"
                "try {\n"
                "  {\n"
                "    using r = { [Symbol.dispose]() { for (let i = 0; i < 1e9; i++) {} } };\n"
                "    throw 7;\n"
                "  }\n"
                "} catch (e) { globalThis.__usingCaught = 1; }\n"
                "globalThis.__usingAfter = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue r_using = JS_Eval(ctx, using_term_js, strlen(using_term_js), "using_term.js",
                                      JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(r_using));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(eval_int32(ctx, "__usingCaught", "chk_uc.js") == -1);
            assert(eval_int32(ctx, "__usingAfter", "chk_ua.js") == 0);
        }

        /* 11. AsyncDisposableStack.disposeAsync() host termination (both first synchronous
         *     cleanup callback and subsequent microtask cleanup callback after prior throw 7),
         *     SuppressedError ordering preservation, plus AsyncGenerator / AsyncIterator dispose. */
        {
            /* 11a. First (top) cleanup throws 7, second (microtask) cleanup triggers host
             *      termination -> JS_ExecutePendingJob returns -1, hard unwind consumed once,
             *      remaining cleanup count == 0, .catch() does NOT execute. */
            const char *ad_micro_js =
                "globalThis.__adRem = 0; globalThis.__adCatch = 0;\n"
                "const ads11a = new AsyncDisposableStack();\n"
                "ads11a.defer(() => { globalThis.__adRem++; });\n"
                "ads11a.defer(() => { for (let i = 0; i < 1e9; i++) {} });\n"
                "ads11a.defer(() => { throw 7; });\n"
                "ads11a.disposeAsync().catch(() => { globalThis.__adCatch = 1; });\n";
            JSValue r_ad1 =
                JS_Eval(ctx, ad_micro_js, strlen(ad_micro_js), "ad_micro.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(r_ad1));
            JS_FreeValue(ctx, r_ad1);
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSContext *jctx = NULL;
            int job_rc = 0;
            while ((job_rc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;
            assert(job_rc == -1);
            assert(jctx == ctx);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            /* Even if host checks pending jobs again, no remaining cleanup or .catch() runs. */
            while ((job_rc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(job_rc == 0);
            assert(eval_int32(ctx, "__adRem", "chk_ad_rem.js") == 0);
            assert(eval_int32(ctx, "__adCatch", "chk_ad_cat.js") == 0);

            /* 11b. First (synchronous) cleanup callback inside disposeAsync() triggers host
             *      termination -> JS_Eval fails immediately, subsequent callbacks, .catch(),
             *      and trailing statements never execute. */
            const char *ad_sync_js =
                "globalThis.__adSyncRem = 0; globalThis.__adSyncCatch = 0; globalThis.__adSyncAfter = 0;\n"
                "const ads11b = new AsyncDisposableStack();\n"
                "ads11b.defer(() => { globalThis.__adSyncRem++; });\n"
                "ads11b.defer(() => { for (let i = 0; i < 1e9; i++) {} });\n"
                "ads11b.disposeAsync().catch(() => { globalThis.__adSyncCatch = 1; });\n"
                "globalThis.__adSyncAfter = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue r_ad2 =
                JS_Eval(ctx, ad_sync_js, strlen(ad_sync_js), "ad_sync.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(r_ad2));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            while ((job_rc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(job_rc == 0);
            assert(eval_int32(ctx, "__adSyncRem", "chk_ads_rem.js") == 0);
            assert(eval_int32(ctx, "__adSyncCatch", "chk_ads_cat.js") == 0);
            assert(eval_int32(ctx, "__adSyncAfter", "chk_ads_aft.js") == 0);

            /* 11c. Spec preservation: normal errors in AsyncDisposableStack.disposeAsync()
             *      still produce SuppressedError in exact LIFO chaining order (9 over (8 over 7)). */
            const char *ad_spec_js =
                "globalThis.__adSpecOk = 0;\n"
                "const ads11c = new AsyncDisposableStack();\n"
                "ads11c.defer(() => { throw 9; });\n"
                "ads11c.defer(() => { throw 8; });\n"
                "ads11c.defer(() => { throw 7; });\n"
                "ads11c.disposeAsync().catch((e) => {\n"
                "  if (e instanceof SuppressedError && e.error === 9 &&\n"
                "      e.suppressed instanceof SuppressedError && e.suppressed.error === 8 &&\n"
                "      e.suppressed.suppressed === 7) {\n"
                "    globalThis.__adSpecOk = 1;\n"
                "  }\n"
                "});\n";
            JSValue r_ad3 =
                JS_Eval(ctx, ad_spec_js, strlen(ad_spec_js), "ad_spec.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(r_ad3));
            JS_FreeValue(ctx, r_ad3);
            while ((job_rc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(job_rc == 0);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            assert(eval_int32(ctx, "__adSpecOk", "chk_ad_spec.js") == 1);

            /* 11d. AsyncIterator[Symbol.asyncDispose] host termination. */
            const char *aidisp_js =
                "globalThis.__aiCatch = 0; globalThis.__aiAfter = 0;\n"
                "const aiProto = Object.getPrototypeOf(Object.getPrototypeOf((async function*(){})()));\n"
                "const obj11d = Object.create(aiProto);\n"
                "obj11d.return = () => { for (let i = 0; i < 1e9; i++) {} };\n"
                "obj11d[Symbol.asyncDispose]().catch(() => { globalThis.__aiCatch = 1; });\n"
                "globalThis.__aiAfter = 1;\n";
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSValue r_ai =
                JS_Eval(ctx, aidisp_js, strlen(aidisp_js), "ai_disp.js", JS_EVAL_TYPE_GLOBAL);
            g_hu_interrupt_fire = 0;
            assert(JS_IsException(r_ai));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            while ((job_rc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(job_rc == 0);
            assert(eval_int32(ctx, "__aiCatch", "chk_ai_cat.js") == 0);
            assert(eval_int32(ctx, "__aiAfter", "chk_ai_aft.js") == 0);
        }

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
}

typedef struct TestMemModule {
    const char *name;
    const char *src;
} TestMemModule;

static int g_hu_host_b_hits = 0;

static JSValue hu_host_hit_cb(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    g_hu_host_b_hits++;
    return JS_UNDEFINED;
}

static int hu_tight_quota_interrupt_handler(JSContext *ctx, void *opaque)
{
    int tight = opaque ? *(int *)opaque : 0;
    if (!g_hu_interrupt_fire)
        return 0;
    if (tight == 1) {
        JSRuntime *rt = JS_GetRuntime(ctx);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        JS_SetMemoryLimit(rt, (size_t)mu.malloc_size);
    } else if (tight == 2) {
        JSRuntime *rt = JS_GetRuntime(ctx);
        JS_SetMemoryLimit(rt, 1);
    }
    g_hu_interrupt_fire = 0;
    return 1;
}

static JSModuleDef *hu_mem_module_loader(JSContext *ctx, const char *module_name, void *opaque)
{
    const TestMemModule *mods = (const TestMemModule *)opaque;
    for (int i = 0; mods[i].name != NULL; i++) {
        if (strcmp(mods[i].name, module_name) == 0) {
            JSValue func_val = JS_Eval(ctx, mods[i].src, strlen(mods[i].src), module_name,
                                       JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
            if (JS_IsException(func_val))
                return NULL;
            JSModuleDef *m = (JSModuleDef *)JS_VALUE_GET_PTR(func_val);
            JS_FreeValue(ctx, func_val);
            return m;
        }
    }
    JS_ThrowReferenceError(ctx, "module not found: %s", module_name);
    return NULL;
}

static JSPromiseStateEnum hu_load_module_and_drain(JSRuntime *rt, JSContext *ctx, const char *name,
                                                   int *out_job_rc, JSContext **out_jctx)
{
    JSValue p = JS_LoadModule(ctx, "<host>", name, JS_UNDEFINED);
    if (JS_IsException(p)) {
        if (out_job_rc)
            *out_job_rc = 0;
        if (out_jctx)
            *out_jctx = ctx;
        return (JSPromiseStateEnum)-1;
    }
    JSContext *jctx = NULL;
    int jrc = 0;
    while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
    if (out_job_rc)
        *out_job_rc = jrc;
    if (out_jctx)
        *out_jctx = jctx;
    JSPromiseStateEnum st = JS_PromiseState(ctx, p);
    JS_FreeValue(ctx, p);
    return st;
}

static void test_hard_unwind_module_evaluation(void)
{
    /* P1-01 matrix: 5 independent runtimes covering normal, normal throw 7,
     * sync hard unwind, pre-await TLA hard unwind, and post-await TLA hard unwind. */
    struct {
        const char *base_src;
        int arm_sync_interrupt;
        int arm_job_interrupt;
        int expect_first_exc;
        int expect_first_job_neg1;
        JSPromiseStateEnum expect_first_state;
        JSPromiseStateEnum expect_reload_state;
        JSPromiseStateEnum expect_dep_state;
        int expect_base_done;
        int expect_dep_ran;
    } cases[5] = {
        /* 0. Normal completion */
        {"globalThis.__mDone = 1; export const v = 42;\n", 0, 0, 0, 0, JS_PROMISE_FULFILLED,
         JS_PROMISE_FULFILLED, JS_PROMISE_FULFILLED, 1, 1},
        /* 1. Normal exception throw 7 */
        {"throw 7; globalThis.__mDone = 1; export const v = 42;\n", 0, 0, 0, 0, JS_PROMISE_REJECTED,
         JS_PROMISE_REJECTED, JS_PROMISE_REJECTED, 0, 0},
        /* 2. Sync hard unwind, consumed by host -> deterministic failure cached */
        {"for (let i = 0; i < 1e9; i++) {} globalThis.__mDone = 1; export const v = 42;\n", 1, 0, 1,
         0, (JSPromiseStateEnum)-1, JS_PROMISE_REJECTED, JS_PROMISE_REJECTED, 0, 0},
        /* 3. TLA hard unwind BEFORE first await, consumed by host -> deterministic failure */
        {"for (let i = 0; i < 1e9; i++) {} await Promise.resolve(1); globalThis.__mDone = 1; export const v = 42;\n",
         1, 0, 1, 0, (JSPromiseStateEnum)-1, JS_PROMISE_REJECTED, JS_PROMISE_REJECTED, 0, 0},
        /* 4. TLA hard unwind AFTER first await, consumed by host -> deterministic failure */
        {"await Promise.resolve(1); for (let i = 0; i < 1e9; i++) {} globalThis.__mDone = 1; export const v = 42;\n",
         0, 1, 0, 1, JS_PROMISE_PENDING, JS_PROMISE_REJECTED, JS_PROMISE_REJECTED, 0, 0},
    };

    for (int ci = 0; ci < 5; ci++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        int countdown = 0;
        TestMemModule mods[] = {
            {"base.js", cases[ci].base_src},
            {"dep.js", "import 'base.js'; globalThis.__mDepRan = 1;\n"},
            {"indep.js", "globalThis.__mIndepRan = 1;\n"},
            {NULL, NULL},
        };
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
        JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
        const char *init_js =
            "globalThis.__mDone = 0; globalThis.__mDepRan = 0; globalThis.__mIndepRan = 0;";
        JSValue init_v = JS_Eval(ctx, init_js, strlen(init_js), "init.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(init_v));
        JS_FreeValue(ctx, init_v);

        g_hu_interrupt_fire = cases[ci].arm_sync_interrupt;
        countdown = 0;
        JSValue p1 = JS_LoadModule(ctx, "<host>", "base.js", JS_UNDEFINED);
        g_hu_interrupt_fire = 0;
        if (cases[ci].expect_first_exc) {
            assert(JS_IsException(p1));
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(jrc == 0);
        } else {
            assert(!JS_IsException(p1));
            g_hu_interrupt_fire = cases[ci].arm_job_interrupt;
            countdown = 0;
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;
            if (cases[ci].expect_first_job_neg1) {
                assert(jrc == -1);
                assert(jctx == ctx);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            } else {
                assert(jrc == 0);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
                assert(JS_PromiseState(ctx, p1) == cases[ci].expect_first_state);
            }
            JS_FreeValue(ctx, p1);
        }

        /* Reload original module in same Context */
        int jrc2 = 0;
        JSPromiseStateEnum st_reload = hu_load_module_and_drain(rt, ctx, "base.js", &jrc2, NULL);
        assert(jrc2 == 0);
        assert(st_reload == cases[ci].expect_reload_state);

        /* Load static dependent module in same Context */
        int jrc3 = 0;
        JSPromiseStateEnum st_dep = hu_load_module_and_drain(rt, ctx, "dep.js", &jrc3, NULL);
        assert(jrc3 == 0);
        assert(st_dep == cases[ci].expect_dep_state);

        /* Load unrelated module in same Context -> must always fulfill */
        int jrc4 = 0;
        JSPromiseStateEnum st_indep = hu_load_module_and_drain(rt, ctx, "indep.js", &jrc4, NULL);
        assert(jrc4 == 0);
        assert(st_indep == JS_PROMISE_FULFILLED);

        assert(eval_int32(ctx, "__mDone", "chk_md.js") == cases[ci].expect_base_done);
        assert(eval_int32(ctx, "__mDepRan", "chk_mr.js") == cases[ci].expect_dep_ran);
        assert(eval_int32(ctx, "__mIndepRan", "chk_mi.js") == 1);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P1-02 matrix: Async dependency fulfills -> parent module interrupted in microtask.
     * Both sync parent and TLA parent MUST cause JS_ExecutePendingJob to return -1 with
     * correct ctx on BOTH Debugger OFF and Debugger ON, and consume hard unwind once. */
    const char *parent_srcs[2] = {
        /* 0. Sync parent after async dep */
        "import { d } from 'adep.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__pDone = d;\n",
        /* 1. TLA parent after async dep (interrupted before parent's own await) */
        "import { d } from 'adep.js'; for (let i = 0; i < 1e9; i++) {} await Promise.resolve(2); globalThis.__pDone = d;\n",
    };
    for (int pi = 0; pi < 2; pi++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        int countdown = 0;
        TestMemModule mods[] = {
            {"adep.js",
             "await Promise.resolve(1); globalThis.__adDone = 1; export const d = 10;\n"},
            {"parent.js", parent_srcs[pi]},
            {"consumer.js", "import 'parent.js'; globalThis.__cRan = 1;\n"},
            {NULL, NULL},
        };
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
        JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
        const char *init_pjs =
            "globalThis.__adDone = 0; globalThis.__pDone = 0; globalThis.__cRan = 0;";
        JSValue init_v = JS_Eval(ctx, init_pjs, strlen(init_pjs), "init_p.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(init_v));
        JS_FreeValue(ctx, init_v);

        JSValue p = JS_LoadModule(ctx, "<host>", "parent.js", JS_UNDEFINED);
        assert(!JS_IsException(p));
        g_hu_interrupt_fire = 1;
        countdown = 0;
        JSContext *jctx = NULL;
        int jrc = 0;
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        g_hu_interrupt_fire = 0;
        assert(jrc == -1);
        assert(jctx == ctx);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
        JS_FreeValue(ctx, p);

        /* Drain any remaining jobs cleanly */
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        assert(jrc == 0);
        assert(eval_int32(ctx, "__adDone", "chk_ad.js") == 1);
        assert(eval_int32(ctx, "__pDone", "chk_pd.js") == 0);

        /* Reload parent and load new consumer -> both deterministically rejected, consumer never
         * executes */
        JSPromiseStateEnum st_rel = hu_load_module_and_drain(rt, ctx, "parent.js", &jrc, NULL);
        assert(jrc == 0 && st_rel == JS_PROMISE_REJECTED);
        JSPromiseStateEnum st_con = hu_load_module_and_drain(rt, ctx, "consumer.js", &jrc, NULL);
        assert(jrc == 0 && st_con == JS_PROMISE_REJECTED);
        assert(eval_int32(ctx, "__cRan", "chk_cr.js") == 0);

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P1-02 normal control: async dep + normal sync parent + normal throwing sync parent */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        TestMemModule mods[] = {
            {"adep.js", "await Promise.resolve(1); export const d = 10;\n"},
            {"ok_parent.js", "import { d } from 'adep.js'; globalThis.__okP = d;\n"},
            {"err_parent.js", "import { d } from 'adep.js'; throw 7;\n"},
            {NULL, NULL},
        };
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
        int jrc = 0;
        JSPromiseStateEnum st_ok = hu_load_module_and_drain(rt, ctx, "ok_parent.js", &jrc, NULL);
        assert(jrc == 0 && st_ok == JS_PROMISE_FULFILLED);
        assert(eval_int32(ctx, "__okP", "chk_okp.js") == 10);
        JSPromiseStateEnum st_err = hu_load_module_and_drain(rt, ctx, "err_parent.js", &jrc, NULL);
        assert(jrc == 0 && st_err == JS_PROMISE_REJECTED);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P1 sibling matrix: A and B share an async dependency (shared.js), with no dependency
     * between A and B. Interrupting A must fail ONLY A (and true dependents of A), preserving
     * B's execution opportunity after host consumes A's interrupt. */
    {
        struct {
            const char *a_src;
            int load_b_first;
            int load_b_after_consume;
            int expect_interrupt;
        } sib_cases[5] = {
            /* 0. Load A then B, A sync-interrupted */
            {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n", 0, 0,
             1},
            /* 1. Load A then B, A TLA interrupted before first await */
            {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} await 0; globalThis.__aRuns++;\n",
             0, 0, 1},
            /* 2. Load B then A, A sync-interrupted */
            {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n", 1, 0,
             1},
            /* 3. Load A, interrupt & consume, then first-load B */
            {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n", 0, 1,
             1},
            /* 4. Load A then B, A throws normal 7 */
            {"import 'shared.js'; throw 7;\n", 0, 0, 0},
        };

        for (int si = 0; si < 5; si++) {
            JSRuntime *rt = JS_NewRuntime();
            JSContext *ctx = JS_NewContext(rt);
            JSHardUnwindDiag diag;
            int countdown = 0;
            TestMemModule mods[] = {
                {"shared.js", "await 0; globalThis.__sharedRuns++;\n"},
                {"a.js", sib_cases[si].a_src},
                {"b.js", "import 'shared.js'; globalThis.__bRuns++;\n"},
                {"dep_a.js", "import 'a.js'; globalThis.__depARuns++;\n"},
                {NULL, NULL},
            };
            JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
            JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
            const char *init_sjs = "globalThis.__sharedRuns = 0; globalThis.__aRuns = 0; "
                                   "globalThis.__bRuns = 0; globalThis.__depARuns = 0;";
            JSValue init_v =
                JS_Eval(ctx, init_sjs, strlen(init_sjs), "init_s.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(init_v));
            JS_FreeValue(ctx, init_v);

            JSValue pA = JS_UNDEFINED, pB = JS_UNDEFINED;
            if (sib_cases[si].load_b_first) {
                pB = JS_LoadModule(ctx, "<host>", "b.js", JS_UNDEFINED);
                pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
            } else {
                pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
                if (!sib_cases[si].load_b_after_consume)
                    pB = JS_LoadModule(ctx, "<host>", "b.js", JS_UNDEFINED);
            }
            assert(!JS_IsException(pA));
            if (!sib_cases[si].load_b_after_consume)
                assert(!JS_IsException(pB));

            g_hu_interrupt_fire = sib_cases[si].expect_interrupt;
            countdown = 0;
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;

            if (sib_cases[si].expect_interrupt) {
                assert(jrc == -1);
                assert(jctx == ctx);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            } else {
                assert(jrc == 0);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            }

            if (sib_cases[si].load_b_after_consume) {
                pB = JS_LoadModule(ctx, "<host>", "b.js", JS_UNDEFINED);
                assert(!JS_IsException(pB));
            }

            /* Continue draining after consuming A's interrupt -> B's original Promise must fulfill */
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(jrc == 0);
            assert(JS_PromiseState(ctx, pB) == JS_PROMISE_FULFILLED);
            JS_FreeValue(ctx, pA);
            JS_FreeValue(ctx, pB);

            /* Reload B -> fulfilled, and B body ran exactly once total */
            JSPromiseStateEnum st_b2 = hu_load_module_and_drain(rt, ctx, "b.js", &jrc, NULL);
            assert(jrc == 0 && st_b2 == JS_PROMISE_FULFILLED);
            assert(eval_int32(ctx, "__sharedRuns", "chk_sr.js") == 1);
            assert(eval_int32(ctx, "__bRuns", "chk_br.js") == 1);
            assert(eval_int32(ctx, "__aRuns", "chk_ar.js") == 0);

            /* Reload A and load true dependent dep_a -> both rejected, dep_a never executes */
            JSPromiseStateEnum st_a2 = hu_load_module_and_drain(rt, ctx, "a.js", &jrc, NULL);
            assert(jrc == 0 && st_a2 == JS_PROMISE_REJECTED);
            JSPromiseStateEnum st_da = hu_load_module_and_drain(rt, ctx, "dep_a.js", &jrc, NULL);
            assert(jrc == 0 && st_da == JS_PROMISE_REJECTED);
            assert(eval_int32(ctx, "__depARuns", "chk_dar.js") == 0);

            JS_SetInterruptHandler(rt, NULL, NULL);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
        }

        /* True dependent C (imports both shared.js and a.js) loaded alongside A -> C MUST fail
         * and never execute when A is interrupted. */
        {
            JSRuntime *rt = JS_NewRuntime();
            JSContext *ctx = JS_NewContext(rt);
            JSHardUnwindDiag diag;
            int countdown = 0;
            TestMemModule mods[] = {
                {"shared.js", "await 0;\n"},
                {"a.js",
                 "import 'shared.js'; for (let i = 0; i < 1e9; i++) {} export const x = 1;\n"},
                {"c.js", "import 'shared.js'; import { x } from 'a.js'; globalThis.__cRuns = x;\n"},
                {NULL, NULL},
            };
            JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
            JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
            JSValue init_v =
                JS_Eval(ctx, "globalThis.__cRuns = 0;", 23, "init_c.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(init_v));
            JS_FreeValue(ctx, init_v);
            JSValue pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
            JSValue pC = JS_LoadModule(ctx, "<host>", "c.js", JS_UNDEFINED);
            assert(!JS_IsException(pA) && !JS_IsException(pC));
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;
            assert(jrc == -1 && jctx == ctx);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            assert(jrc == 0);
            JS_FreeValue(ctx, pA);
            JS_FreeValue(ctx, pC);
            JSPromiseStateEnum st_c2 = hu_load_module_and_drain(rt, ctx, "c.js", &jrc, NULL);
            assert(jrc == 0 && st_c2 == JS_PROMISE_REJECTED);
            assert(eval_int32(ctx, "__cRuns", "chk_cr2.js") == 0);
            JS_SetInterruptHandler(rt, NULL, NULL);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
        }

        /* Undrained teardown safety: interrupt A with sibling B queued, consume, destroy runtime
         * without draining -> must not abort or leak under ASan+UBSan in either OFF or ON. */
        {
            JSRuntime *rt = JS_NewRuntime();
            JSContext *ctx = JS_NewContext(rt);
            JSHardUnwindDiag diag;
            int countdown = 0;
            TestMemModule mods[] = {
                {"shared.js", "await 0;\n"},
                {"a.js", "import 'shared.js'; for (let i = 0; i < 1e9; i++) {}\n"},
                {"b.js", "import 'shared.js'; globalThis.__bUndrained = 1;\n"},
                {NULL, NULL},
            };
            JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
            JS_SetInterruptHandler(rt, hu_interrupt_handler, &countdown);
            JSValue pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
            JSValue pB = JS_LoadModule(ctx, "<host>", "b.js", JS_UNDEFINED);
            assert(!JS_IsException(pA) && !JS_IsException(pB));
            g_hu_interrupt_fire = 1;
            countdown = 0;
            JSContext *jctx = NULL;
            int jrc = 0;
            while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
            g_hu_interrupt_fire = 0;
            assert(jrc == -1 && jctx == ctx);
            assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
            JS_FreeValue(ctx, pA);
            JS_FreeValue(ctx, pB);
            JS_SetInterruptHandler(rt, NULL, NULL);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
        }
        /* P1 zero-alloc 1 B quota sibling matrix: even when A's interrupt handler sets memory
         * limit to 1 B (blocking JS_EnqueueJob), ready siblings B (sync, TLA, or transitive B->B2)
         * MUST still be preserved and execute after host consumes A's interrupt and restores quota.
         * Also verify that if deferred B throws normally, its dependent B2 rejects and never runs. */
        {
            struct {
                const char *a_src;
                const char *b_src;
                int b_throws;
            } oom_sib_cases[4] = {
                /* 0. Sync A interrupted under 1 B quota; sync B + transitive B2 succeed */
                {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n",
                 "import 'shared.js'; globalThis.__bRuns++; export const bv = 7;\n", 0},
                /* 1. TLA A (pre-await) interrupted under 1 B quota; sync B + B2 succeed */
                {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} await 0; globalThis.__aRuns++;\n",
                 "import 'shared.js'; globalThis.__bRuns++; export const bv = 7;\n", 0},
                /* 2. Sync A interrupted under 1 B quota; TLA B + B2 succeed */
                {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n",
                 "import 'shared.js'; await 0; globalThis.__bRuns++; export const bv = 7;\n", 0},
                /* 3. Sync A interrupted under 1 B quota; deferred B throws normal 7 -> B2 rejects */
                {"import 'shared.js'; for (let i = 0; i < 1e9; i++) {} globalThis.__aRuns++;\n",
                 "import 'shared.js'; globalThis.__bRuns++; throw 7; export const bv = 7;\n", 1},
            };

            for (int oi = 0; oi < 4; oi++) {
                JSRuntime *rt = JS_NewRuntime();
                JSContext *ctx = JS_NewContext(rt);
                JSHardUnwindDiag diag;
                int tight_1b = 2;
                TestMemModule mods[] = {
                    {"shared.js", "await 0; globalThis.__sharedRuns++;\n"},
                    {"a.js", oom_sib_cases[oi].a_src},
                    {"b.js", oom_sib_cases[oi].b_src},
                    {"b2.js", "import { bv } from 'b.js'; globalThis.__b2Runs += bv;\n"},
                    {"dep_a.js", "import 'a.js'; globalThis.__depARuns++;\n"},
                    {NULL, NULL},
                };
                JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
                JS_SetInterruptHandler(rt, hu_tight_quota_interrupt_handler, &tight_1b);
                const char *init_1b =
                    "globalThis.__sharedRuns = 0; globalThis.__aRuns = 0; "
                    "globalThis.__bRuns = 0; globalThis.__b2Runs = 0; globalThis.__depARuns = 0;";
                JSValue init_v =
                    JS_Eval(ctx, init_1b, strlen(init_1b), "init_1b.js", JS_EVAL_TYPE_GLOBAL);
                assert(!JS_IsException(init_v));
                JS_FreeValue(ctx, init_v);

                JSValue pA = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
                JSValue pB2 = JS_LoadModule(ctx, "<host>", "b2.js", JS_UNDEFINED);
                assert(!JS_IsException(pA) && !JS_IsException(pB2));

                g_hu_interrupt_fire = 1;
                JSContext *jctx = NULL;
                int jrc = 0;
                while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
                g_hu_interrupt_fire = 0;
                assert(jrc == -1 && jctx == ctx);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
                assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);

                /* Deferred sibling B must be visible via JS_IsJobPending / JS_GetPendingJobContext */
                assert(JS_IsJobPending(rt));
                assert(JS_GetPendingJobContext(rt) == ctx);

                /* Restore quota and drain remaining jobs */
                JS_SetMemoryLimit(rt, (size_t)-1);
                while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
                assert(jrc == 0);
                assert(!JS_IsJobPending(rt));
                assert(JS_GetPendingJobContext(rt) == NULL);

                JSPromiseStateEnum expect_b_st =
                    oom_sib_cases[oi].b_throws ? JS_PROMISE_REJECTED : JS_PROMISE_FULFILLED;
                assert(JS_PromiseState(ctx, pB2) == expect_b_st);
                JS_FreeValue(ctx, pA);
                JS_FreeValue(ctx, pB2);

                JSPromiseStateEnum st_b_rel = hu_load_module_and_drain(rt, ctx, "b.js", &jrc, NULL);
                assert(jrc == 0 && st_b_rel == expect_b_st);
                JSPromiseStateEnum st_b2_rel =
                    hu_load_module_and_drain(rt, ctx, "b2.js", &jrc, NULL);
                assert(jrc == 0 && st_b2_rel == expect_b_st);
                assert(eval_int32(ctx, "__sharedRuns", "chk_1b_sr.js") == 1);
                assert(eval_int32(ctx, "__bRuns", "chk_1b_br.js") == 1);
                assert(eval_int32(ctx, "__b2Runs", "chk_1b_b2r.js") ==
                       (oom_sib_cases[oi].b_throws ? 0 : 7));
                assert(eval_int32(ctx, "__aRuns", "chk_1b_ar.js") == 0);

                /* A and dep_a must still deterministically reject with "InternalError: interrupted" */
                JSValue pA2 = JS_LoadModule(ctx, "<host>", "a.js", JS_UNDEFINED);
                assert(!JS_IsException(pA2));
                while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
                assert(jrc == 0 && JS_PromiseState(ctx, pA2) == JS_PROMISE_REJECTED);
                JSValue a_reason = JS_PromiseResult(ctx, pA2);
                const char *a_rstr = JS_ToCString(ctx, a_reason);
                assert(a_rstr != NULL && strcmp(a_rstr, "InternalError: interrupted") == 0);
                JS_FreeCString(ctx, a_rstr);
                JS_FreeValue(ctx, a_reason);
                JS_FreeValue(ctx, pA2);

                JSPromiseStateEnum st_da =
                    hu_load_module_and_drain(rt, ctx, "dep_a.js", &jrc, NULL);
                assert(jrc == 0 && st_da == JS_PROMISE_REJECTED);
                assert(eval_int32(ctx, "__depARuns", "chk_1b_dar.js") == 0);

                JS_SetInterruptHandler(rt, NULL, NULL);
                JS_FreeContext(ctx);
                JS_FreeRuntime(rt);
            }
        }

        /* P1 GC lifetime: after interrupting A (normal quota or 1 B quota) and consuming,
         * releasing work_ctx and running JS_RunGC(rt) MUST NOT collect deferred sibling B
         * (sync or TLA): JS_IsJobPending stays true, draining executes B's host callback
         * exactly once, and the queue finishes empty. Also verify undrained teardown after
         * releasing work_ctx + JS_RunGC does not leak or abort under ASan+UBSan. */
        {
            struct {
                int tight;
                const char *b_src;
                int drain;
            } gc_cases[6] = {
                /* 0. Normal quota, sync B, free work_ctx + JS_RunGC + drain */
                {0, "import 'shared.js'; __hostHitB();\n", 1},
                /* 1. 1 B quota, sync B, free work_ctx + JS_RunGC + drain */
                {2, "import 'shared.js'; __hostHitB();\n", 1},
                /* 2. Normal quota, TLA B, free work_ctx + JS_RunGC + drain (with mid-drain GC) */
                {0, "import 'shared.js'; await 0; __hostHitB();\n", 1},
                /* 3. 1 B quota, TLA B, free work_ctx + JS_RunGC + drain (with mid-drain GC) */
                {2, "import 'shared.js'; await 0; __hostHitB();\n", 1},
                /* 4. Normal quota, sync B, free work_ctx + JS_RunGC + undrained JS_FreeRuntime */
                {0, "import 'shared.js'; __hostHitB();\n", 0},
                /* 5. 1 B quota, sync B, free work_ctx + JS_RunGC + undrained JS_FreeRuntime */
                {2, "import 'shared.js'; __hostHitB();\n", 0},
            };

            for (int gi = 0; gi < 6; gi++) {
                JSRuntime *rt = JS_NewRuntime();
                JSContext *keep_ctx = JS_NewContext(rt);
                JSContext *work_ctx = JS_NewContext(rt);
                JSHardUnwindDiag diag;
                int tight = gc_cases[gi].tight;
                TestMemModule mods[] = {
                    {"shared.js", "await 0;\n"},
                    {"a.js", "import 'shared.js'; for (let i = 0; i < 1e9; i++) {}\n"},
                    {"b.js", gc_cases[gi].b_src},
                    {NULL, NULL},
                };
                g_hu_host_b_hits = 0;
                JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
                JS_SetInterruptHandler(rt, hu_tight_quota_interrupt_handler, &tight);

                JSValue gobj = JS_GetGlobalObject(work_ctx);
                JS_SetPropertyStr(work_ctx, gobj, "__hostHitB",
                                  JS_NewCFunction(work_ctx, hu_host_hit_cb, "__hostHitB", 0));
                JS_FreeValue(work_ctx, gobj);

                JSValue pA = JS_LoadModule(work_ctx, "<host>", "a.js", JS_UNDEFINED);
                JSValue pB = JS_LoadModule(work_ctx, "<host>", "b.js", JS_UNDEFINED);
                assert(!JS_IsException(pA) && !JS_IsException(pB));

                g_hu_interrupt_fire = 1;
                JSContext *jctx = NULL;
                int jrc = 0;
                while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
                g_hu_interrupt_fire = 0;
                assert(jrc == -1 && jctx == work_ctx);
                assert(JS_ConsumeHardUnwindException(work_ctx, &diag) == 1);
                assert(JS_ConsumeHardUnwindException(work_ctx, &diag) == 0);
                JS_SetMemoryLimit(rt, (size_t)-1);
                assert(JS_IsJobPending(rt));

                /* Release Promises and host's work_ctx reference, then force full GC */
                JS_FreeValue(work_ctx, pA);
                JS_FreeValue(work_ctx, pB);
                JS_FreeContext(work_ctx);
                JS_RunGC(rt);

                /* Deferred B must survive GC */
                assert(JS_IsJobPending(rt));
                assert(JS_GetPendingJobContext(rt) != NULL);

                if (gc_cases[gi].drain) {
                    int first_rc = JS_ExecutePendingJob(rt, &jctx);
                    assert(first_rc == 1);
                    JS_RunGC(rt);
                    while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {
                        JS_RunGC(rt);
                    }
                    assert(jrc == 0);
                    assert(!JS_IsJobPending(rt));
                    assert(g_hu_host_b_hits == 1);
                    JS_RunGC(rt);
                } else {
                    assert(g_hu_host_b_hits == 0);
                }

                JS_SetInterruptHandler(rt, NULL, NULL);
                JS_FreeContext(keep_ctx);
                JS_FreeRuntime(rt);
            }
        }
    }

    /* P2: Tight memory quota (normal, malloc_size, and 1 B) during sync and post-await TLA module
     * hard unwind must preserve both "InternalError: interrupted" text AND strict identity of the
     * rejected Promise's reason object across reloads (never mutating a settled Promise result). */
    for (int tight = 0; tight < 3; tight++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        TestMemModule mods[] = {
            {"oom_mod.js", "for (let i = 0; i < 1e9; i++) {} globalThis.__omDone = 1;\n"},
            {"oom_dep.js", "import 'oom_mod.js'; globalThis.__odRan = 1;\n"},
            {NULL, NULL},
        };
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, mods);
        JS_SetInterruptHandler(rt, hu_tight_quota_interrupt_handler, &tight);
        const char *init_ojs = "globalThis.__omDone = 0; globalThis.__odRan = 0;";
        JSValue init_ov =
            JS_Eval(ctx, init_ojs, strlen(init_ojs), "init_o.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(init_ov));
        JS_FreeValue(ctx, init_ov);

        g_hu_interrupt_fire = 1;
        JSValue p1 = JS_LoadModule(ctx, "<host>", "oom_mod.js", JS_UNDEFINED);
        g_hu_interrupt_fire = 0;
        assert(JS_IsException(p1));
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);

        /* Restore memory quota before reloading */
        JS_SetMemoryLimit(rt, (size_t)-1);

        JSValue p2 = JS_LoadModule(ctx, "<host>", "oom_mod.js", JS_UNDEFINED);
        assert(!JS_IsException(p2));
        JSContext *jctx = NULL;
        int jrc = 0;
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        assert(jrc == 0);
        assert(JS_PromiseState(ctx, p2) == JS_PROMISE_REJECTED);
        JSValue reason1 = JS_PromiseResult(ctx, p2);
        const char *rstr1 = JS_ToCString(ctx, reason1);
        assert(rstr1 != NULL && strcmp(rstr1, "InternalError: interrupted") == 0);
        JS_FreeCString(ctx, rstr1);

        /* Second reload must yield the exact same reason object */
        JSValue p2b = JS_LoadModule(ctx, "<host>", "oom_mod.js", JS_UNDEFINED);
        assert(!JS_IsException(p2b));
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        assert(jrc == 0 && JS_PromiseState(ctx, p2b) == JS_PROMISE_REJECTED);
        JSValue reason2 = JS_PromiseResult(ctx, p2b);
        assert(JS_IsStrictEqual(ctx, reason1, reason2) == 1);
        JS_FreeValue(ctx, reason2);
        JS_FreeValue(ctx, p2b);
        JS_FreeValue(ctx, p2);

        /* Dependent module must also reject with the exact same reason object */
        JSValue p3 = JS_LoadModule(ctx, "<host>", "oom_dep.js", JS_UNDEFINED);
        assert(!JS_IsException(p3));
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        assert(jrc == 0);
        assert(JS_PromiseState(ctx, p3) == JS_PROMISE_REJECTED);
        JSValue reason3 = JS_PromiseResult(ctx, p3);
        const char *rstr3 = JS_ToCString(ctx, reason3);
        assert(rstr3 != NULL && strcmp(rstr3, "InternalError: interrupted") == 0);
        assert(JS_IsStrictEqual(ctx, reason1, reason3) == 1);
        JS_FreeCString(ctx, rstr3);
        JS_FreeValue(ctx, reason3);
        JS_FreeValue(ctx, reason1);
        JS_FreeValue(ctx, p3);
        assert(eval_int32(ctx, "__omDone", "chk_omd.js") == 0);
        assert(eval_int32(ctx, "__odRan", "chk_odr.js") == 0);

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P2 immutable Promise rejection reason across JS_EvalFunction reload (TLA post-await under
     * normal quota vs 1 B tight quota): reading JS_PromiseResult(p1) BEFORE and AFTER reloading
     * the same compiled module must yield strictly equal reason objects with "InternalError: interrupted". */
    for (int qi = 0; qi < 2; qi++) {
        int tight = qi ? 2 : 0;
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSHardUnwindDiag diag;
        JS_SetInterruptHandler(rt, hu_tight_quota_interrupt_handler, &tight);

        JSValue init_v =
            JS_Eval(ctx, "globalThis.__tlaDone = 0;", 25, "init_tla_id.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(init_v));
        JS_FreeValue(ctx, init_v);

        const char *tla_src =
            "await Promise.resolve(1);\nfor (let i = 0; i < 1e9; i++) {}\nglobalThis.__tlaDone = 1;\n";
        JSValue mod_fn = JS_Eval(ctx, tla_src, strlen(tla_src), "tla_id.js",
                                 JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(mod_fn));

        JSValue p1 = JS_EvalFunction(ctx, JS_DupValue(ctx, mod_fn));
        assert(!JS_IsException(p1));
        g_hu_interrupt_fire = 1;
        JSContext *jctx = NULL;
        int jrc = 0;
        while ((jrc = JS_ExecutePendingJob(rt, &jctx)) > 0) {}
        g_hu_interrupt_fire = 0;
        assert(jrc == -1 && jctx == ctx);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 1);
        assert(JS_ConsumeHardUnwindException(ctx, &diag) == 0);

        /* Restore quota, inspect p1 BEFORE reload */
        JS_SetMemoryLimit(rt, (size_t)-1);
        assert(JS_PromiseState(ctx, p1) == JS_PROMISE_REJECTED);
        JSValue r1 = JS_PromiseResult(ctx, p1);
        const char *s1 = JS_ToCString(ctx, r1);
        assert(s1 != NULL && strcmp(s1, "InternalError: interrupted") == 0);
        JS_FreeCString(ctx, s1);

        JSValue n1 = JS_GetPropertyStr(ctx, r1, "name");
        JSValue m1 = JS_GetPropertyStr(ctx, r1, "message");
        const char *ns1 = JS_ToCString(ctx, n1);
        const char *ms1 = JS_ToCString(ctx, m1);
        assert(ns1 != NULL && strcmp(ns1, "InternalError") == 0);
        assert(ms1 != NULL && strcmp(ms1, "interrupted") == 0);
        JS_FreeCString(ctx, ns1);
        JS_FreeCString(ctx, ms1);
        JS_FreeValue(ctx, n1);
        JS_FreeValue(ctx, m1);

        /* Reload same compiled module -> MUST return the exact same Promise & same reason object */
        JSValue p2 = JS_EvalFunction(ctx, JS_DupValue(ctx, mod_fn));
        assert(!JS_IsException(p2));
        assert(JS_IsStrictEqual(ctx, p1, p2) == 1);
        assert(JS_PromiseState(ctx, p1) == JS_PROMISE_REJECTED);
        JSValue r2 = JS_PromiseResult(ctx, p1);
        JSValue r3 = JS_PromiseResult(ctx, p2);
        assert(JS_IsStrictEqual(ctx, r1, r2) == 1);
        assert(JS_IsStrictEqual(ctx, r1, r3) == 1);
        const char *s2 = JS_ToCString(ctx, r2);
        assert(s2 != NULL && strcmp(s2, "InternalError: interrupted") == 0);
        JS_FreeCString(ctx, s2);

        JS_FreeValue(ctx, r3);
        JS_FreeValue(ctx, r2);
        JS_FreeValue(ctx, r1);
        JS_FreeValue(ctx, p2);
        JS_FreeValue(ctx, p1);
        JS_FreeValue(ctx, mod_fn);
        assert(eval_int32(ctx, "__tlaDone", "chk_tla_id.js") == 0);

        JS_SetInterruptHandler(rt, NULL, NULL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
}

static JSModuleDef *c03_oom_module_loader(JSContext *ctx, const char *module_name, void *opaque)
{
    (void)opaque;
    if (strncmp(module_name, "dep_", 4) == 0) {
        JSModuleDef *m = JS_NewCModule(ctx, module_name, NULL);
        if (!m)
            return NULL;
        if (JS_AddModuleExport(ctx, m, "x") < 0)
            return NULL;
        return m;
    }
    return NULL;
}

static void test_module_read_table_oom(void)
{
    /* P1 regression: JS_ReadModule must not publish req/export/star_export/import table
     * counts before js_mallocz succeeds, or js_free_module_def will NULL-deref on OOM.
     * Size every table above JS_ARENA_MAX_SMALL_SIZE (512 B) so default Release builds
     * with JSArena enabled still route all four tables through the failing host allocator:
     *   - 140 req_module_entries (>= 3360 B)
     *   - 140 star_export_entries (560 B)
     *   - 48 import_entries (>= 576 B)
     *   - 48 export_entries (>= 960 B) */
    char mod_src[16384];
    size_t pos = 0;
    for (int i = 0; i < 48; i++) {
        int n =
            snprintf(mod_src + pos, sizeof(mod_src) - pos,
                     "import { x as i%d } from 'dep_%d';\nexport const e%d = i%d;\n", i, i, i, i);
        assert(n > 0 && (size_t)n < sizeof(mod_src) - pos);
        pos += (size_t)n;
    }
    for (int i = 0; i < 140; i++) {
        int n = snprintf(mod_src + pos, sizeof(mod_src) - pos, "export * from 'dep_%d';\n", i);
        assert(n > 0 && (size_t)n < sizeof(mod_src) - pos);
        pos += (size_t)n;
    }

    JSRuntime *src_rt = JS_NewRuntime();
    assert(src_rt != NULL);
    JS_SetModuleLoaderFunc(src_rt, NULL, c03_oom_module_loader, NULL);
    JSContext *src_ctx = JS_NewContext(src_rt);
    assert(src_ctx != NULL);
    JSValue mod = JS_Eval(src_ctx, mod_src, pos, "oom_mod.mjs",
                          JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(mod));
    size_t bc_len = 0;
    uint8_t *bc = JS_WriteObject(src_ctx, &bc_len, mod, JS_WRITE_OBJ_BYTECODE);
    assert(bc != NULL && bc_len > 0);
    JS_FreeValue(src_ctx, mod);
    JS_FreeContext(src_ctx);

    /* Measure baseline host allocation count of JS_ReadObject on this module. */
    F4TrackAlloc base_st;
    memset(&base_st, 0, sizeof(base_st));
    JSRuntime *base_rt = JS_NewRuntime2(&f4_track_mf, &base_st);
    assert(base_rt != NULL);
    JS_SetModuleLoaderFunc(base_rt, NULL, c03_oom_module_loader, NULL);
    JSContext *base_ctx = JS_NewContext(base_rt);
    assert(base_ctx != NULL);
    size_t before_allocs = base_st.total_allocs;
    JSValue ok = JS_ReadObject(base_ctx, bc, bc_len, JS_READ_OBJ_BYTECODE);
    assert(!JS_IsException(ok));
    size_t alloc_span = base_st.total_allocs - before_allocs;
    assert(alloc_span >= 4);
    JS_FreeValue(base_ctx, ok);
    JS_FreeContext(base_ctx);
    JS_FreeRuntime(base_rt);
    assert(base_st.live_allocs == 0 && base_st.live_bytes == 0);

    /* Inject OOM at every host allocation site across JS_ReadModule (covering
     * req_module_entries, export_entries, star_export_entries, import_entries, func_obj). */
    size_t oom_rejected = 0;
    for (size_t fail_at = 1; fail_at <= alloc_span + 2; fail_at++) {
        F4TrackAlloc st;
        memset(&st, 0, sizeof(st));
        JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
        assert(rt != NULL);
        JS_SetModuleLoaderFunc(rt, NULL, c03_oom_module_loader, NULL);
        JSContext *c = JS_NewContext(rt);
        assert(c != NULL);
        st.fail_countdown = fail_at;
        JSValue r = JS_ReadObject(c, bc, bc_len, JS_READ_OBJ_BYTECODE);
        st.fail_countdown = 0;
        if (JS_IsException(r)) {
            oom_rejected++;
            JSValue ex = JS_GetException(c);
            JS_FreeValue(c, ex);
            assert(eval_int32(c, "6 * 7", "post_oom_ok.js") == 42);
        } else {
            JS_FreeValue(c, r);
        }
        JS_FreeContext(c);
        JS_FreeRuntime(rt);
        assert(st.live_allocs == 0 && st.live_bytes == 0);
    }
    assert(oom_rejected >= 4);

    js_free_rt(src_rt, bc);
    JS_FreeRuntime(src_rt);
}

static void test_audit_regressions(void)
{
    /* C-05: QJS_GetTurboInfo must respect caller struct_size and never overwrite past it. */
    {
        struct {
            QJSTurboInfo info;
            uint64_t canary;
        } boxed;
        memset(&boxed, 0xA5, sizeof(boxed));
        boxed.info.struct_size = (uint32_t)offsetof(QJSTurboInfo, backend_name);
        boxed.canary = 0xDEADBEEFCAFEBABEULL;
        assert(QJS_GetTurboInfo(NULL, &boxed.info) == 0);
        assert(boxed.info.struct_size == (uint32_t)offsetof(QJSTurboInfo, backend_name));
        assert(boxed.info.api_version == QJS_TURBO_API_VERSION);
        assert(boxed.canary == 0xDEADBEEFCAFEBABEULL);
        /* Bytes after caller struct_size inside QJSTurboInfo must remain untouched (0xA5). */
        const unsigned char *tail =
            (const unsigned char *)&boxed.info + offsetof(QJSTurboInfo, backend_name);
        assert(tail[0] == 0xA5 &&
               tail[sizeof(QJSTurboInfo) - offsetof(QJSTurboInfo, backend_name) - 1] == 0xA5);

        /* struct_size < sizeof(uint32_t) and > 0 must be rejected. */
        QJSTurboInfo bad = {0};
        bad.struct_size = 2;
        assert(QJS_GetTurboInfo(NULL, &bad) < 0);
    }

    /* F-03: JS_SetRuntimeTurboOptions rejects process-wide own_bytecode_tail without mutating
     * process defaults, and applies per-runtime binding_cell cleanly. */
    {
        QJSTurboOptions def_before, def_after;
        QJS_GetTurboDefaults(&def_before);

        JSRuntime *rt1 = JS_NewRuntime();
        JSRuntime *rt2 = JS_NewRuntime();
        assert(rt1 && rt2);

        QJSTurboOptions bad_tail;
        QJS_TurboOptionsInit(&bad_tail);
        bad_tail.own_bytecode_tail =
            (def_before.own_bytecode_tail == QJS_TURBO_OFF) ? QJS_TURBO_ON : QJS_TURBO_OFF;
        assert(JS_SetRuntimeTurboOptions(rt1, &bad_tail) < 0);
        QJS_GetTurboDefaults(&def_after);
        assert(def_after.own_bytecode_tail == def_before.own_bytecode_tail);

        QJSTurboOptions bc_off, bc_on;
        QJS_TurboOptionsInit(&bc_off);
        bc_off.binding_cell = QJS_TURBO_OFF;
        assert(JS_SetRuntimeTurboOptions(rt1, &bc_off) == 0);
        QJS_TurboOptionsInit(&bc_on);
        bc_on.binding_cell = QJS_TURBO_ON;
        assert(JS_SetRuntimeTurboOptions(rt2, &bc_on) == 0);

        JSContext *c1 = JS_NewContext(rt1);
        JSContext *c2 = JS_NewContext(rt2);
        assert(c1 && c2);
        const char *gsrc =
            "globalThis.gx = 10; function readG(){ let s = 0; for (let i = 0; i < 64; i++) s += gx; return s; } readG();";
        assert(eval_int32(c1, gsrc, "bc_off.js") == 640);
        assert(eval_int32(c2, gsrc, "bc_on.js") == 640);
        JS_FreeContext(c1);
        JS_FreeContext(c2);
        JS_FreeRuntime(rt1);
        JS_FreeRuntime(rt2);
    }

    /* C-03: ES Module JS_WriteObject + JS_ReadObject loop must not leak JSModuleDef (LSan). */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        JSContext *src_ctx = JS_NewContext(rt);
        assert(src_ctx != NULL);
        const char *mod_src =
            "export const answer = 42; export function add(a, b) { return a + b; }";
        JSValue mod = JS_Eval(src_ctx, mod_src, strlen(mod_src), "leak_mod.mjs",
                              JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(mod));
        size_t bc_len = 0;
        uint8_t *bc = JS_WriteObject(src_ctx, &bc_len, mod, JS_WRITE_OBJ_BYTECODE);
        assert(bc != NULL && bc_len > 0);
        JS_FreeValue(src_ctx, mod);
        JS_FreeContext(src_ctx);

        for (int iter = 0; iter < 64; iter++) {
            JSContext *c = JS_NewContext(rt);
            assert(c != NULL);
            JSValue loaded = JS_ReadObject(c, bc, bc_len, JS_READ_OBJ_BYTECODE);
            assert(!JS_IsException(loaded));
            JSValue eval_res = JS_EvalFunction(c, loaded);
            assert(!JS_IsException(eval_res));
            JS_FreeValue(c, eval_res);
            JS_FreeContext(c);
        }
        js_free_rt(rt, bc);
        JS_FreeRuntime(rt);
    }
    test_module_read_table_oom();

    /* C-02: Malformed JS_ReadFunctionTag bytecode (negative LEB128, cpool overflow,
     * mismatched local_count) must fail cleanly without OOB write/read. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);
        const char *fn_src = "function f(a, b) { let c = a + b; return c; } f;";
        JSValue compiled = JS_Eval(ctx, fn_src, strlen(fn_src), "wire_fuzz.js",
                                   JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(compiled));
        size_t bc_len = 0;
        uint8_t *bc = JS_WriteObject(ctx, &bc_len, compiled, JS_WRITE_OBJ_BYTECODE);
        assert(bc != NULL && bc_len > 16);
        JS_FreeValue(ctx, compiled);

        /* Craft a minimal BC_TAG_FUNCTION_BYTECODE payload with negative LEB128 (0x80000000)
         * and huge cpool_count to ensure bc_get_leb128_int & size_t overflow checks reject it. */
        uint8_t bad_neg[] = {
            bc[0],                         /* BC_VERSION */
            0x00,                          /* atom_count = 0 */
            0x0c,                          /* BC_TAG_FUNCTION_BYTECODE */
            0x00,  0x00,                   /* flags u16 */
            0x00,                          /* is_strict_mode u8 */
            0x00,                          /* func_name atom */
            0x01,  0x01,                   /* arg_count=1, var_count=1 */
            0x01,  0x04,                   /* defined_arg_count=1, stack_size=4 */
            0x00,  0x00,                   /* var_ref_count=0, closure_var_count=0 */
            0x80,  0x80, 0x80, 0x80, 0x08, /* cpool_count = 0x80000000 (negative int!) */
            0x01,                          /* byte_code_len = 1 */
            0x00                           /* local_count = 0 */
        };
        JSValue r1 = JS_ReadObject(ctx, bad_neg, sizeof(bad_neg), JS_READ_OBJ_BYTECODE);
        assert(JS_IsException(r1));
        JS_FreeValue(ctx, JS_GetException(ctx));

        /* Huge positive cpool_count (0x10000000 * 16 = 4 GiB -> overflows int32 function_size). */
        uint8_t bad_ovf[] = {
            bc[0], 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01,
            0x01,  0x04, 0x00, 0x00, 0x80, 0x80, 0x80, 0x80, 0x01, /* cpool_count = 0x10000000 */
            0x01,  0x00};
        JSValue r2 = JS_ReadObject(ctx, bad_ovf, sizeof(bad_ovf), JS_READ_OBJ_BYTECODE);
        assert(JS_IsException(r2));
        JS_FreeValue(ctx, JS_GetException(ctx));

        /* Mismatched local_count = 1 when arg_count(2) + var_count(2) = 4. */
        uint8_t bad_locals[] = {
            bc[0], 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x02, 0x02,
            0x02,  0x04, 0x00, 0x00, 0x00, 0x01, 0x01 /* cpool=0, bc_len=1, local_count=1 != 4 */
        };
        JSValue r3 = JS_ReadObject(ctx, bad_locals, sizeof(bad_locals), JS_READ_OBJ_BYTECODE);
        assert(JS_IsException(r3));
        JS_FreeValue(ctx, JS_GetException(ctx));

        js_free(ctx, bc);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* F-01: JSON.parse must ignore LC_NUMERIC comma decimal separator. */
    {
        const char *saved_loc = setlocale(LC_NUMERIC, NULL);
        char saved_copy[128] = "C";
        if (saved_loc && strlen(saved_loc) < sizeof(saved_copy))
            strcpy(saved_copy, saved_loc);
        const char *comma_locales[] = {"de_DE.UTF-8", "fr_FR.UTF-8",         "de_DE.utf8",
                                       "fr_FR.utf8",  "German_Germany.1252", NULL};
        for (int i = 0; comma_locales[i]; i++) {
            if (setlocale(LC_NUMERIC, comma_locales[i]) != NULL)
                break;
        }
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(rt && ctx);
        /* Exercise repeated calls through the native JSON worker as well as
         * the portable parser under the host's decimal separator. */
        JSValue v = eval_val(ctx,
                             "(()=>{let r; for(let i=0;i<64;i++)"
                             "r=JSON.parse('{\"pi\":3.14159,\"neg\":-0.25,\"exp\":1.5e2}');"
                             "return r;})()",
                             "locale_json.js");
        assert(!JS_IsException(v));
        JSValue pi = JS_GetPropertyStr(ctx, v, "pi");
        JSValue neg = JS_GetPropertyStr(ctx, v, "neg");
        JSValue expv = JS_GetPropertyStr(ctx, v, "exp");
        double d_pi = 0, d_neg = 0, d_exp = 0;
        assert(JS_ToFloat64(ctx, &d_pi, pi) == 0 && fabs(d_pi - 3.14159) < 1e-12);
        assert(JS_ToFloat64(ctx, &d_neg, neg) == 0 && fabs(d_neg - (-0.25)) < 1e-12);
        assert(JS_ToFloat64(ctx, &d_exp, expv) == 0 && fabs(d_exp - 150.0) < 1e-12);
        JS_FreeValue(ctx, pi);
        JS_FreeValue(ctx, neg);
        JS_FreeValue(ctx, expv);
        JS_FreeValue(ctx, v);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        (void)setlocale(LC_NUMERIC, saved_copy);
    }
}

static int exo_len_proto_get_own_property(JSContext *ctx, JSPropertyDescriptor *desc,
                                          JSValueConst obj, JSAtom prop)
{
    (void)ctx;
    (void)desc;
    (void)obj;
    (void)prop;
    return 0;
}

static JSValue exo_len_proto_get_property(JSContext *ctx, JSValueConst obj, JSAtom atom,
                                          JSValueConst receiver)
{
    (void)obj;
    (void)receiver;
    JSAtom len_atom = JS_NewAtom(ctx, "length");
    bool is_len = (atom == len_atom);
    JS_FreeAtom(ctx, len_atom);
    if (is_len)
        return JS_NewInt32(ctx, 777);
    return JS_UNDEFINED;
}

static void test_length_cache_and_plain_indexed_get(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);

    /* Register a host exotic class whose prototype also carries an own JS_PROP_GETSET("length"). */
    static JSClassExoticMethods exo_methods = {
        .get_own_property = exo_len_proto_get_own_property,
        .get_property = exo_len_proto_get_property,
    };
    JSClassID exo_cid = 0;
    JS_NewClassID(rt, &exo_cid);
    JSClassDef exo_def;
    memset(&exo_def, 0, sizeof(exo_def));
    exo_def.class_name = "ExoticLenProto";
    exo_def.exotic = &exo_methods;
    assert(JS_NewClass(rt, exo_cid, &exo_def) == 0);

    JSContext *ctx1 = JS_NewContext(rt);
    JSContext *ctx2 = JS_NewContext(rt);
    assert(ctx1 && ctx2);

    JSValue exo_proto = JS_NewObjectClass(ctx1, exo_cid);
    assert(!JS_IsException(exo_proto));
    JSValue g1 = JS_GetGlobalObject(ctx1);
    assert(JS_SetPropertyStr(ctx1, g1, "__exoProto", exo_proto) >= 0);
    JS_FreeValue(ctx1, g1);

    const char *src1 =
        "function assertEq(a, b, m) { if (a !== b) throw new Error(m + ': ' + a + ' != ' + b); }\n"
        "function readLen(o) { let s = 0; for (let i = 0; i < 64; i++) s += o.length; return s; }\n"
        "function readEl(o, k) { let r; for (let i = 0; i < 64; i++) r = o[k]; return r; }\n"
        "function callEl(o, k) { let s = 0; for (let i = 0; i < 64; i++) s += o[k](); return s; }\n"
        /* 1. Nested static{} #private-in getter + plain-object integer keys */
        "const proto = {};\n"
        "class Box extends function(o) { return o; } {\n"
        "  #length;\n"
        "  constructor(o, n) { super(o); this.#length = n; }\n"
        "  static {\n"
        "    Object.defineProperty(proto, 'length', {\n"
        "      get: function() { if (#length in this) return this.#length; return -99; },\n"
        "      configurable: true\n"
        "    });\n"
        "  }\n"
        "}\n"
        "const o = Object.create(proto);\n"
        "for (let i = 0; i < 20; i++) o[i] = i * 10;\n"
        "new Box(o, 20);\n"
        "assertEq(readLen(o), 1280, 'initial #length');\n"
        "assertEq(readEl(o, 7), 70, 'initial o[7]');\n"
        "assertEq(readEl(o, 99), undefined, 'missing o[99]');\n"
        "const bad = Object.create(proto);\n"
        "assertEq(readLen(bad), -6336, 'no #length fallback');\n"
        /* 2. Prototype tamper: const int -> string */
        "Object.defineProperty(proto, 'length', { get() { return 42; }, configurable: true });\n"
        "assertEq(readLen(o), 2688, 'proto tampered const getter');\n"
        "Object.defineProperty(proto, 'length', { get() { return 'hi'; }, configurable: true });\n"
        "assertEq(o.length, 'hi', 'proto tampered string getter');\n"
        /* 3. Own length override, data prop, delete, setPrototypeOf */
        "Object.defineProperty(o, 'length', { get() { return 10; }, configurable: true });\n"
        "assertEq(readLen(o), 640, 'own const getter');\n"
        "Object.defineProperty(o, 'length', { value: 77, writable: true, configurable: true });\n"
        "assertEq(readLen(o), 4928, 'own data prop');\n"
        "delete o.length;\n"
        "assertEq(o.length, 'hi', 'after delete own length');\n"
        "const proto2 = { get length() { return 123; } };\n"
        "Object.setPrototypeOf(o, proto2);\n"
        "assertEq(readLen(o), 7872, 'after setPrototypeOf');\n"
        /* 4. Gate A-1 PoC 1: Two ordinary literals sharing the same hashed JSShape* */
        "const lit1 = { get length() { return 10; } };\n"
        "const lit2 = { get length() { return 999; } };\n"
        "assertEq(readLen(lit1), 640, 'PoC1 lit1');\n"
        "assertEq(readLen(lit2), 63936, 'PoC1 lit2 must not alias lit1');\n"
        /* 5. Gate A-1 PoC 2: In-place own getter redefinition with side effects */
        "let side = 0;\n"
        "const ownG = {};\n"
        "Object.defineProperty(ownG, 'length', { get() { return 10; }, configurable: true });\n"
        "assertEq(readLen(ownG), 640, 'PoC2 initial own getter');\n"
        "Object.defineProperty(ownG, 'length', { get() { side++; return 3; }, configurable: true });\n"
        "assertEq(readLen(ownG), 192, 'PoC2 replaced own getter value');\n"
        "assertEq(side, 64, 'PoC2 replaced own getter side effects');\n"
        "Object.defineProperty(ownG, 'length', { get() { side++; return 'str'; }, configurable: true });\n"
        "assertEq(ownG.length, 'str', 'PoC2 replaced own getter string');\n"
        "assertEq(side, 65, 'PoC2 replaced own getter string side effect');\n"
        /* 6. Host exotic prototype with own length getter must not be cached */
        "let exoHits = 0;\n"
        "Object.defineProperty(__exoProto, 'length', { get() { exoHits++; return 55; }, configurable: true });\n"
        "const childOfExo = Object.create(__exoProto);\n"
        "assertEq(readLen(childOfExo), 3520, 'exotic proto own getter value');\n"
        "assertEq(exoHits, 64, 'exotic proto own getter must not bypass');\n"
        /* 7. Plain-object integer accessor, method call (get_array_el2), Proxy, negative key */
        "let accHits = 0;\n"
        "Object.defineProperty(o, '3', { get() { accHits++; return 333; }, configurable: true });\n"
        "assertEq(readEl(o, 3), 333, 'integer accessor');\n"
        "assertEq(accHits, 64, 'integer accessor call count');\n"
        "const mobj = { 0: function() { return this.v; }, v: 9 };\n"
        "assertEq(callEl(mobj, 0), 576, 'plain object get_array_el2 method call');\n"
        "let pLen = 0, pEl = 0;\n"
        "const px = new Proxy(o, { get(t, k) { if (k === 'length') { pLen++; return 5; } pEl++; return 88; } });\n"
        "assertEq(readLen(px), 320, 'proxy length');\n"
        "assertEq(pLen, 64, 'proxy length trap count');\n"
        "assertEq(readEl(px, 2), 88, 'proxy el');\n"
        "assertEq(pEl, 64, 'proxy el trap count');\n"
        "o['-1'] = 999;\n"
        "assertEq(readEl(o, -1), 999, 'negative key');\n"
        /* 8. Float64 -> string dynamic transition on getter slot */
        "const fobj = { _l: 1.5 };\n"
        "Object.setPrototypeOf(fobj, { get length() { return this._l; } });\n"
        "assertEq(readLen(fobj), 96, 'float64 getter');\n"
        "fobj._l = 'str';\n"
        "assertEq(fobj.length, 'str', 'float64->string mutation');\n"
        /* 9. Borrowed leaf callback dispatch (map/filter) + negative const length getter */
        "const negProto = { get length() { return -5; } };\n"
        "const negItems = [Object.create(negProto), Object.create(negProto), Object.create(negProto)];\n"
        "assertEq(readLen(negItems[0]), -320, 'negative const length getter');\n"
        "assertEq(negItems[0].length === -5, true, 'negative const length strict_eq');\n"
        "assertEq(negItems.map(x => x.length).join(','), '-5,-5,-5', 'borrowed leaf length cache');\n"
        "const idxTbl = { 0: 11, 1: 22, 2: 33 };\n"
        "assertEq([0, 1, 2].map(i => idxTbl[i]).join(','), '11,22,33', 'borrowed leaf plain indexed get');\n"
        "42;\n";
    assert(eval_int32(ctx1, src1, "len_cache_soundness1.js") == 42);

    /* Verify JS_PurgePropertyIC + JS_FreeContext isolation */
    (void)JS_PurgePropertyIC(rt);
    assert(eval_int32(ctx1, "readLen(o);", "len_cache_post_purge.js") == 7872);
    JS_FreeContext(ctx1);

    const char *src2 =
        "const p = { get length() { return 7; } };\n"
        "const x = Object.create(p);\n"
        "function f(o) { let s = 0; for (let i = 0; i < 64; i++) s += o.length; return s; }\n"
        "f(x);\n";
    assert(eval_int32(ctx2, src2, "len_cache_soundness2.js") == 448);

    JS_FreeContext(ctx2);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static int borrowed_fusion_interrupt_cb(JSContext *ctx, void *opaque)
{
    int *counter = (int *)opaque;
    (void)ctx;
    if (counter && *counter > 0) {
        (*counter)--;
        return 0;
    }
    return 1;
}

static void test_borrowed_field_null_and_branch_fusion(void)
{
    F4TrackAlloc st = {0};
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    JSValue dda = JS_NewObject(ctx);
    assert(!JS_IsException(dda));
    JS_SetIsHTMLDDA(ctx, dda);
    JSValue global = JS_GetGlobalObject(ctx);
    assert(JS_SetPropertyStr(ctx, global, "__dda", dda) >= 0);
    JS_FreeValue(ctx, global);

    const char *src = "const cases = [\n"
                      "  [null,            1, 0, 1, 0, 0],\n"
                      "  [undefined,       1, 0, 0, 1, 0],\n"
                      "  [__dda,           1, 0, 0, 1, 0],\n"
                      "  [{ k: 1 },        0, 1, 0, 1, 1],\n"
                      "  [0,               0, 1, 0, 1, 0],\n"
                      "  [1,               0, 1, 0, 1, 1],\n"
                      "  [-1,              0, 1, 0, 1, 1],\n"
                      "  [false,           0, 1, 0, 1, 0],\n"
                      "  [true,            0, 1, 0, 1, 1],\n"
                      "  [0.0,             0, 1, 0, 1, 0],\n"
                      "  [-0.0,            0, 1, 0, 1, 0],\n"
                      "  [NaN,             0, 1, 0, 1, 0],\n"
                      "  [1.5,             0, 1, 0, 1, 1],\n"
                      "  ['',              0, 1, 0, 1, 0],\n"
                      "  ['abc',           0, 1, 0, 1, 1],\n"
                      "  ['rope_' + 'val', 0, 1, 0, 1, 1],\n"
                      "  [Symbol('s'),     0, 1, 0, 1, 1],\n"
                      "  [0n,              0, 1, 0, 1, 0],\n"
                      "  [1n,              0, 1, 0, 1, 1],\n"
                      "];\n"
                      "function fEq(o)   { if (o.v == null) return 1; return 0; }\n"
                      "function fNeq(o)  { if (o.v != null) return 1; return 0; }\n"
                      "function fSeq(o)  { if (o.v === null) return 1; return 0; }\n"
                      "function fSneq(o) { if (o.v !== null) return 1; return 0; }\n"
                      "function fBr(o)   { if (o.v) return 1; return 0; }\n"
                      "function fTrueLoopNull(o) {\n"
                      "  let n = 0;\n"
                      "  do { n++; if (n > 2) break; } while (o.v == null);\n"
                      "  return n === 3 ? 1 : 0;\n"
                      "}\n"
                      "function fTrueLoopSneq(o) {\n"
                      "  let n = 0;\n"
                      "  do { n++; if (n > 2) break; } while (o.v !== null);\n"
                      "  return n === 3 ? 1 : 0;\n"
                      "}\n"
                      "function fTrueLoopBr(o) {\n"
                      "  let n = 0;\n"
                      "  do { n++; if (n > 2) break; } while (o.v);\n"
                      "  return n === 3 ? 1 : 0;\n"
                      "}\n"
                      "function fChain(o) {\n"
                      "  let r = 0;\n"
                      "  if (o.a.v == null) r |= 1;\n"
                      "  if (o.a.v !== null) r |= 2;\n"
                      "  if (o.a.v) r |= 4;\n"
                      "  return r;\n"
                      "}\n"
                      "const box = { v: null };\n"
                      "const outer = { a: box };\n"
                      "let ok = 1;\n"
                      "for (let round = 0; round < 32; round++) {\n"
                      "  for (let i = 0; i < cases.length; i++) {\n"
                      "    const c = cases[i];\n"
                      "    box.v = c[0];\n"
                      "    if (fEq(box) !== c[1]) ok = 0;\n"
                      "    if (fNeq(box) !== c[2]) ok = 0;\n"
                      "    if (fSeq(box) !== c[3]) ok = 0;\n"
                      "    if (fSneq(box) !== c[4]) ok = 0;\n"
                      "    if (fBr(box) !== c[5]) ok = 0;\n"
                      "    if (fTrueLoopNull(box) !== c[1]) ok = 0;\n"
                      "    if (fTrueLoopSneq(box) !== c[4]) ok = 0;\n"
                      "    if (fTrueLoopBr(box) !== c[5]) ok = 0;\n"
                      "    const wantChain = c[1] | (c[4] << 1) | (c[5] << 2);\n"
                      "    if (fChain(outer) !== wantChain) ok = 0;\n"
                      "  }\n"
                      "}\n"
                      "ok;\n";
    assert(eval_int32(ctx, src, "borrowed_field_null_br.js") == 1);

    /* Verify backward fused null/truthy branches still honor interrupt handlers. */
    int countdown = 3;
    JS_SetInterruptHandler(rt, borrowed_fusion_interrupt_cb, &countdown);
    JSValue r1 = JS_Eval(ctx,
                         "(function(){ const b = { next: {} }; let c = 0; "
                         "do { c++; } while (b.next != null); return c; })()",
                         sizeof("(function(){ const b = { next: {} }; let c = 0; "
                                "do { c++; } while (b.next != null); return c; })()") -
                             1,
                         "borrowed_null_interrupt.js", JS_EVAL_TYPE_GLOBAL);
    assert(JS_IsException(r1));
    JS_FreeValue(ctx, JS_GetException(ctx));

    countdown = 3;
    JSValue r2 = JS_Eval(ctx,
                         "(function(){ const b = { flag: 1 }; let c = 0; "
                         "do { c++; } while (b.flag); return c; })()",
                         sizeof("(function(){ const b = { flag: 1 }; let c = 0; "
                                "do { c++; } while (b.flag); return c; })()") -
                             1,
                         "borrowed_br_interrupt.js", JS_EVAL_TYPE_GLOBAL);
    assert(JS_IsException(r2));
    JS_FreeValue(ctx, JS_GetException(ctx));
    JS_SetInterruptHandler(rt, NULL, NULL);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_ic_binding_list_and_proto_eviction(void)
{
    F4TrackAlloc st;
    memset(&st, 0, sizeof(st));
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx1 = JS_NewContext(rt);
    JSContext *ctx2 = JS_NewContext(rt);
    assert(ctx1 != NULL && ctx2 != NULL);

    /* 1. Multi-realm global binding cell isolation & repeated re-arm/invalidation */
    const char *realm_src =
        "globalThis.gA = 10; globalThis.gB = 20;\n"
        "function readGlobals() { return gA + gB; }\n"
        "let acc = 0;\n"
        "for (let i = 0; i < 32; i++) acc += readGlobals();\n"
        "if (acc !== 960) throw new Error('initial=' + acc);\n"
        "for (let i = 0; i < 64; i++) {\n"
        "  globalThis['dyn_' + i] = i;\n"
        "  if (readGlobals() !== 30) throw new Error('mid=' + i);\n"
        "}\n"
        "Object.defineProperty(globalThis, 'gA', { get() { return 100; }, configurable: true });\n"
        "if (readGlobals() !== 120) throw new Error('getter=' + readGlobals());\n"
        "120;\n";
    assert(eval_int32(ctx1, realm_src, "binding_realm1.js") == 120);
    assert(eval_int32(ctx2, realm_src, "binding_realm2.js") == 120);

    /* Mutate ctx1 globals again and verify ctx2 binding cells stay exact */
    assert(eval_int32(ctx1, "globalThis.extra1 = 1; readGlobals();", "binding_realm1_mut.js") ==
           120);
    assert(eval_int32(ctx2, "gB = 5; readGlobals();", "binding_realm2_check.js") == 105);

    /* 2. Hot-toggle binding_cell OFF -> allocate slab (bind_cap == 0) -> ON -> linear fallback */
    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.binding_cell = QJS_TURBO_OFF;
    assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    const char *toggle_src = "globalThis.tVal = 7;\n"
                             "function readToggle(o) { return o.x + tVal; }\n"
                             "const to = { x: 3 };\n"
                             "if (readToggle(to) !== 10) throw new Error('off');\n"
                             "10;\n";
    assert(eval_int32(ctx1, toggle_src, "binding_toggle_off.js") == 10);
    opts.binding_cell = QJS_TURBO_ON;
    assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    const char *toggle_on_src =
        "if (readToggle(to) !== 10) throw new Error('on1');\n"
        "if (readToggle(to) !== 10) throw new Error('on2');\n"
        "Object.defineProperty(globalThis, 'tVal', { get() { return 50; }, configurable: true });\n"
        "if (readToggle(to) !== 53) throw new Error('on_getter');\n"
        "53;\n";
    assert(eval_int32(ctx1, toggle_on_src, "binding_toggle_on.js") == 53);

    /* 3. Cross-realm function surviving context teardown (js_property_ic_context_free) */
    JSValue fn1 = JS_Eval(ctx1, "readGlobals", 11, "export_fn1.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(fn1));
    JSValue g2 = JS_GetGlobalObject(ctx2);
    assert(JS_SetPropertyStr(ctx2, g2, "foreignRead", fn1) >= 0);
    JS_FreeValue(ctx2, g2);
    JS_FreeContext(ctx1);
    assert(eval_int32(ctx2, "foreignRead();", "call_after_ctx1_free.js") == 120);

    /* 4. Prototype eviction: both >16 ways on one prototype (fallback path) and untouched protos */
    const char *proto_src =
        "function makeReaders(n) {\n"
        "  const fns = [];\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    fns.push(new Function('o', 'return o.p0 + o.p1 + ' + i + ';'));\n"
        "  }\n"
        "  return fns;\n"
        "}\n"
        "const readers = makeReaders(24);\n"
        "let total = 0;\n"
        "{\n"
        "  const sharedProto = { p0: 1, p1: 2 };\n"
        "  const inst = Object.create(sharedProto);\n"
        "  for (let i = 0; i < readers.length; i++) total += readers[i](inst);\n"
        "  /* Also create and drop many untouched prototypes (JS_TURBO_OBJ_IC_PROTO == 0) */\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    const u = { k: i };\n"
        "    Object.create(u);\n"
        "  }\n"
        "}\n"
        "total;\n";
    assert(eval_int32(ctx2, proto_src, "proto_evict_24.js") == 24 * 3 + (23 * 24) / 2);
    JS_RunGC(rt);
    /* Verify readers still work cleanly on a fresh prototype after eviction */
    assert(eval_int32(ctx2, "const np = { p0: 10, p1: 20 }; readers[0](Object.create(np));",
                      "proto_evict_reuse.js") == 30);

    JS_FreeContext(ctx2);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static int af_interrupt_immediate(JSContext *ctx, void *opaque)
{
    int *fired = (int *)opaque;
    (void)ctx;
    if (fired)
        (*fired)++;
    return 1;
}

static JSValue af_always_false_pred(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_FALSE;
}

static void test_array_find_interrupt_and_root_straightline(void)
{
    F4TrackAlloc st = {0};
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* 1. js_array_find double-free regression: C predicate ensures js_poll_interrupts
     * fires inside js_array_find after a previous iteration freed a refcount-1 val. */
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue pred = JS_NewCFunction(ctx, af_always_false_pred, "pred", 3);
    assert(!JS_IsException(pred));
    assert(JS_SetPropertyStr(ctx, global, "__af_pred", pred) >= 0);
    JS_FreeValue(ctx, global);

    const char *setup = "globalThis.__af_proxy = new Proxy({ length: 12000 }, {\n"
                        "  get(t, p) { return p === 'length' ? 12000 : { k: String(p) }; }\n"
                        "});\n"
                        "1;\n";
    assert(eval_int32(ctx, setup, "af_setup.js") == 1);

    const char *methods[4] = {
        "Array.prototype.find.call(__af_proxy, __af_pred);",
        "Array.prototype.findIndex.call(__af_proxy, __af_pred);",
        "Array.prototype.findLast.call(__af_proxy, __af_pred);",
        "Array.prototype.findLastIndex.call(__af_proxy, __af_pred);",
    };
    for (int i = 0; i < 4; i++) {
        int fired = 0;
        JS_SetInterruptHandler(rt, af_interrupt_immediate, &fired);
        JSValue r =
            JS_Eval(ctx, methods[i], strlen(methods[i]), "af_interrupt.js", JS_EVAL_TYPE_GLOBAL);
        JS_SetInterruptHandler(rt, NULL, NULL);
        assert(JS_IsException(r));
        assert(fired >= 1);
        JS_FreeValue(ctx, JS_GetException(ctx));
    }

    /* 2. Public JS_Call straightline closure filter + loopy closure parity. */
    const char *sl_src =
        "function makeStraight(base) {\n"
        "  function helper(x) { return x + base; }\n"
        "  return function(a, b) { return helper(a) + helper(b); };\n"
        "}\n"
        "function makeLoop(base) {\n"
        "  return function(n) {\n"
        "    let s = base;\n"
        "    for (let i = 0; i < n; i++) s += i;\n"
        "    return s;\n"
        "  };\n"
        "}\n"
        "function makeThrowing(tag) {\n"
        "  return function(x) { if (x < 0) throw new Error(tag); return x + 1; };\n"
        "}\n"
        "globalThis.__sl_fn = makeStraight(10);\n"
        "globalThis.__loop_fn = makeLoop(5);\n"
        "globalThis.__throw_fn = makeThrowing('boom');\n"
        "1;\n";
    assert(eval_int32(ctx, sl_src, "root_straightline.js") == 1);

    global = JS_GetGlobalObject(ctx);
    JSValue sl_fn = JS_GetPropertyStr(ctx, global, "__sl_fn");
    JSValue loop_fn = JS_GetPropertyStr(ctx, global, "__loop_fn");
    JSValue throw_fn = JS_GetPropertyStr(ctx, global, "__throw_fn");
    JS_FreeValue(ctx, global);

    for (int i = 0; i < 32; i++) {
        JSValue args[2] = {JS_NewInt32(ctx, i), JS_NewInt32(ctx, i + 1)};
        JSValue r = JS_Call(ctx, sl_fn, JS_UNDEFINED, 2, args);
        assert(!JS_IsException(r));
        int32_t v = 0;
        assert(JS_ToInt32(ctx, &v, r) == 0 && v == 2 * i + 21);
        JS_FreeValue(ctx, r);

        JSValue larg[1] = {JS_NewInt32(ctx, 10)};
        JSValue lr = JS_Call(ctx, loop_fn, JS_UNDEFINED, 1, larg);
        assert(!JS_IsException(lr));
        assert(JS_ToInt32(ctx, &v, lr) == 0 && v == 50);
        JS_FreeValue(ctx, lr);
    }

    JSValue neg[1] = {JS_NewInt32(ctx, -1)};
    JSValue tr = JS_Call(ctx, throw_fn, JS_UNDEFINED, 1, neg);
    assert(JS_IsException(tr));
    JS_FreeValue(ctx, JS_GetException(ctx));

    /* 3. Zero-closure straightline mutator, template/method helper call tree,
     * self-recursive guard, and read-only leaf IC warm-up parity. */
    const char *sl_ext_src =
        "globalThis.__presses = 0;\n"
        "globalThis.__press_mutator = () => globalThis.__presses++;\n"
        "const __PHOTOS = { a: 'imgA', b: 'imgB' };\n"
        "function __photoUrl(name, size = 'medium') {\n"
        "  return `https://example.test/${__PHOTOS[name]}?s=${size}`;\n"
        "}\n"
        "function __compact(n) {\n"
        "  return n >= 1000 ? `${(n / 1000).toFixed(1)}k` : String(n);\n"
        "}\n"
        "function __fibRec(n) {\n"
        "  return n < 2 ? n : __fibRec(n - 1) + __fibRec(n - 2);\n"
        "}\n"
        "const __fibClosure = (() => {\n"
        "  const f = (n) => (n < 2 ? n : f(n - 1) + f(n - 2));\n"
        "  return f;\n"
        "})();\n"
        "globalThis.__row_thunk = (() => {\n"
        "  let cur = { id: 0, name: 'a', views: 1500 };\n"
        "  return (id, views) => {\n"
        "    cur.id = id;\n"
        "    cur.views = views;\n"
        "    return `${__photoUrl(cur.name, 'small')}|${__compact(cur.views)}`;\n"
        "  };\n"
        "})();\n"
        "globalThis.__read_field_leaf = (o) => o.x;\n"
        "globalThis.__loop_mutator = (n) => {\n"
        "  const f = globalThis.__press_mutator;\n"
        "  let last = 0;\n"
        "  for (let i = 0; i < n; i++) last = f();\n"
        "  return last;\n"
        "};\n"
        "globalThis.__fib_check = () => __fibRec(12) + __fibClosure(12);\n"
        "globalThis.__leaf_obj = { x: 77 };\n"
        "1;\n";
    assert(eval_int32(ctx, sl_ext_src, "root_straightline_ext.js") == 1);

    global = JS_GetGlobalObject(ctx);
    JSValue press_fn = JS_GetPropertyStr(ctx, global, "__press_mutator");
    JSValue row_thunk = JS_GetPropertyStr(ctx, global, "__row_thunk");
    JSValue leaf_fn = JS_GetPropertyStr(ctx, global, "__read_field_leaf");
    JSValue leaf_obj = JS_GetPropertyStr(ctx, global, "__leaf_obj");
    JSValue loop_mut = JS_GetPropertyStr(ctx, global, "__loop_mutator");
    JSValue fib_check = JS_GetPropertyStr(ctx, global, "__fib_check");
    JS_FreeValue(ctx, global);

    for (int i = 0; i < 32; i++) {
        JSValue pr = JS_Call(ctx, press_fn, JS_UNDEFINED, 0, NULL);
        assert(!JS_IsException(pr));
        int32_t pv = -1;
        assert(JS_ToInt32(ctx, &pv, pr) == 0 && pv == i);
        JS_FreeValue(ctx, pr);

        JSValue rargs[2] = {JS_NewInt32(ctx, i), JS_NewInt32(ctx, (i & 1) ? 2500 : 420)};
        JSValue rr = JS_Call(ctx, row_thunk, JS_UNDEFINED, 2, rargs);
        assert(!JS_IsException(rr));
        const char *rs = JS_ToCString(ctx, rr);
        assert(rs != NULL);
        const char *want = (i & 1) ? "https://example.test/imgA?s=small|2.5k"
                                   : "https://example.test/imgA?s=small|420";
        assert(strcmp(rs, want) == 0);
        JS_FreeCString(ctx, rs);
        JS_FreeValue(ctx, rr);

        JSValue lr = JS_Call(ctx, leaf_fn, JS_UNDEFINED, 1, &leaf_obj);
        assert(!JS_IsException(lr));
        int32_t lv = 0;
        assert(JS_ToInt32(ctx, &lv, lr) == 0 && lv == 77);
        JS_FreeValue(ctx, lr);
    }

    /* Non-poisoning check: calling mutator from a native JS loop after C root calls. */
    JSValue lcnt = JS_NewInt32(ctx, 100);
    JSValue lres = JS_Call(ctx, loop_mut, JS_UNDEFINED, 1, &lcnt);
    assert(!JS_IsException(lres));
    int32_t last_press = 0;
    assert(JS_ToInt32(ctx, &last_press, lres) == 0 && last_press == 131);
    JS_FreeValue(ctx, lres);

    /* Self-recursive functions stay correct across both global and closure bindings. */
    JSValue fres = JS_Call(ctx, fib_check, JS_UNDEFINED, 0, NULL);
    assert(!JS_IsException(fres));
    int32_t fval = 0;
    assert(JS_ToInt32(ctx, &fval, fres) == 0 && fval == 288);
    JS_FreeValue(ctx, fres);

    JS_FreeValue(ctx, press_fn);
    JS_FreeValue(ctx, row_thunk);
    JS_FreeValue(ctx, leaf_fn);
    JS_FreeValue(ctx, leaf_obj);
    JS_FreeValue(ctx, loop_mut);
    JS_FreeValue(ctx, fib_check);

    /* 4. Small-heap startup growth (< 1 MiB) still reclaims cycles cleanly under Hybrid GC. */
    const char *small_gc_src = "(() => {\n"
                               "  function makeCycle() {\n"
                               "    const a = { tag: 'small-cycle' };\n"
                               "    const b = { peer: a };\n"
                               "    a.peer = b;\n"
                               "    return new WeakRef(a);\n"
                               "  }\n"
                               "  const wr = makeCycle();\n"
                               "  for (let i = 0; i < 4000; i++) {\n"
                               "    const x = { i, s: 'k' + i };\n"
                               "    const y = { x };\n"
                               "    x.y = y;\n"
                               "  }\n"
                               "  return wr.deref() === undefined ? 1 : 0;\n"
                               "})();\n";
    assert(eval_int32(ctx, small_gc_src, "small_heap_hybrid_gc.js") == 1);

    JS_FreeValue(ctx, sl_fn);
    JS_FreeValue(ctx, loop_fn);
    JS_FreeValue(ctx, throw_fn);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_purge_reclaims_rt_fast_cache_slots(void)
{
    F4TrackAlloc st = {0};
    JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
    assert(rt != NULL);
    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.property_ic_warmup = 1000; /* Prevent IC slab / mega-cache allocation. */
    assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);

    /* Populate lazy fast_cache_slots[] (string-key / string-atom / ctor / instanceof)
     * while property_ic_slab_count == 0 and property_ic_mega_cache == NULL. */
    const char *setup = "globalThis.__fc_probe = function(n) {\n"
                        "  const o = { a: 1, b: 2 };\n"
                        "  const k = 'k_' + n;\n"
                        "  o[k] = n + 3;\n"
                        "  const d = new Date(1700000000000 + n);\n"
                        "  return (d instanceof Date) ? o[k] : -1;\n"
                        "};\n"
                        "__fc_probe(0);\n";
    assert(eval_int32(ctx, setup, "fast_cache_purge_setup.js") == 3);

    JS_RunGC(rt);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.property_ic_slab_count == 0 && info.property_ic_bytes == 0);
    size_t before_purge = st.live_bytes;

    (void)JS_PurgePropertyIC(rt);
    JS_RunGC(rt);
    size_t after_purge = st.live_bytes;
    if (info.property_ic_compiled && info.property_ic_enabled)
        assert(before_purge > after_purge && (before_purge - after_purge) >= 4096u);
    assert(JS_PurgePropertyIC(rt) == 0);

    /* Re-run and re-purge: idle live bytes must return to exact after_purge baseline. */
    for (int i = 0; i < 4; i++)
        assert(eval_int32(ctx, "__fc_probe(0);", "fast_cache_purge_step.js") == 3);

    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_RunGC(rt);
    assert(st.live_bytes == after_purge);
    assert(JS_PurgePropertyIC(rt) == 0);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(st.live_allocs == 0 && st.live_bytes == 0);
}

static void test_qlzy_release_cb(void *opaque, const uint8_t *buf, size_t len)
{
    int *called = (int *)opaque;
    if (called && buf && len > 0)
        (*called)++;
}

/* Re-serialization materializes the lazy body without running it. */
static void check_lazy_regexp_rejection(JSContext *ctx, const uint8_t *buf, size_t len,
                                        const char *reason)
{
    int released = 0;
    JSValue root = QJS_ReadLazyBytecode(ctx, buf, len, test_qlzy_release_cb, &released, 0);
    assert(!JS_IsException(root));
    size_t size = 0;
    uint8_t *copy = QJS_WriteLazyBytecode(ctx, &size, root, 0);
    assert(copy == NULL && JS_HasException(ctx));
    JSValue exc = JS_GetException(ctx);
    const char *message = JS_ToCString(ctx, exc);
    assert(message && strstr(message, reason));
    JS_FreeCString(ctx, message);
    JS_FreeValue(ctx, exc);
    JS_FreeValue(ctx, root);
    assert(released == 1);
}

static void test_lazy_regexp_constants(JSContext *ctx)
{
    /* Keep one valid regexp in the pool while checking a different slot. */
    const char src[] = "[/aa/, /bb/]";
    JSValue compiled = JS_Eval(ctx, src, sizeof(src) - 1, "regexp.js", JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(compiled));
    size_t len = 0;
    uint8_t *buf = QJS_WriteLazyBytecode(ctx, &len, compiled,
                                         JS_WRITE_OBJ_STRIP_DEBUG | JS_WRITE_OBJ_STRIP_SOURCE);
    JS_FreeValue(ctx, compiled);
    assert(buf);

    /* Locate the short pattern and its bytecode by their writer-emitted tags. */
    enum { CP_STRING = 6, CP_REGEXP_BC = 7 };
    const uint8_t pattern[] = {CP_STRING, 2 << 1, 'b', 'b', CP_REGEXP_BC};
    size_t pos = 0;
    while (pos + sizeof(pattern) < len && memcmp(buf + pos, pattern, sizeof(pattern)) != 0)
        pos++;
    pos += sizeof(pattern);
    assert(pos < len);
    uint8_t size = buf[pos];
    assert(size > 0 && size < 64);

    buf[pos] = 0;
    check_lazy_regexp_rejection(ctx, buf, len, "invalid lazy regexp bytecode length");

    /* Preserve the bytes but give the slot the ordinary narrow string encoding. */
    buf[pos - 1] = CP_STRING;
    buf[pos] = (uint8_t)(size << 1);
    check_lazy_regexp_rejection(ctx, buf, len, "invalid lazy regexp constant");

    buf[pos - 1] = CP_REGEXP_BC;
    buf[pos] = size;
    JSValue root = JS_ReadObject(ctx, buf, len, JS_READ_OBJ_BYTECODE);
    js_free(ctx, buf);
    assert(!JS_IsException(root));
    JSValue value = JS_EvalFunction(ctx, root);
    assert(JS_IsArray(value));
    JS_FreeValue(ctx, value);

    /* Force OP_push_const rather than OP_push_const8 for the final regexp. */
    char wide[4096] = "[";
    size_t used = 1;
    for (int i = 0; i < 260; i++) {
        int n = snprintf(wide + used, sizeof(wide) - used, "'item%d',", i);
        assert(n > 0 && (size_t)n < sizeof(wide) - used);
        used += (size_t)n;
    }
    snprintf(wide + used, sizeof(wide) - used, "/end/][260].test('end')");
    compiled = JS_Eval(ctx, wide, strlen(wide), "wide.js", JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(compiled));
    buf = QJS_WriteLazyBytecode(ctx, &len, compiled, 0);
    JS_FreeValue(ctx, compiled);
    assert(buf);
    root = JS_ReadObject(ctx, buf, len, JS_READ_OBJ_BYTECODE);
    js_free(ctx, buf);
    assert(!JS_IsException(root));
    value = JS_EvalFunction(ctx, root);
    assert(JS_IsBool(value) && JS_ToBool(ctx, value) == 1);
    JS_FreeValue(ctx, value);
}

static void test_lazy_bytecode_roundtrip_and_execution(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    test_lazy_regexp_constants(ctx);

    const char *src = "(function() {\n"
                      "  function deadColdHelper(x) { return x * 999 + 'never_called'; }\n"
                      "  function restSpread(...xs) { return Math.max(10, ...xs); }\n"
                      "  function makeAdder(base) { let s = 1; return (y) => base + s + y - 1; }\n"
                      "  const box = { _v: 7, get v() { return this._v + 5; } };\n"
                      "  async function asyncStep(a) { return (await a) + 3; }\n"
                      "  globalThis.__qlzy_run = function() {\n"
                      "    const add4 = makeAdder(4);\n"
                      "    let acc = 0;\n"
                      "    for (let i = 0; i < 8; i++) {\n"
                      "      const o = {};\n"
                      "      o['k1'] = restSpread(i, add4(i));\n"
                      "      o['k2'] = box.v;\n"
                      "      const c = { ...o, ['k3']: i + 1 };\n"
                      "      acc += c.k1 + c.k2 + c.k3;\n"
                      "    }\n"
                      "    return acc;\n"
                      "  };\n"
                      "  globalThis.__qlzy_async = asyncStep;\n"
                      "  globalThis.__qlzy_dead = deadColdHelper;\n"
                      "})();\n";

    JSValue compiled =
        JS_Eval(ctx, src, strlen(src), "qlzy_roundtrip.js", JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(compiled));
    size_t qlzy_len = 0;
    uint8_t *qlzy_buf = QJS_WriteLazyBytecode(ctx, &qlzy_len, compiled, 0);
    assert(qlzy_buf != NULL && qlzy_len > 32);
    assert(qlzy_buf[0] == 'Q' && qlzy_buf[1] == 'B' && qlzy_buf[2] == 'C' && qlzy_buf[3] == '\0');

    /* Unified .qbc compatibility:
     * 1) JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY) emits QBC v2 ('QBC\0').
     * 2) Standard JS_ReadObject(..., JS_READ_OBJ_BYTECODE) transparently reads QBC v2 with an
     *    owned copy (caller may free buffer immediately) while keeping lazy materialization.
     * 3) JS_ReadObject(..., 0) without JS_READ_OBJ_BYTECODE must still reject QBC v2.
     * 4) QJS_ReadLazyBytecode() transparently loads legacy .qbc blobs and invokes release_fn once.
     * 5) JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY) on non-function objects
     *    falls through to standard wire format cleanly. */
    {
        size_t flag_qbc_len = 0;
        uint8_t *flag_qbc = JS_WriteObject(ctx, &flag_qbc_len, compiled,
                                           JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY);
        assert(flag_qbc != NULL && flag_qbc_len > 32);
        assert(flag_qbc[0] == 'Q' && flag_qbc[1] == 'B' && flag_qbc[2] == 'C' &&
               flag_qbc[3] == '\0');

        size_t legacy_qbc_len = 0;
        uint8_t *legacy_qbc = JS_WriteObject(ctx, &legacy_qbc_len, compiled, JS_WRITE_OBJ_BYTECODE);
        assert(legacy_qbc != NULL && legacy_qbc_len > 16);
        assert(legacy_qbc[0] != 'Q');

        JSRuntime *rt_compat = JS_NewRuntime();
        JSContext *ctx_compat = JS_NewContext(rt_compat);

        /* Security boundary: JS_ReadObject without JS_READ_OBJ_BYTECODE must reject QBC v2. */
        JSValue rejected = JS_ReadObject(ctx_compat, flag_qbc, flag_qbc_len, 0);
        assert(JS_IsException(rejected) && JS_HasException(ctx_compat));
        JS_FreeValue(ctx_compat, JS_GetException(ctx_compat));

        /* Transparent QBC v2 read via standard JS_ReadObject; immediately free caller's buffer. */
        uint8_t *tmp_qbc = (uint8_t *)malloc(flag_qbc_len);
        assert(tmp_qbc != NULL);
        memcpy(tmp_qbc, flag_qbc, flag_qbc_len);
        JSValue loaded = JS_ReadObject(ctx_compat, tmp_qbc, flag_qbc_len, JS_READ_OBJ_BYTECODE);
        free(tmp_qbc);
        assert(!JS_IsException(loaded));
        JSValue ev_compat = JS_EvalFunction(ctx_compat, loaded);
        assert(!JS_IsException(ev_compat));
        JS_FreeValue(ctx_compat, ev_compat);
        QJSLazyBytecodeStats st_compat = {0};
        QJS_GetLazyBytecodeStats(rt_compat, &st_compat);
        assert(st_compat.funcs_total >= 7u && st_compat.funcs_materialized < st_compat.funcs_total);
        assert(eval_int32(ctx_compat, "__qlzy_run()", "qbc_std_read.js") == 213);
        JS_FreeContext(ctx_compat);
        JS_FreeRuntime(rt_compat);

        /* Reverse compatibility: QJS_ReadLazyBytecode reads legacy .qbc and fires release_fn. */
        JSRuntime *rt_leg = JS_NewRuntime();
        JSContext *ctx_leg = JS_NewContext(rt_leg);
        int leg_released = 0;
        JSValue leg_fn = QJS_ReadLazyBytecode(ctx_leg, legacy_qbc, legacy_qbc_len,
                                              test_qlzy_release_cb, &leg_released, 0);
        assert(!JS_IsException(leg_fn) && leg_released == 1);
        JSValue ev_leg = JS_EvalFunction(ctx_leg, leg_fn);
        assert(!JS_IsException(ev_leg));
        JS_FreeValue(ctx_leg, ev_leg);
        assert(eval_int32(ctx_leg, "__qlzy_run()", "qbc_legacy_via_lazy.js") == 213);
        JS_FreeContext(ctx_leg);
        JS_FreeRuntime(rt_leg);

        /* Non-function object with QJS_WRITE_OBJ_LAZY falls through to standard wire format. */
        JSValue plain_obj = eval_val(ctx, "({ a: 42, b: 'ok' })", "qbc_plain_obj.js");
        size_t obj_len = 0;
        uint8_t *obj_buf =
            JS_WriteObject(ctx, &obj_len, plain_obj, JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY);
        assert(obj_buf != NULL && obj_len > 5 && obj_buf[0] != 'Q');
        JSValue obj_rt = JS_ReadObject(ctx, obj_buf, obj_len, JS_READ_OBJ_BYTECODE);
        assert(!JS_IsException(obj_rt));
        JSValue a_prop = JS_GetPropertyStr(ctx, obj_rt, "a");
        int32_t a_val = 0;
        assert(JS_ToInt32(ctx, &a_val, a_prop) == 0 && a_val == 42);
        JS_FreeValue(ctx, a_prop);
        JS_FreeValue(ctx, obj_rt);
        JS_FreeValue(ctx, plain_obj);
        js_free(ctx, obj_buf);

        js_free(ctx, flag_qbc);
        js_free(ctx, legacy_qbc);
    }
    JS_FreeValue(ctx, compiled);

    /* Execute in a fresh runtime to verify cross-runtime lazy atom/function materialization. */
    JSRuntime *rt2 = JS_NewRuntime();
    assert(rt2 != NULL);
    JSContext *ctx2 = JS_NewContext(rt2);
    assert(ctx2 != NULL);

    int released = 0;
    uint8_t *owned_copy = (uint8_t *)malloc(qlzy_len);
    assert(owned_copy != NULL);
    memcpy(owned_copy, qlzy_buf, qlzy_len);
    js_free(ctx, qlzy_buf);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);

    QJS_BeginStartupGCWindow(rt2, 8u * 1024u * 1024u);
    JSValue root_fn =
        QJS_ReadLazyBytecode(ctx2, owned_copy, qlzy_len, test_qlzy_release_cb, &released, 0);
    assert(!JS_IsException(root_fn));
    JSValue eval_res = JS_EvalFunction(ctx2, root_fn);
    assert(!JS_IsException(eval_res));
    JS_FreeValue(ctx2, eval_res);
    QJS_EndStartupGCWindow(rt2);

    QJSLazyBytecodeStats st_boot = {0};
    QJS_GetLazyBytecodeStats(rt2, &st_boot);
    assert(st_boot.funcs_total >= 7u);
    /* Uncalled closures (__qlzy_run, deadColdHelper, asyncStep, etc.) must remain lazy at boot! */
    assert(st_boot.funcs_materialized < st_boot.funcs_total);
    assert(released == 0);

    /* Expected sum over i=0..7: k1 = max(10, i, i+4) = [10,10,10,10,10,10,10,11] (sum=81),
     * k2 = 12 * 8 = 96, k3 = sum(1..8) = 36 => total = 213. */
    assert(eval_int32(ctx2, "__qlzy_run()", "qlzy_call.js") == 213);
    assert(eval_int32(ctx2, "let r = 0; __qlzy_async(9).then(v => { r = v; }); r;",
                      "qlzy_async_start.js") == 0);
    JSContext *pctx = NULL;
    while (JS_ExecutePendingJob(rt2, &pctx) > 0) {}
    QJSLazyBytecodeStats st_after = {0};
    QJS_GetLazyBytecodeStats(rt2, &st_after);
    /* deadColdHelper was never called, so materialized count must still be < funcs_total! */
    assert(st_after.funcs_materialized < st_after.funcs_total);

    /* Gate A-5: [].map(lazy_fn) must not prematurely materialize uncalled lazy_fn. */
    uint32_t mat_before_map = st_after.funcs_materialized;
    assert(eval_int32(ctx2, "[].map(__qlzy_dead).length", "qlzy_empty_map.js") == 0);
    QJSLazyBytecodeStats st_after_map = {0};
    QJS_GetLazyBytecodeStats(rt2, &st_after_map);
    assert(st_after_map.funcs_materialized == mat_before_map);
    assert(!JS_HasException(ctx2));

    /* Gate A-4: re-serializing an unmaterialized lazy stub (via QJS_WriteLazyBytecode and
     * JS_WriteObject) must materialize it instead of emitting a 0-byte empty function body. */
    {
        JSValue root2 = QJS_ReadLazyBytecode(ctx2, owned_copy, qlzy_len, NULL, NULL, 0);
        assert(!JS_IsException(root2));
        size_t qlzy2_len = 0;
        uint8_t *qlzy2 = QJS_WriteLazyBytecode(ctx2, &qlzy2_len, root2, 0);
        assert(qlzy2 != NULL && qlzy2_len >= qlzy_len / 2u);
        size_t qbc_len = 0;
        uint8_t *qbc = JS_WriteObject(ctx2, &qbc_len, root2, JS_WRITE_OBJ_BYTECODE);
        assert(qbc != NULL && qbc_len > 64);
        JS_FreeValue(ctx2, root2);

        JSRuntime *rt3 = JS_NewRuntime();
        JSContext *ctx3 = JS_NewContext(rt3);
        JSValue r_qlzy2 = QJS_ReadLazyBytecode(ctx3, qlzy2, qlzy2_len, NULL, NULL, 0);
        assert(!JS_IsException(r_qlzy2));
        JSValue ev2 = JS_EvalFunction(ctx3, r_qlzy2);
        assert(!JS_IsException(ev2));
        JS_FreeValue(ctx3, ev2);
        assert(eval_int32(ctx3, "__qlzy_run()", "qlzy_reserialize.js") == 213);
        assert(eval_int32(ctx3, "__qlzy_dead(2).length", "qlzy_dead_reserialize.js") == 16);
        JS_FreeContext(ctx3);
        JS_FreeRuntime(rt3);

        JSRuntime *rt4 = JS_NewRuntime();
        JSContext *ctx4 = JS_NewContext(rt4);
        JSValue r_qbc = JS_ReadObject(ctx4, qbc, qbc_len, JS_READ_OBJ_BYTECODE);
        assert(!JS_IsException(r_qbc));
        JSValue ev3 = JS_EvalFunction(ctx4, r_qbc);
        assert(!JS_IsException(ev3));
        JS_FreeValue(ctx4, ev3);
        assert(eval_int32(ctx4, "__qlzy_run()", "qbc_reserialize.js") == 213);
        assert(eval_int32(ctx4, "__qlzy_dead(2).length", "qbc_dead_reserialize.js") == 16);
        JS_FreeContext(ctx4);
        JS_FreeRuntime(rt4);

        js_free(ctx2, qlzy2);
        js_free(ctx2, qbc);
    }

    /* Gate A-3: corrupt body with bc_len == 0 or QLZY_CP_REGEXP_BC rlen == 0xffffffff must fail
     * cleanly with JS_IsException && JS_HasException and zero UAF under ENABLE_DUMPS. */
    {
        uint32_t func_count = (uint32_t)owned_copy[20] | ((uint32_t)owned_copy[21] << 8) |
                              ((uint32_t)owned_copy[22] << 16) | ((uint32_t)owned_copy[23] << 24);
        uint32_t func_dir_off = (uint32_t)owned_copy[24] | ((uint32_t)owned_copy[25] << 8) |
                                ((uint32_t)owned_copy[26] << 16) | ((uint32_t)owned_copy[27] << 24);
        assert(func_count >= 2u);
        uint32_t f1_body_off = (uint32_t)owned_copy[func_dir_off + 16u + 8u] |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 9u] << 8) |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 10u] << 16) |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 11u] << 24);
        uint32_t f1_body_len = (uint32_t)owned_copy[func_dir_off + 16u + 12u] |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 13u] << 8) |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 14u] << 16) |
                               ((uint32_t)owned_copy[func_dir_off + 16u + 15u] << 24);
        assert(f1_body_len >= 12u);

        /* Case A-3a: cpool_count = 1, bc_len = 0 */
        uint8_t *corrupt_bc0 = (uint8_t *)malloc(qlzy_len);
        assert(corrupt_bc0 != NULL);
        memcpy(corrupt_bc0, owned_copy, qlzy_len);
        corrupt_bc0[f1_body_off + 0] = 0; /* arg_count */
        corrupt_bc0[f1_body_off + 1] = 0; /* var_count */
        corrupt_bc0[f1_body_off + 2] = 1; /* stack_size */
        corrupt_bc0[f1_body_off + 3] = 0; /* var_ref_count */
        corrupt_bc0[f1_body_off + 4] = 1; /* cpool_count */
        corrupt_bc0[f1_body_off + 5] = 0; /* bc_len == 0 (invalid!) */
        corrupt_bc0[f1_body_off + 6] = 0; /* local_count */
        /* Function 1 is the immediately-invoked IIFE; corrupting it must fail cleanly during
         * JS_EvalFunction with JS_IsException && JS_HasException (no SEGV / no silent empty exc). */
        JSRuntime *rtc = JS_NewRuntime();
        JSContext *ctxc = JS_NewContext(rtc);
        JSValue r0 = QJS_ReadLazyBytecode(ctxc, corrupt_bc0, qlzy_len, NULL, NULL, 0);
        assert(!JS_IsException(r0));
        JSValue evc = JS_EvalFunction(ctxc, r0);
        assert(JS_IsException(evc) && JS_HasException(ctxc));
        JS_FreeValue(ctxc, JS_GetException(ctxc));
        JS_FreeContext(ctxc);
        JS_FreeRuntime(rtc);
        free(corrupt_bc0);

        /* Case A-3b: QLZY_CP_REGEXP_BC with rlen = 0xffffffff (negative cast UB / OOM). */
        uint8_t *corrupt_re = (uint8_t *)malloc(qlzy_len);
        assert(corrupt_re != NULL);
        memcpy(corrupt_re, owned_copy, qlzy_len);
        corrupt_re[f1_body_off + 0] = 0;    /* arg_count */
        corrupt_re[f1_body_off + 1] = 0;    /* var_count */
        corrupt_re[f1_body_off + 2] = 1;    /* stack_size */
        corrupt_re[f1_body_off + 3] = 0;    /* var_ref_count */
        corrupt_re[f1_body_off + 4] = 1;    /* cpool_count */
        corrupt_re[f1_body_off + 5] = 1;    /* bc_len */
        corrupt_re[f1_body_off + 6] = 0;    /* local_count */
        corrupt_re[f1_body_off + 7] = 7;    /* QLZY_CP_REGEXP_BC */
        corrupt_re[f1_body_off + 8] = 0xff; /* LEB128 0xffffffff */
        corrupt_re[f1_body_off + 9] = 0xff;
        corrupt_re[f1_body_off + 10] = 0xff;
        corrupt_re[f1_body_off + 11] = 0xff;
        corrupt_re[f1_body_off + 12] = 0x0f;
        JSRuntime *rtr = JS_NewRuntime();
        JSContext *ctxr = JS_NewContext(rtr);
        JSValue rr = QJS_ReadLazyBytecode(ctxr, corrupt_re, qlzy_len, NULL, NULL, 0);
        assert(!JS_IsException(rr));
        JSValue evr = JS_EvalFunction(ctxr, rr);
        assert(JS_IsException(evr) && JS_HasException(ctxr));
        JS_FreeValue(ctxr, JS_GetException(ctxr));
        JS_FreeContext(ctxr);
        JS_FreeRuntime(rtr);
        free(corrupt_re);

        /* Case A-3c: QLZY_CP_REGEXP_BC allocates a valid JSString then fails lre_prepare_bytecode
         * (exercises ENABLE_DUMPS rt->string_list unlinking on JS_FreeValue cleanup). */
        uint8_t *corrupt_re2 = (uint8_t *)malloc(qlzy_len);
        assert(corrupt_re2 != NULL);
        memcpy(corrupt_re2, owned_copy, qlzy_len);
        corrupt_re2[f1_body_off + 0] = 0; /* arg_count */
        corrupt_re2[f1_body_off + 1] = 0; /* var_count */
        corrupt_re2[f1_body_off + 2] = 1; /* stack_size */
        corrupt_re2[f1_body_off + 3] = 0; /* var_ref_count */
        corrupt_re2[f1_body_off + 4] = 1; /* cpool_count */
        corrupt_re2[f1_body_off + 5] = 1; /* bc_len */
        corrupt_re2[f1_body_off + 6] = 0; /* local_count */
        corrupt_re2[f1_body_off + 7] = 7; /* QLZY_CP_REGEXP_BC */
        corrupt_re2[f1_body_off + 8] = 2; /* rlen = 2 (< RE_HEADER_LEN -> fails lre_prepare) */
        corrupt_re2[f1_body_off + 9] = 0;
        corrupt_re2[f1_body_off + 10] = 0;
        JSRuntime *rtr2 = JS_NewRuntime();
        JSContext *ctxr2 = JS_NewContext(rtr2);
        JSValue rr2 = QJS_ReadLazyBytecode(ctxr2, corrupt_re2, qlzy_len, NULL, NULL, 0);
        assert(!JS_IsException(rr2));
        JSValue evr2 = JS_EvalFunction(ctxr2, rr2);
        assert(JS_IsException(evr2) && JS_HasException(ctxr2));
        JS_FreeValue(ctxr2, JS_GetException(ctxr2));
        JS_FreeContext(ctxr2);
        JS_FreeRuntime(rtr2);
        free(corrupt_re2);
    }

    /* Corrupt truncated buffer and obsolete QLZY magic must reject cleanly and invoke release_fn. */
    int bad_released = 0;
    uint8_t bad_buf[40] = {'Q', 'B', 'C', '\0', 2, 0, 0, 0};
    bad_buf[20] = 0xff;
    bad_buf[21] = 0xff;
    JSValue bad_fn = QJS_ReadLazyBytecode(ctx2, bad_buf, sizeof(bad_buf), test_qlzy_release_cb,
                                          &bad_released, 0);
    assert(JS_IsException(bad_fn) && bad_released == 1);
    JS_FreeValue(ctx2, JS_GetException(ctx2));

    int bad_magic_released = 0;
    uint8_t old_magic[40] = {'Q', 'L', 'Z', 'Y', 2, 0, 0, 0};
    JSValue bad_magic_fn = QJS_ReadLazyBytecode(ctx2, old_magic, sizeof(old_magic),
                                                test_qlzy_release_cb, &bad_magic_released, 0);
    assert(JS_IsException(bad_magic_fn) && bad_magic_released == 1);
    JS_FreeValue(ctx2, JS_GetException(ctx2));

    JS_FreeContext(ctx2);
    JS_FreeRuntime(rt2);
    assert(released == 1);
    free(owned_copy);
}

static void test_pr41_audit_regressions(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* Gate A-1: JS_FastIn must respect Object.setPrototypeOf(obj, null / Proxy). */
    const char *js_in =
        "(function() {\n"
        "  const o = { a: 1, tmp: 2 };\n"
        "  delete o.tmp;\n"
        "  const r1 = ('toString' in o);\n"
        "  Object.setPrototypeOf(o, null);\n"
        "  const r2 = ('toString' in o);\n"
        "  let hits = 0;\n"
        "  const p = new Proxy({}, { has() { hits++; return false; } });\n"
        "  Object.setPrototypeOf(o, p);\n"
        "  let r3 = false;\n"
        "  for (let i = 0; i < 5; i++) r3 = ('toString' in o);\n"
        "  return (r1 === true && r2 === false && hits === 5 && r3 === false) ? 1 : 0;\n"
        "})();\n";
    assert(eval_int32(ctx, js_in, "gate_a1_in.js") == 1);

    /* Gate A-2: JS_FastRest backward branch, Array.from IteratorClose & arguments.length. */
    const char *js_rest =
        "(function() {\n"
        "  const seen = [];\n"
        "  function sink(a, b) { seen.push(a + ':' + b); }\n"
        "  const loopRest = (...t) => {\n"
        "    let n = 0;\n"
        "    do { sink(...t); n++; } while (n < 2);\n"
        "  };\n"
        "  loopRest(42, 99);\n"
        "  if (seen.join('|') !== '42:99|42:99') return 0;\n"
        "  let closed1 = 0, closed2 = 0;\n"
        "  const aip = Object.getPrototypeOf([][Symbol.iterator]());\n"
        "  aip.return = function() { closed1++; return { done: true }; };\n"
        "  try { Array.from([1, 2, 3], () => { throw new Error('stop'); }); } catch (e) {}\n"
        "  delete aip.return;\n"
        "  try {\n"
        "    Array.from([1, 2, 3], (v, i) => {\n"
        "      if (i === 1) {\n"
        "        aip.return = function() { closed2++; return { done: true }; };\n"
        "        throw new Error('late');\n"
        "      }\n"
        "      return v;\n"
        "    });\n"
        "  } catch (e) {}\n"
        "  delete aip.return;\n"
        "  function growArgs() {\n"
        "    const a = arguments;\n"
        "    return Array.from(a, (v, i) => {\n"
        "      if (i === 0) { a.length = 4; a[2] = 30; a[3] = 40; }\n"
        "      return v;\n"
        "    });\n"
        "  }\n"
        "  const ga = growArgs(10, 20);\n"
        "  if (ga.length !== 4 || ga[0] !== 10 || ga[2] !== 30 || ga[3] !== 40) return 0;\n"
        "  /* Monkey-patching ArrayIterator.prototype.next in-place must invalidate iter cache. */\n"
        "  const origNext = aip.next;\n"
        "  let nextPatched = false;\n"
        "  try {\n"
        "    let n = 0;\n"
        "    aip.next = function() { return n++ ? { done: true } : { done: false, value: 777 }; };\n"
        "    const sp = [...[1, 2]];\n"
        "    nextPatched = (sp.length === 1 && sp[0] === 777);\n"
        "  } finally { aip.next = origNext; }\n"
        "  if (!nextPatched) return 0;\n"
        "  return (closed1 === 1 && closed2 === 1) ? 1 : 0;\n"
        "})();\n";
    assert(eval_int32(ctx, js_rest, "gate_a2_rest_from.js") == 1);

    /* Gate B-1: dyn_trans_shapes must not pin a closed JSContext across JS_FreeContext + JS_RunGC. */
    {
        JSContext *ctx_tmp = JS_NewContext(rt);
        assert(ctx_tmp != NULL);
        const char *js_dyn = "(function() {\n"
                             "  const big = new Array(40000).fill('payload_pin_check');\n"
                             "  globalThis.__big = big;\n"
                             "  let s = 0;\n"
                             "  for (let i = 0; i < 32; i++) {\n"
                             "    const o = {}; o['k_' + i] = i; s += o['k_' + i];\n"
                             "  }\n"
                             "  return s;\n"
                             "})();\n";
        assert(eval_int32(ctx_tmp, js_dyn, "gate_b1_ctx.js") == 496);
        JSMemoryUsage m_before = {0}, m_after = {0};
        JS_ComputeMemoryUsage(rt, &m_before);
        JS_FreeContext(ctx_tmp);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &m_after);
        assert(m_after.malloc_size + 256u * 1024u < m_before.malloc_size);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_capsid_density_absorption(void)
{
    /* 1. QJS_SetImmutableSource + standard wire JS_WRITE_OBJ_SOURCE_OFFSETS (script + ES module)
     *    + default wire backward compatibility + fail-closed tamper/truncation checks. */
    static const char kBundleSrc[] = "function hotAdd(a, b) {\n"
                                     "    return a + b;\n"
                                     "}\n"
                                     "function coldUnused(x) {\n"
                                     "    return x * x + 17;\n"
                                     "}\n"
                                     "function boomLine() {\n"
                                     "    throw new Error('exact-loc');\n"
                                     "}\n"
                                     "({ hotAdd, coldUnused, boomLine });\n";
    const size_t kBundleLen = sizeof(kBundleSrc) - 1;

    {
        JSRuntime *rt1 = JS_NewRuntime();
        assert(rt1 != NULL);
        QJS_SetImmutableSource(rt1, kBundleSrc, kBundleLen);
        JSContext *ctx1 = JS_NewContext(rt1);
        assert(ctx1 != NULL);

        JSValue compiled = JS_Eval(ctx1, kBundleSrc, kBundleLen, "bundle.js",
                                   JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(compiled));

        /* Standard wire with JS_WRITE_OBJ_SOURCE_OFFSETS (must be smaller than duplicating source) */
        size_t off_sz = 0, std_sz = 0;
        uint8_t *off_buf = JS_WriteObject(ctx1, &off_sz, compiled,
                                          JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_SOURCE_OFFSETS);
        uint8_t *std_buf = JS_WriteObject(ctx1, &std_sz, compiled, JS_WRITE_OBJ_BYTECODE);
        assert(off_buf != NULL && off_sz > 0);
        assert(std_buf != NULL && std_sz > 0);
        assert(off_sz < std_sz);

        /* Load into fresh runtime WITH QJS_SetImmutableSource */
        JSRuntime *rt2 = JS_NewRuntime();
        assert(rt2 != NULL);
        QJS_SetImmutableSource(rt2, kBundleSrc, kBundleLen);
        JSContext *ctx2 = JS_NewContext(rt2);
        assert(ctx2 != NULL);

        JSValue loaded = JS_ReadObject(ctx2, off_buf, off_sz, JS_READ_OBJ_BYTECODE);
        assert(!JS_IsException(loaded));
        JSValue exports = JS_EvalFunction(ctx2, loaded);
        assert(!JS_IsException(exports));
        JSValue hot_fn = JS_GetPropertyStr(ctx2, exports, "hotAdd");
        JSValue cold_fn = JS_GetPropertyStr(ctx2, exports, "coldUnused");
        JSValue s_hot = JS_ToString(ctx2, hot_fn);
        JSValue s_cold = JS_ToString(ctx2, cold_fn);
        const char *hot_cstr = JS_ToCString(ctx2, s_hot);
        const char *cold_cstr = JS_ToCString(ctx2, s_cold);
        assert(hot_cstr && strcmp(hot_cstr, "function hotAdd(a, b) {\n    return a + b;\n}") == 0);
        assert(cold_cstr &&
               strcmp(cold_cstr, "function coldUnused(x) {\n    return x * x + 17;\n}") == 0);
        JS_FreeCString(ctx2, hot_cstr);
        JS_FreeCString(ctx2, cold_cstr);
        JS_FreeValue(ctx2, s_hot);
        JS_FreeValue(ctx2, s_cold);
        JS_FreeValue(ctx2, hot_fn);
        JS_FreeValue(ctx2, cold_fn);

        /* Verify JS_ComputeMemoryUsage does not exceed physical malloc_count */
        JSMemoryUsage mu = {0};
        JS_ComputeMemoryUsage(rt2, &mu);
        assert(mu.memory_used_count <= mu.malloc_count);
        JS_FreeValue(ctx2, exports);

        /* Fail-closed without QJS_SetImmutableSource or with truncated RO source */
        JSRuntime *rt3 = JS_NewRuntime();
        assert(rt3 != NULL);
        JSContext *ctx3 = JS_NewContext(rt3);
        assert(ctx3 != NULL);
        JSValue bad1 = JS_ReadObject(ctx3, off_buf, off_sz, JS_READ_OBJ_BYTECODE);
        assert(JS_IsException(bad1));
        JSValue ex1 = JS_GetException(ctx3);
        assert(!JS_IsUndefined(ex1));
        JS_FreeValue(ctx3, ex1);

        QJS_SetImmutableSource(rt3, kBundleSrc, 16);
        JSValue bad2 = JS_ReadObject(ctx3, off_buf, off_sz, JS_READ_OBJ_BYTECODE);
        assert(JS_IsException(bad2));
        JSValue ex2 = JS_GetException(ctx3);
        assert(!JS_IsUndefined(ex2));
        JS_FreeValue(ctx3, ex2);

        /* Standard wire without SOURCE_OFFSETS still loads cleanly without RO source */
        QJS_SetImmutableSource(rt3, NULL, 0);
        JSValue ok_std = JS_ReadObject(ctx3, std_buf, std_sz, JS_READ_OBJ_BYTECODE);
        assert(!JS_IsException(ok_std));
        JSValue ok_res = JS_EvalFunction(ctx3, ok_std);
        assert(!JS_IsException(ok_res));
        JS_FreeValue(ctx3, ok_res);

        JS_FreeContext(ctx3);
        JS_FreeRuntime(rt3);
        JS_FreeContext(ctx2);
        JS_FreeRuntime(rt2);
        js_free(ctx1, off_buf);
        js_free(ctx1, std_buf);
        JS_FreeValue(ctx1, compiled);
        JS_FreeContext(ctx1);
        JS_FreeRuntime(rt1);
    }

    /* 2. ES Module round-trip with QJS_SetImmutableSource + JS_WRITE_OBJ_SOURCE_OFFSETS */
    {
        static const char kModSrc[] = "export function mul(a, b) {\n"
                                      "    return a * b;\n"
                                      "}\n"
                                      "globalThis.__modToString = mul.toString();\n"
                                      "globalThis.__modVal = mul(6, 7);\n";
        const size_t kModLen = sizeof(kModSrc) - 1;

        JSRuntime *rt1 = JS_NewRuntime();
        QJS_SetImmutableSource(rt1, kModSrc, kModLen);
        JSContext *ctx1 = JS_NewContext(rt1);
        JSValue mod = JS_Eval(ctx1, kModSrc, kModLen, "mod.mjs",
                              JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(mod));
        size_t msz = 0;
        uint8_t *mbuf =
            JS_WriteObject(ctx1, &msz, mod, JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_SOURCE_OFFSETS);
        assert(mbuf != NULL && msz > 0);

        JSRuntime *rt2 = JS_NewRuntime();
        QJS_SetImmutableSource(rt2, kModSrc, kModLen);
        JSContext *ctx2 = JS_NewContext(rt2);
        JSValue mloaded = JS_ReadObject(ctx2, mbuf, msz, JS_READ_OBJ_BYTECODE);
        assert(!JS_IsException(mloaded));
        JSValue mres = JS_EvalFunction(ctx2, mloaded);
        assert(!JS_IsException(mres));
        JS_FreeValue(ctx2, mres);
        assert(eval_int32(ctx2, "__modVal", "mcheck.js") == 42);
        JSValue mts = JS_Eval(ctx2, "__modToString", 13, "mcheck2.js", JS_EVAL_TYPE_GLOBAL);
        const char *mts_s = JS_ToCString(ctx2, mts);
        assert(mts_s && strcmp(mts_s, "function mul(a, b) {\n    return a * b;\n}") == 0);
        JS_FreeCString(ctx2, mts_s);
        JS_FreeValue(ctx2, mts);

        JS_FreeContext(ctx2);
        JS_FreeRuntime(rt2);
        js_free(ctx1, mbuf);
        JS_FreeValue(ctx1, mod);
        JS_FreeContext(ctx1);
        JS_FreeRuntime(rt1);
    }

    /* 3. QBC v2 + QJS_SetImmutableSource: cold Function.prototype.toString() works with
     *    ZERO cold function materialization + inline pc2line_buf + exact Error.stack line/col! */
    {
        JSRuntime *rt1 = JS_NewRuntime();
        QJS_SetImmutableSource(rt1, kBundleSrc, kBundleLen);
        JSContext *ctx1 = JS_NewContext(rt1);
        JSValue compiled = JS_Eval(ctx1, kBundleSrc, kBundleLen, "bundle_qbc.js",
                                   JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(compiled));

        size_t qbc_sz = 0;
        uint8_t *qbc_buf = JS_WriteObject(ctx1, &qbc_sz, compiled,
                                          JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY |
                                              JS_WRITE_OBJ_SOURCE_OFFSETS);
        assert(qbc_buf != NULL && qbc_sz >= 32u);
        assert(qbc_buf[0] == 'Q' && qbc_buf[1] == 'B' && qbc_buf[2] == 'C' && qbc_buf[3] == '\0');

        JSRuntime *rt2 = JS_NewRuntime();
        QJS_SetImmutableSource(rt2, kBundleSrc, kBundleLen);
        JSContext *ctx2 = JS_NewContext(rt2);
        JSValue root = QJS_ReadLazyBytecode(ctx2, qbc_buf, qbc_sz, NULL, NULL, 0);
        assert(!JS_IsException(root));
        /* Register another bundle before any children have been materialized. */
        QJS_SetImmutableSource(rt2, "next", 4);
        JSValue exports = JS_EvalFunction(ctx2, root);
        assert(!JS_IsException(exports));

        QJSLazyBytecodeStats st_before = {0}, st_after_tostr = {0}, st_after_call = {0};
        QJS_GetLazyBytecodeStats(rt2, &st_before);
        assert(st_before.funcs_total == 4u);
        assert(st_before.funcs_materialized == 1u); /* only top-level root */

        /* Calling coldUnused.toString() must NOT materialize coldUnused! */
        JSValue cold_fn = JS_GetPropertyStr(ctx2, exports, "coldUnused");
        JSValue cold_str = JS_ToString(ctx2, cold_fn);
        const char *cold_cstr = JS_ToCString(ctx2, cold_str);
        assert(cold_cstr &&
               strcmp(cold_cstr, "function coldUnused(x) {\n    return x * x + 17;\n}") == 0);
        QJS_GetLazyBytecodeStats(rt2, &st_after_tostr);
        assert(st_after_tostr.funcs_materialized == 1u);
        JS_FreeCString(ctx2, cold_cstr);
        JS_FreeValue(ctx2, cold_str);
        JS_FreeValue(ctx2, cold_fn);

        /* Calling boomLine() materializes it and preserves exact line + column via inline pc2line */
        JSValue boom_fn = JS_GetPropertyStr(ctx2, exports, "boomLine");
        JSValue boom_ret = JS_Call(ctx2, boom_fn, JS_UNDEFINED, 0, NULL);
        assert(JS_IsException(boom_ret));
        JSValue err = JS_GetException(ctx2);
        JSValue fname = JS_UNDEFINED;
        int eline = 0, ecol = -1;
        QJS_GetErrorSourceLocation(ctx2, err, &fname, &eline, &ecol);
        const char *fn_s = JS_ToCString(ctx2, fname);
        assert(fn_s && strcmp(fn_s, "bundle_qbc.js") == 0);
        assert(eline == 8);
        assert(ecol >= 0);
        JS_FreeCString(ctx2, fn_s);
        JS_FreeValue(ctx2, fname);
        JS_FreeValue(ctx2, err);
        JS_FreeValue(ctx2, boom_fn);

        QJS_GetLazyBytecodeStats(rt2, &st_after_call);
        assert(st_after_call.funcs_materialized == 2u);

        JSMemoryUsage mu2 = {0};
        JS_ComputeMemoryUsage(rt2, &mu2);
        assert(mu2.memory_used_count <= mu2.malloc_count);
        JS_FreeValue(ctx2, exports);

        /* Fail-closed when loading QBC v2 with SOURCE_OFFSETS into runtime without RO source */
        JSRuntime *rt3 = JS_NewRuntime();
        JSContext *ctx3 = JS_NewContext(rt3);
        JSValue fail_root = QJS_ReadLazyBytecode(ctx3, qbc_buf, qbc_sz, NULL, NULL, 0);
        assert(!JS_IsException(fail_root));
        /* Top-level root has source offset on stub OR child stub creation fails when evaluated */
        JSValue fail_eval = JS_EvalFunction(ctx3, fail_root);
        assert(JS_IsException(fail_eval));
        JSValue fex = JS_GetException(ctx3);
        assert(!JS_IsUndefined(fex));
        JS_FreeValue(ctx3, fex);

        JS_FreeContext(ctx3);
        JS_FreeRuntime(rt3);
        JS_FreeContext(ctx2);
        JS_FreeRuntime(rt2);
        js_free(ctx1, qbc_buf);
        JS_FreeValue(ctx1, compiled);
        JS_FreeContext(ctx1);
        JS_FreeRuntime(rt1);
    }

    /* 4. Inline JSArrayIteratorData (array/string iterators, own properties, growth, cycle GC,
     *    and JS_ComputeMemoryUsage parity). */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        const char *js_iter =
            "(function() {\n"
            "  const keep = [];\n"
            "  let sum = 0;\n"
            "  for (let i = 0; i < 400; i++) {\n"
            "    const a = [i, i + 1, i + 2];\n"
            "    for (const v of a) sum += v;\n"
            "    const it = a.values();\n"
            "    it.tag = i;\n"
            "    it.p1 = 'a'; it.p2 = 'b'; it.p3 = 'c'; it.p4 = 'd'; it.p5 = 'e';\n"
            "    const n1 = it.next();\n"
            "    if (n1.done || n1.value !== i || it.tag !== i || it.p5 !== 'e') return -1;\n"
            "    keep.push(it);\n"
            "  }\n"
            "  const sit = 'xyz'[Symbol.iterator]();\n"
            "  sit.extra = 99;\n"
            "  if (sit.next().value !== 'x' || sit.extra !== 99) return -2;\n"
            "  keep.push(sit);\n"
            "  /* Cyclic array <-> iterator reference collected by GC */\n"
            "  for (let i = 0; i < 100; i++) {\n"
            "    const cyc = [];\n"
            "    const cit = cyc.values();\n"
            "    cyc.push(cit);\n"
            "  }\n"
            "  globalThis.__keepIters = keep;\n"
            "  return sum > 0 ? 1 : 0;\n"
            "})();\n";
        assert(eval_int32(ctx, js_iter, "inline_iter.js") == 1);
        JSMemoryUsage mu = {0};
        JS_ComputeMemoryUsage(rt, &mu);
        assert(mu.memory_used_count <= mu.malloc_count);
        assert(eval_int32(ctx, "delete globalThis.__keepIters; 1;", "inline_iter_drop.js") == 1);
        JS_RunGC(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 5. QJS_SetAllowDynamicCode / QJS_GetAllowDynamicCode */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        assert(QJS_GetAllowDynamicCode(ctx) == true);
        assert(eval_int32(ctx, "eval('20 + 22')", "dyn_on.js") == 42);

        QJS_SetAllowDynamicCode(ctx, false);
        assert(QJS_GetAllowDynamicCode(ctx) == false);
        const char *js_dyn_off =
            "(function() {\n"
            "  function mustEvalError(fn) {\n"
            "    try { fn(); return false; } catch (e) { return e instanceof EvalError; }\n"
            "  }\n"
            "  if (eval(42) !== 42) return -1;\n"
            "  if (!mustEvalError(() => eval('1+1'))) return -2;\n"
            "  if (!mustEvalError(() => (0, eval)('1+1'))) return -3;\n"
            "  if (!mustEvalError(() => new Function('return 1'))) return -4;\n"
            "  if (!mustEvalError(() => Function('return 1'))) return -5;\n"
            "  const AF = (async function(){}).constructor;\n"
            "  const GF = (function*(){}).constructor;\n"
            "  const AGF = (async function*(){}).constructor;\n"
            "  if (!mustEvalError(() => AF('return 1'))) return -6;\n"
            "  if (!mustEvalError(() => GF('yield 1'))) return -7;\n"
            "  if (!mustEvalError(() => AGF('yield 1'))) return -8;\n"
            "  return 1;\n"
            "})();\n";
        assert(eval_int32(ctx, js_dyn_off, "dyn_off.js") == 1);

        QJS_SetAllowDynamicCode(ctx, true);
        assert(QJS_GetAllowDynamicCode(ctx) == true);
        assert(eval_int32(ctx, "(new Function('return 77'))()", "dyn_re_on.js") == 77);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 6. QJS_GetErrorSourceLocation: runtime, tampered stack, syntax error, stripped frame skip */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);

        /* Non-Error values return (undefined, 0, -1) */
        JSValue fn = JS_UNDEFINED;
        int ln = 99, col = 99;
        QJS_GetErrorSourceLocation(ctx, JS_NewInt32(ctx, 123), &fn, &ln, &col);
        assert(JS_IsUndefined(fn) && ln == 0 && col == -1);

        /* Runtime error with tampered err.stack */
        const char *js_err = "function outer() {\n"
                             "  const e = new TypeError('bad');\n"
                             "  e.stack = 'forged';\n"
                             "  return e;\n"
                             "}\n"
                             "outer();\n";
        JSValue err = JS_Eval(ctx, js_err, strlen(js_err), "app/main.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(err));
        QJS_GetErrorSourceLocation(ctx, err, &fn, &ln, &col);
        const char *fns = JS_ToCString(ctx, fn);
        assert(fns && strcmp(fns, "app/main.js") == 0);
        assert(ln == 2);
        assert(col >= 0);
        JS_FreeCString(ctx, fns);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, err);

        /* Syntax error capture */
        const char *js_syn = "const x = 1;\nconst y = @@@;\n";
        JSValue sres = JS_Eval(ctx, js_syn, strlen(js_syn), "bad_syntax.js", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsException(sres));
        JSValue serr = JS_GetException(ctx);
        QJS_GetErrorSourceLocation(ctx, serr, &fn, &ln, &col);
        fns = JS_ToCString(ctx, fn);
        assert(fns && strcmp(fns, "bad_syntax.js") == 0);
        assert(ln == 2);
        assert(col >= 0);
        JS_FreeCString(ctx, fns);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, serr);

        /* Stripped bootstrap frame skipped in favor of first debug-enabled caller frame */
        const char *boot_src =
            "globalThis.__strippedThrow = function() { throw new RangeError('boot'); };";
        JSValue bcomp = JS_Eval(ctx, boot_src, strlen(boot_src), "bootstrap.js",
                                JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(bcomp));
        size_t bsz = 0;
        uint8_t *bbuf = JS_WriteObject(ctx, &bsz, bcomp,
                                       JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_DEBUG |
                                           JS_WRITE_OBJ_STRIP_SOURCE);
        assert(bbuf != NULL);
        JS_FreeValue(ctx, bcomp);
        JSValue bload = JS_ReadObject(ctx, bbuf, bsz, JS_READ_OBJ_BYTECODE);
        js_free(ctx, bbuf);
        assert(!JS_IsException(bload));
        JSValue bres = JS_EvalFunction(ctx, bload);
        assert(!JS_IsException(bres));
        JS_FreeValue(ctx, bres);

        const char *user_src =
            "function userEntry() {\n  return __strippedThrow();\n}\nuserEntry();\n";
        JSValue ures =
            JS_Eval(ctx, user_src, strlen(user_src), "user_code.js", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsException(ures));
        JSValue uerr = JS_GetException(ctx);
        QJS_GetErrorSourceLocation(ctx, uerr, &fn, &ln, &col);
        fns = JS_ToCString(ctx, fn);
        assert(fns && strcmp(fns, "user_code.js") == 0);
        assert(ln == 2);
        assert(col >= 0);
        JS_FreeCString(ctx, fns);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, uerr);

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 7. Gate A-2 regression: QJS_SetImmutableSource(rt, NULL, 0) clear + multi-bundle rebind
     *    across 6 distinct RO spans (4 inline + 2 overflow) must never free RO pointers or
     *    corrupt JS_ComputeMemoryUsage during GC or JS_FreeRuntime. */
    {
        static const char kSpan0[] = "function f0(x) { return x + 0; } f0;";
        static const char kSpan1[] = "function f1(x) { return x + 1; } f1;";
        static const char kSpan2[] = "function f2(x) { return x + 2; } f2;";
        static const char kSpan3[] = "function f3(x) { return x + 3; } f3;";
        static const char kSpan4[] = "function f4(x) { return x + 4; } f4;";
        static const char kSpan5[] = "function f5(x) { return x + 5; } f5;";
        const char *spans[6] = {kSpan0, kSpan1, kSpan2, kSpan3, kSpan4, kSpan5};
        const size_t lens[6] = {sizeof(kSpan0) - 1, sizeof(kSpan1) - 1, sizeof(kSpan2) - 1,
                                sizeof(kSpan3) - 1, sizeof(kSpan4) - 1, sizeof(kSpan5) - 1};

        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSValue kept[6];
        for (int i = 0; i < 6; i++) {
            QJS_SetImmutableSource(rt, spans[i], lens[i]);
            JSValue comp = JS_Eval(ctx, spans[i], lens[i], "multi_ro.js",
                                   JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
            assert(!JS_IsException(comp));
            size_t sz = 0;
            uint8_t *buf =
                JS_WriteObject(ctx, &sz, comp, JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_SOURCE_OFFSETS);
            assert(buf != NULL && sz > 0);
            JS_FreeValue(ctx, comp);
            JSValue loaded = JS_ReadObject(ctx, buf, sz, JS_READ_OBJ_BYTECODE);
            js_free(ctx, buf);
            assert(!JS_IsException(loaded));
            kept[i] = JS_EvalFunction(ctx, loaded);
            assert(!JS_IsException(kept[i]));
        }
        /* Explicitly clear active mapping as documented in quickjs-turbo.h */
        QJS_SetImmutableSource(rt, NULL, 0);

        /* All 6 functions from earlier spans must retain exact toString() and memory accounting */
        for (int i = 0; i < 6; i++) {
            JSValue s = JS_ToString(ctx, kept[i]);
            const char *cs = JS_ToCString(ctx, s);
            char expected[64];
            snprintf(expected, sizeof(expected), "function f%d(x) { return x + %d; }", i, i);
            assert(cs && strcmp(cs, expected) == 0);
            JS_FreeCString(ctx, cs);
            JS_FreeValue(ctx, s);
        }
        JSMemoryUsage mu = {0};
        JS_ComputeMemoryUsage(rt, &mu);
        assert(mu.memory_used_count <= mu.malloc_count);

        /* Release half before GC and half at JS_FreeRuntime; neither may free RO pointers */
        for (int i = 0; i < 3; i++)
            JS_FreeValue(ctx, kept[i]);
        JS_RunGC(rt);
        for (int i = 3; i < 6; i++)
            JS_FreeValue(ctx, kept[i]);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 8. Gate A-3 regression: repeated OP_put_field non-resizing IC transition on fresh
     *    inline array iterators (must stay non-NULL p->prop even when QJS_VM_INSTRUMENT is ON). */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        const char *js_a3 = "(function() {\n"
                            "  let acc = 0;\n"
                            "  for (let i = 0; i < 64; i++) {\n"
                            "    const it = [i].values();\n"
                            "    it.tag = i;\n"
                            "    acc += it.tag + it.next().value;\n"
                            "  }\n"
                            "  return acc;\n"
                            "})();\n";
        assert(eval_int32(ctx, js_a3, "gate_a3_iter_ic.js") == 4032);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
}

static void test_lazy_bytecode_bounded_atom_prealloc(void)
{
    /* Build a lazy QBC v2 bundle containing 36,000 unique property atoms split across 36 lazy
     * functions (1,000 unique keys each) plus one small hot entry function. Verify that:
     * 1) Loading the bundle caps upfront atom_array/atom_hash preallocation (does not eagerly
     *    allocate/dirty tables for all 36,000 unmaterialized atoms), and
     * 2) Materializing > 8,192 atoms dynamically grows atom_array/atom_hash without error. */
    const int n_funcs = 36;
    const int keys_per_func = 1000;
    size_t cap = (size_t)n_funcs * (size_t)keys_per_func * 24u + 4096u;
    char *src = (char *)malloc(cap);
    assert(src != NULL);
    size_t pos = 0;
    pos += (size_t)snprintf(src + pos, cap - pos, "globalThis.__lazyFns = [\n");
    for (int f = 0; f < n_funcs; f++) {
        pos += (size_t)snprintf(src + pos, cap - pos, "function() { const o = {");
        for (int k = 0; k < keys_per_func; k++) {
            pos += (size_t)snprintf(src + pos, cap - pos, "k_%d_%d:%d,", f, k, k & 7);
        }
        pos += (size_t)snprintf(src + pos, cap - pos, "}; return o.k_%d_0 + o.k_%d_%d; },\n", f, f,
                                keys_per_func - 1);
    }
    pos += (size_t)snprintf(src + pos, cap - pos, "];\n42;\n");

    JSRuntime *rt1 = JS_NewRuntime();
    assert(rt1 != NULL);
    JSContext *ctx1 = JS_NewContext(rt1);
    assert(ctx1 != NULL);

    JSValue compiled = JS_Eval(ctx1, src, pos, "bounded_prealloc.js",
                               JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(compiled));
    free(src);

    size_t qbc_len = 0;
    uint8_t *qbc_buf = QJS_WriteLazyBytecode(ctx1, &qbc_len, compiled, 0);
    assert(qbc_buf != NULL && qbc_len > 40);
    uint8_t *owned_buf = (uint8_t *)malloc(qbc_len);
    assert(owned_buf != NULL);
    memcpy(owned_buf, qbc_buf, qbc_len);
    js_free(ctx1, qbc_buf);
    JS_FreeValue(ctx1, compiled);
    JS_FreeContext(ctx1);
    JS_FreeRuntime(rt1);

    JSRuntime *rt2 = JS_NewRuntime();
    assert(rt2 != NULL);
    JSContext *ctx2 = JS_NewContext(rt2);
    assert(ctx2 != NULL);

    JSMemoryUsage mu_before = {0}, mu_loaded = {0};
    JS_ComputeMemoryUsage(rt2, &mu_before);

    int released = 0;
    JSValue root =
        QJS_ReadLazyBytecode(ctx2, owned_buf, qbc_len, test_qlzy_release_cb, &released, 0);
    assert(!JS_IsException(root));
    JSValue ret = JS_EvalFunction(ctx2, root);
    assert(!JS_IsException(ret));
    int32_t iv = 0;
    assert(JS_ToInt32(ctx2, &iv, ret) == 0 && iv == 42);
    JS_FreeValue(ctx2, ret);

    QJSLazyBytecodeStats st = {0};
    QJS_GetLazyBytecodeStats(rt2, &st);
    assert(st.atoms_total >= (uint32_t)(n_funcs * keys_per_func));
    assert(st.atoms_interned < 64u);

    JS_ComputeMemoryUsage(rt2, &mu_loaded);
    /* Without the 8,192-atom prealloc cap, 36k+ atoms would allocate >600 KB for atom_array +
     * atom_hash alone on top of atom_cache (~144 KB). With the cap + paged atom_pages, total delta
     * stays well under 450 KB. */
    assert(mu_loaded.malloc_size > mu_before.malloc_size);
    assert((size_t)(mu_loaded.malloc_size - mu_before.malloc_size) < 450u * 1024u);
    assert(mu_loaded.memory_used_count <= mu_loaded.malloc_count);

    /* Now materialize 10 functions (10,000 unique atoms > 8,192 cap) to verify dynamic growth. */
    int32_t sum = eval_int32(ctx2,
                             "(function(){ let s = 0; for (let i = 0; i < 10; i++) s += "
                             "globalThis.__lazyFns[i](); return s; })()",
                             "bounded_prealloc_grow.js");
    assert(sum == 10 * ((keys_per_func - 1) & 7));

    QJS_GetLazyBytecodeStats(rt2, &st);
    assert(st.atoms_interned >= 10000u);

    JS_FreeContext(ctx2);
    JS_FreeRuntime(rt2);
    assert(released == 1);
    free(owned_buf);
}

static void test_lazy_bytecode_multi_entry_and_error_stack(void)
{
    /* Verify:
     * 1) Zero-copy pc2line + col_num preserves bit-for-bit identical Error.stack (line & column)
     *    even on minified single-line multi-column modules!
     * 2) QJS_WriteLazyBytecodeEntries + QJS_RetainLazyImage + QJS_NewLazyClosure lazily
     *    instantiates unreferenced module closures with zero eager closure/stub allocation. */
    const char *minified =
        "var __mods = []; function __d(fn) { __mods.push(fn); }\n"
        "/* pad prefix */ __d(function modAlpha(a) { function innerBoom(x) { if (x < 0) throw new Error('boom'); return x + 1; } return innerBoom(a); });\n"
        "__d(function modUnused(b) { return b * 999 + 'never_loaded_atom_xyz'; });\n";

    /* Reference Error.stack from direct JS_Eval */
    char ref_stack[512] = {0};
    {
        JSRuntime *rt_ref = JS_NewRuntime();
        JSContext *ctx_ref = JS_NewContext(rt_ref);
        JSValue r = JS_Eval(ctx_ref, minified, strlen(minified), "index.android.bundle",
                            JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(r));
        JS_FreeValue(ctx_ref, r);
        JSValue st_val = eval_val(
            ctx_ref,
            "globalThis.__mod0 = __mods[0];\n"
            "(function(){ try { __mod0(-1); } catch (e) { return String(e.stack); } return ''; })()",
            "caller.js");
        const char *s = JS_ToCString(ctx_ref, st_val);
        assert(s != NULL && strstr(s, "innerBoom") != NULL &&
               strstr(s, "index.android.bundle:2:") != NULL);
        snprintf(ref_stack, sizeof(ref_stack), "%s", s);
        JS_FreeCString(ctx_ref, s);
        JS_FreeValue(ctx_ref, st_val);
        JS_FreeContext(ctx_ref);
        JS_FreeRuntime(rt_ref);
    }

    /* Compile boot + captured closures into a single multi-entry QBC v2 image */
    size_t qbc_len = 0;
    uint8_t *owned_qbc = NULL;
    uint32_t fids[3] = {0};
    {
        JSRuntime *rt_w = JS_NewRuntime();
        JSContext *ctx_w = JS_NewContext(rt_w);
        JSValue r =
            JS_Eval(ctx_w, minified, strlen(minified), "index.android.bundle", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(r));
        JS_FreeValue(ctx_w, r);

        const char *boot_src = "globalThis.__loaded = {};\n\n\n";
        JSValue boot_bc = JS_Eval(ctx_w, boot_src, strlen(boot_src), "index.android.bundle",
                                  JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(boot_bc));

        JSValue mods_arr = eval_val(ctx_w, "__mods", "<get_mods>");
        JSValue fn0 = JS_GetPropertyUint32(ctx_w, mods_arr, 0);
        JSValue fn1 = JS_GetPropertyUint32(ctx_w, mods_arr, 1);
        assert(JS_IsFunction(ctx_w, fn0) && JS_IsFunction(ctx_w, fn1));

        JSValueConst entries[3] = {boot_bc, fn0, fn1};
        uint8_t *qbc = QJS_WriteLazyBytecodeEntries(ctx_w, &qbc_len, 3u, entries, fids, 0);
        assert(qbc != NULL && qbc_len > 32u);
        assert(fids[0] == 0u && fids[1] > 0u && fids[2] > fids[1]);

        owned_qbc = (uint8_t *)malloc(qbc_len);
        assert(owned_qbc != NULL);
        memcpy(owned_qbc, qbc, qbc_len);
        js_free(ctx_w, qbc);

        JS_FreeValue(ctx_w, fn1);
        JS_FreeValue(ctx_w, fn0);
        JS_FreeValue(ctx_w, mods_arr);
        JS_FreeValue(ctx_w, boot_bc);
        JS_FreeContext(ctx_w);
        JS_FreeRuntime(rt_w);
    }

    /* Load in a fresh runtime, retain image, instantiate ONLY fids[1], and compare Error.stack! */
    int released = 0;
    JSRuntime *rt2 = JS_NewRuntime();
    JSContext *ctx2 = JS_NewContext(rt2);
    JSValue root =
        QJS_ReadLazyBytecode(ctx2, owned_qbc, qbc_len, test_qlzy_release_cb, &released, 0);
    assert(!JS_IsException(root));
    QJSLazyImage *img = QJS_RetainLazyImage(ctx2, root);
    assert(img != NULL);

    JSValue ev = JS_EvalFunction(ctx2, root);
    assert(!JS_IsException(ev));
    JS_FreeValue(ctx2, ev);

    QJSLazyBytecodeStats st0 = {0};
    QJS_GetLazyBytecodeStats(rt2, &st0);
    assert(st0.funcs_materialized == 1u); /* Only boot_bc materialized! */

    JSValue mod0_fn = QJS_NewLazyClosure(ctx2, img, fids[1]);
    assert(JS_IsFunction(ctx2, mod0_fn));
    /* Gate B-2: QJS_RetainLazyImage also works on unmaterialized JS_TAG_OBJECT lazy closures */
    QJSLazyImage *img2 = QJS_RetainLazyImage(ctx2, mod0_fn);
    assert(img2 == img);
    QJS_ReleaseLazyImage(rt2, img2);

    JSValue global = JS_GetGlobalObject(ctx2);
    JS_SetPropertyStr(ctx2, global, "__mod0", mod0_fn);
    JS_FreeValue(ctx2, global);

    JSValue lazy_st_val = eval_val(
        ctx2,
        "\n(function(){ try { __mod0(-1); } catch (e) { return String(e.stack); } return ''; })()",
        "caller.js");
    const char *ls = JS_ToCString(ctx2, lazy_st_val);
    assert(ls != NULL);
    assert(strcmp(ls, ref_stack) == 0);
    JS_FreeCString(ctx2, ls);
    JS_FreeValue(ctx2, lazy_st_val);

    /* modUnused (fids[2]) was never instantiated or materialized! */
    QJSLazyBytecodeStats st1 = {0};
    QJS_GetLazyBytecodeStats(rt2, &st1);
    assert(st1.funcs_materialized == 3u); /* boot_bc + modAlpha + innerBoom; modUnused untouched! */
    assert(released == 0);

    QJS_ReleaseLazyImage(rt2, img);
    JS_FreeContext(ctx2);
    JS_FreeRuntime(rt2);
    assert(released == 1);
    free(owned_qbc);
}

static void test_pr45_audit_regressions(void)
{
    /* 1. Gate A-2: borrowed pc2line_buf must not inflate JS_ComputeMemoryUsage memory_used_count
     *    past physical malloc_count across 48 materialized lazy functions. */
    {
        char src[16384];
        size_t pos = 0;
        pos += (size_t)snprintf(src + pos, sizeof(src) - pos, "globalThis.__f = [\n");
        for (int i = 0; i < 48; i++) {
            pos += (size_t)snprintf(src + pos, sizeof(src) - pos,
                                    "function f%d(x) {\n  let y = x + %d;\n  return y * 2;\n},\n",
                                    i, i);
        }
        pos += (size_t)snprintf(src + pos, sizeof(src) - pos,
                                "];\nlet s = 0;\nfor (let i = 0; i < __f.length; i++) s += "
                                "__f[i](i);\ns;\n");

        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSValue comp =
            JS_Eval(ctx, src, pos, "gate_a2.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(comp));
        size_t qbc_len = 0;
        uint8_t *qbc = QJS_WriteLazyBytecode(ctx, &qbc_len, comp, 0);
        assert(qbc != NULL && qbc_len > 32);
        uint8_t *owned = (uint8_t *)malloc(qbc_len);
        assert(owned != NULL);
        memcpy(owned, qbc, qbc_len);
        js_free(ctx, qbc);
        JS_FreeValue(ctx, comp);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);

        int released = 0;
        rt = JS_NewRuntime();
        ctx = JS_NewContext(rt);
        JSValue root =
            QJS_ReadLazyBytecode(ctx, owned, qbc_len, test_qlzy_release_cb, &released, 0);
        assert(!JS_IsException(root));
        JSValue r = JS_EvalFunction(ctx, root);
        assert(!JS_IsException(r));
        JS_FreeValue(ctx, r);

        JSMemoryUsage mu = {0};
        JS_ComputeMemoryUsage(rt, &mu);
        assert(mu.js_func_count >= 48);
        assert(mu.js_func_pc2line_count == 0);
        assert(mu.js_func_pc2line_size == 0);
        assert(mu.memory_used_count <= mu.malloc_count);
        assert(mu.memory_used_size <= mu.malloc_size);

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(released == 1);
        free(owned);
    }

    /* 2. Gate A-4a & A-4b: reject capturing closures at write & read time, and guard NULL ctx. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSValue cap_fn =
            eval_val(ctx, "(function() { let k = 7; return function(x) { return x + k; }; })()",
                     "cap_closure.js");
        assert(JS_IsFunction(ctx, cap_fn));

        size_t sz = 123;
        assert(QJS_WriteLazyBytecode(ctx, &sz, cap_fn, 0) == NULL && sz == 0);
        assert(JS_HasException(ctx));
        JS_FreeValue(ctx, JS_GetException(ctx));

        JSValueConst entries[1] = {cap_fn};
        sz = 123;
        assert(QJS_WriteLazyBytecodeEntries(ctx, &sz, 1, entries, NULL, 0) == NULL && sz == 0);
        assert(JS_HasException(ctx));
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, cap_fn);

        /* Craft a QBC v2 image whose root_func_id points to a nested capturing child function
         * (closure_var_count == 1) and verify QJS_ReadLazyBytecode rejects it cleanly. */
        const char *nested_src =
            "function outer(a) { return function inner(b) { return a + b; }; } outer;";
        JSValue comp = JS_Eval(ctx, nested_src, strlen(nested_src), "nested_cap.js",
                               JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(comp));
        size_t qlen = 0;
        uint8_t *qbuf = QJS_WriteLazyBytecode(ctx, &qlen, comp, 0);
        assert(qbuf != NULL && qlen >= 32);
        uint8_t *crafted = (uint8_t *)malloc(qlen);
        assert(crafted != NULL);
        memcpy(crafted, qbuf, qlen);
        js_free(ctx, qbuf);
        JS_FreeValue(ctx, comp);

        /* func 0 = script, func 1 = outer, func 2 = inner (captures 'a'). Patch root_func_id = 2. */
        crafted[28] = 2;
        crafted[29] = 0;
        crafted[30] = 0;
        crafted[31] = 0;
        int released = 0;
        JSValue bad_root =
            QJS_ReadLazyBytecode(ctx, crafted, qlen, test_qlzy_release_cb, &released, 0);
        assert(JS_IsException(bad_root));
        assert(released == 1);
        assert(JS_HasException(ctx));
        JS_FreeValue(ctx, JS_GetException(ctx));
        free(crafted);

        /* Gate A-4b: NULL ctx must never dereference ctx in error paths */
        sz = 99;
        assert(QJS_WriteLazyBytecode(NULL, &sz, JS_UNDEFINED, 0) == NULL && sz == 0);
        assert(QJS_WriteLazyBytecodeEntries(NULL, &sz, 1, entries, NULL, 0) == NULL && sz == 0);
        assert(QJS_RetainLazyImage(NULL, JS_UNDEFINED) == NULL);
        assert(JS_IsException(QJS_NewLazyClosure(NULL, NULL, 0)));
        uint8_t dummy[8] = {'Q', 'B', 'C', 0, 2, 0, 0, 0};
        released = 0;
        assert(JS_IsException(
            QJS_ReadLazyBytecode(NULL, dummy, sizeof(dummy), test_qlzy_release_cb, &released, 0)));
        assert(released == 1);

        /* Gate B-2: legacy BC_VERSION .qbc returns NULL from QJS_RetainLazyImage */
        JSValue leg_comp =
            JS_Eval(ctx, "1 + 2", 5, "legacy.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(leg_comp));
        size_t leg_len = 0;
        uint8_t *leg_buf = JS_WriteObject(ctx, &leg_len, leg_comp, JS_WRITE_OBJ_BYTECODE);
        assert(leg_buf != NULL && leg_len > 0);
        JS_FreeValue(ctx, leg_comp);
        JSValue leg_loaded = QJS_ReadLazyBytecode(ctx, leg_buf, leg_len, NULL, NULL, 0);
        assert(!JS_IsException(leg_loaded));
        assert(QJS_RetainLazyImage(ctx, leg_loaded) == NULL);
        JS_FreeValue(ctx, leg_loaded);
        js_free(ctx, leg_buf);

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 3. Gate B-1: JS_ReadObject() owned heap-copy path must inline pc2line into st->payload and
     *    release the backing multi-hundred-KB QBC image copy immediately after materializing an
     *    escaping closure, while preserving exact Error.stack line & column! */
    {
        const size_t pad_len = 256u * 1024u;
        size_t src_cap = pad_len + 1024u;
        char *src = (char *)malloc(src_cap);
        assert(src != NULL);
        size_t pos = 0;
        pos += (size_t)snprintf(
            src + pos, src_cap - pos,
            "/* pad */ (function(){ globalThis.__esc = function escBoom() { throw new Error('esc'); };\n"
            "function neverCalled() { return '");
        memset(src + pos, 'A', pad_len);
        pos += pad_len;
        pos += (size_t)snprintf(src + pos, src_cap - pos, "'; }\nreturn 1; })();\n");

        JSRuntime *rt1 = JS_NewRuntime();
        JSContext *ctx1 = JS_NewContext(rt1);
        JSValue comp =
            JS_Eval(ctx1, src, pos, "gate_b1.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(comp));
        char b1_ref_stack[256] = {0};
        {
            JSValue r_ref = JS_Eval(ctx1, src, pos, "gate_b1.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(r_ref));
            JS_FreeValue(ctx1, r_ref);
            JSValue rs =
                eval_val(ctx1, "try { __esc(); } catch (e) { String(e.stack); }", "b1_call.js");
            const char *rcs = JS_ToCString(ctx1, rs);
            assert(rcs != NULL && strstr(rcs, "escBoom") != NULL &&
                   strstr(rcs, "gate_b1.js:1:") != NULL);
            snprintf(b1_ref_stack, sizeof(b1_ref_stack), "%s", rcs);
            JS_FreeCString(ctx1, rcs);
            JS_FreeValue(ctx1, rs);
        }
        free(src);
        size_t qbc_len = 0;
        uint8_t *qbc = QJS_WriteLazyBytecode(ctx1, &qbc_len, comp, 0);
        assert(qbc != NULL && qbc_len > pad_len);
        uint8_t *copy = (uint8_t *)malloc(qbc_len);
        assert(copy != NULL);
        memcpy(copy, qbc, qbc_len);
        js_free(ctx1, qbc);
        JS_FreeValue(ctx1, comp);
        JS_FreeContext(ctx1);
        JS_FreeRuntime(rt1);

        JSRuntime *rt2 = JS_NewRuntime();
        JSContext *ctx2 = JS_NewContext(rt2);
        JSMemoryUsage mu_base = {0}, mu_after = {0};
        JS_ComputeMemoryUsage(rt2, &mu_base);

        JSValue root = JS_ReadObject(ctx2, copy, qbc_len, JS_READ_OBJ_BYTECODE);
        free(copy);
        assert(!JS_IsException(root));
        JSValue r = JS_EvalFunction(ctx2, root);
        assert(!JS_IsException(r));
        JS_FreeValue(ctx2, r);

        /* Materialize escaping closure and check exact line:col Error.stack parity */
        JSValue st_val =
            eval_val(ctx2, "try { __esc(); } catch (e) { String(e.stack); }", "b1_call.js");
        const char *st_s = JS_ToCString(ctx2, st_val);
        assert(st_s != NULL && strcmp(st_s, b1_ref_stack) == 0);
        JS_FreeCString(ctx2, st_s);
        JS_FreeValue(ctx2, st_val);

        /* Run GC so unreferenced neverCalled stub is collected; escaping __esc must NOT pin the
         * >256 KiB heap-copied QBC buffer! */
        JS_RunGC(rt2);
        JS_ComputeMemoryUsage(rt2, &mu_after);
        assert(mu_after.memory_used_count <= mu_after.malloc_count);
        assert(mu_after.malloc_size > mu_base.malloc_size);
        assert((size_t)(mu_after.malloc_size - mu_base.malloc_size) < 128u * 1024u);

        JS_FreeContext(ctx2);
        JS_FreeRuntime(rt2);
    }
}

static uint32_t qbc_test_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void qbc_test_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void test_pr46_deep_audit_regressions(void)
{
    /* 1. P1-1: Truncated QBC v2 closure_var stub & vardefs body must not leak interned JSAtoms. */
    {
        JSRuntime *rt0 = JS_NewRuntime();
        JSContext *ctx0 = JS_NewContext(rt0);
        const char *src = "(function outer(uniqueParamAlpha46) {"
                          "  let uniqueLocalBeta46 = uniqueParamAlpha46 + 1;"
                          "  return function inner() { return uniqueLocalBeta46; };"
                          "})";
        JSValue bc = JS_Eval(ctx0, src, strlen(src), "pr46_leak.js",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(bc));
        size_t qbc_len = 0;
        uint8_t *qbc = QJS_WriteLazyBytecode(ctx0, &qbc_len, bc, JS_WRITE_OBJ_STRIP_DEBUG);
        assert(qbc != NULL && qbc_len > 64);
        uint8_t *orig = (uint8_t *)malloc(qbc_len);
        assert(orig != NULL);
        memcpy(orig, qbc, qbc_len);
        js_free(ctx0, qbc);
        JS_FreeValue(ctx0, bc);
        JS_FreeContext(ctx0);
        JS_FreeRuntime(rt0);

        uint32_t func_dir_off = qbc_test_rd32(orig + 24);
        for (int mode = 0; mode < 2; mode++) {
            uint8_t *mut = (uint8_t *)malloc(qbc_len);
            assert(mut != NULL);
            memcpy(mut, orig, qbc_len);
            if (mode == 0) {
                /* Truncate inner closure stub mid-closure_var table */
                uint32_t f2_stub_len = qbc_test_rd32(mut + func_dir_off + 32u + 4u);
                assert(f2_stub_len > 2u);
                qbc_test_wr32(mut + func_dir_off + 32u + 4u, f2_stub_len - 2u);
            } else {
                /* Truncate outer body after first vardef atom */
                uint32_t f1_body_off = qbc_test_rd32(mut + func_dir_off + 16u + 8u);
                mut[f1_body_off + 5u] = 1u;
                uint32_t atom_leb_len = (mut[f1_body_off + 7u] & 0x80u) ? 2u : 1u;
                qbc_test_wr32(mut + func_dir_off + 16u + 12u, 7u + atom_leb_len);
            }

            JSRuntime *rt = JS_NewRuntime();
            JSMemoryUsage mu0 = {0}, mu1 = {0};
            JS_ComputeMemoryUsage(rt, &mu0);
            JSContext *ctx = JS_NewContext(rt);
            JSValue root = QJS_ReadLazyBytecode(ctx, mut, qbc_len, NULL, NULL, 0);
            assert(!JS_IsException(root));
            JSValue outer_fn = JS_EvalFunction(ctx, root);
            assert(!JS_IsException(outer_fn));
            JSValue arg = JS_NewInt32(ctx, 1);
            JSValue res = JS_Call(ctx, outer_fn, JS_UNDEFINED, 1, &arg);
            assert(JS_IsException(res));
            JSValue ex = JS_GetException(ctx);
            JS_FreeValue(ctx, ex);
            JS_FreeValue(ctx, outer_fn);
            JS_FreeContext(ctx);
            JS_RunGC(rt);
            JS_ComputeMemoryUsage(rt, &mu1);
            assert(mu1.atom_count == mu0.atom_count);
            JS_FreeRuntime(rt);
            free(mut);
        }
        free(orig);
    }

    /* 2. P2-1: Zero-copy borrowed pc2line must not inflate JS_ComputeMemoryUsage above malloc_size.
     */
    {
        size_t cap = 256u * 1024u;
        char *js = (char *)malloc(cap);
        assert(js != NULL);
        size_t pos = 0;
        pos += (size_t)snprintf(js + pos, cap - pos, "(function bigBorrowedPc2line(x) {\n");
        for (int i = 0; i < 3500; i++)
            pos += (size_t)snprintf(js + pos, cap - pos, "  x = (x + %d) ^ %d;\n", i, i * 3);
        pos += (size_t)snprintf(js + pos, cap - pos, "  return x;\n})\n");
        assert(pos < cap);

        JSRuntime *rt0 = JS_NewRuntime();
        JSContext *ctx0 = JS_NewContext(rt0);
        JSValue bc = JS_Eval(ctx0, js, pos, "big_borrowed.js",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(bc));
        size_t qbc_len = 0;
        uint8_t *qbc = QJS_WriteLazyBytecode(ctx0, &qbc_len, bc, 0);
        assert(qbc != NULL && qbc_len > 32768u);
        uint8_t *ext_mmap = (uint8_t *)malloc(qbc_len);
        assert(ext_mmap != NULL);
        memcpy(ext_mmap, qbc, qbc_len);
        js_free(ctx0, qbc);
        JS_FreeValue(ctx0, bc);
        JS_FreeContext(ctx0);
        JS_FreeRuntime(rt0);

        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JSValue root = QJS_ReadLazyBytecode(ctx, ext_mmap, qbc_len, NULL, NULL, 0);
        assert(!JS_IsException(root));
        JSValue big_fn = JS_EvalFunction(ctx, root);
        assert(!JS_IsException(big_fn));
        JSValue arg = JS_NewInt32(ctx, 7);
        JSValue res = JS_Call(ctx, big_fn, JS_UNDEFINED, 1, &arg);
        assert(!JS_IsException(res));
        JS_FreeValue(ctx, res);

        JSMemoryUsage mu = {0};
        JS_ComputeMemoryUsage(rt, &mu);
        assert(mu.memory_used_count <= mu.malloc_count);
        assert(mu.memory_used_size <= mu.malloc_size);
        assert(mu.js_func_pc2line_count == 0);
        assert(mu.js_func_pc2line_size == 0);

        JS_FreeValue(ctx, big_fn);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        free(ext_mmap);
        free(js);
    }

    /* 3. P3-4b: JS_WRITE_OBJ_STRIP_SOURCE takes precedence over JS_WRITE_OBJ_SOURCE_OFFSETS. */
    {
        static const char kStripSpan[] =
            "function secretStrip46(a) { return a + 123; } secretStrip46;";
        for (int use_lazy = 0; use_lazy < 2; use_lazy++) {
            JSRuntime *rt = JS_NewRuntime();
            JSContext *ctx = JS_NewContext(rt);
            QJS_SetImmutableSource(rt, kStripSpan, sizeof(kStripSpan) - 1);
            JSValue bc = JS_Eval(ctx, kStripSpan, sizeof(kStripSpan) - 1, "strip_precedence.js",
                                 JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
            assert(!JS_IsException(bc));
            size_t sz = 0;
            int flags =
                JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_SOURCE | JS_WRITE_OBJ_SOURCE_OFFSETS;
            uint8_t *buf = use_lazy ? QJS_WriteLazyBytecode(ctx, &sz, bc, flags)
                                    : JS_WriteObject(ctx, &sz, bc, flags);
            assert(buf != NULL && sz > 0);
            JS_FreeValue(ctx, bc);

            uint8_t *raw = (uint8_t *)malloc(sz);
            assert(raw != NULL);
            memcpy(raw, buf, sz);
            js_free(ctx, buf);

            JSValue loaded = use_lazy ? QJS_ReadLazyBytecode(ctx, raw, sz, NULL, NULL, 0)
                                      : JS_ReadObject(ctx, raw, sz, JS_READ_OBJ_BYTECODE);
            assert(!JS_IsException(loaded));
            JSValue fn = JS_EvalFunction(ctx, loaded);
            assert(!JS_IsException(fn));
            JSValue s = JS_ToString(ctx, fn);
            const char *cs = JS_ToCString(ctx, s);
            assert(cs != NULL && strstr(cs, "return a + 123") == NULL);
            assert(strstr(cs, "[native code]") != NULL);
            JS_FreeCString(ctx, cs);
            JS_FreeValue(ctx, s);
            JS_FreeValue(ctx, fn);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            free(raw);
        }
    }
}

static void test_custom_alloc_fast_value_pools(void)
{
    /* 1. Validate flags bitmask rejection without mutating process or runtime state. */
    {
        QJSTurboOptions def_before, def_after, bad;
        QJS_GetTurboDefaults(&def_before);

        QJS_TurboOptionsInit(&bad);
        bad.flags = (1u << 30);
        assert(QJS_SetTurboDefaults(&bad) == -1);
        bad.flags = QJS_TURBO_OPT_FAST_POOLS_ON | QJS_TURBO_OPT_FAST_POOLS_OFF;
        assert(QJS_SetTurboDefaults(&bad) == -1);
        bad.flags = QJS_TURBO_OPT_FAST_POOLS_ON | QJS_TURBO_OPT_FAST_POOLS_DEFAULT;
        assert(QJS_SetTurboDefaults(&bad) == -1);
        bad.flags = QJS_TURBO_OPT_FAST_POOLS_OFF | QJS_TURBO_OPT_FAST_POOLS_DEFAULT;
        assert(QJS_SetTurboDefaults(&bad) == -1);

        QJS_GetTurboDefaults(&def_after);
        assert(def_after.flags == def_before.flags);

        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        bad.flags = (1u << 31);
        assert(JS_SetRuntimeTurboOptions(rt, &bad) == -1);
        bad.flags = QJS_TURBO_OPT_FAST_POOLS_ON | QJS_TURBO_OPT_FAST_POOLS_OFF;
        assert(JS_SetRuntimeTurboOptions(rt, &bad) == -1);
        JS_FreeRuntime(rt);
    }

    /* 2. Default policy: JS_NewRuntime() ON, JS_NewRuntime2() OFF. */
    {
        QJSTurboOptions reset;
        QJS_TurboOptionsInit(&reset);
        reset.flags = QJS_TURBO_OPT_FAST_POOLS_DEFAULT;
        assert(QJS_SetTurboDefaults(&reset) == 0);

        QJSTurboOptions got;
        QJS_GetTurboDefaults(&got);
        assert(got.flags == 0u);

        JSRuntime *rt_def = JS_NewRuntime();
        assert(rt_def != NULL);
        QJSTurboInfo info = {0};
        assert(QJS_GetTurboInfo(rt_def, &info) == 0);
        assert(info.fast_value_pools_enabled == 1u);
        JS_FreeRuntime(rt_def);

        F4TrackAlloc st;
        memset(&st, 0, sizeof(st));
        JSRuntime *rt_cust = JS_NewRuntime2(&f4_track_mf, &st);
        assert(rt_cust != NULL);
        memset(&info, 0, sizeof(info));
        assert(QJS_GetTurboInfo(rt_cust, &info) == 0);
        assert(info.fast_value_pools_enabled == 0u);
        JS_FreeRuntime(rt_cust);
        assert(st.live_allocs == 0 && st.live_bytes == 0);
    }

    /* 3. Process-wide opt-in via QJS_SetTurboDefaults(QJS_TURBO_OPT_FAST_POOLS_ON):
     * JS_NewRuntime2() custom allocator enables QJSFastValuePools, warm empty arenas,
     * pre-sized string/array/JSON buffers, and frees every allocation cleanly. */
    {
        QJSTurboOptions opts, got, noop;
        QJS_TurboOptionsInit(&opts);
        opts.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        assert(QJS_SetTurboDefaults(&opts) == 0);

        QJS_GetTurboDefaults(&got);
        assert(got.flags == QJS_TURBO_OPT_FAST_POOLS_ON);

        /* Passing flags == 0 must preserve the previously configured process default. */
        QJS_TurboOptionsInit(&noop);
        assert(noop.flags == 0u);
        assert(QJS_SetTurboDefaults(&noop) == 0);
        QJS_GetTurboDefaults(&got);
        assert(got.flags == QJS_TURBO_OPT_FAST_POOLS_ON);

        F4TrackAlloc st;
        memset(&st, 0, sizeof(st));
        JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
        assert(rt != NULL);
        QJSTurboInfo info = {0};
        assert(QJS_GetTurboInfo(rt, &info) == 0);
        assert(info.fast_value_pools_enabled == 1u);

        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);

        const char *workload =
            "(function() {"
            "  let total = 0;"
            "  /* ASCII 1-char pool + 2-digit small-int string pool */"
            "  for (let i = 0; i < 64; i++) {"
            "    let c = String.fromCharCode(65 + (i % 26));"
            "    let n = String(10 + (i % 90));"
            "    total += c.length + n.length;"
            "  }"
            "  /* BigInt pool across multiple limb lengths */"
            "  let bi = 1n << 70n;"
            "  for (let i = 0; i < 32; i++) bi = (bi + 3n) ^ (1n << 130n);"
            "  total += Number(bi & 255n);"
            "  /* Generator / iterator result shape cache + dynamic transition shapes */"
            "  function* gen() { for (let i = 0; i < 20; i++) yield i; }"
            "  for (let x of gen()) {"
            "    let o = {}; o['k' + (x & 3)] = x; o.b = x + 1; o.c = x + 2;"
            "    total += o.b;"
            "  }"
            "  /* String in-place concat grow + Array min-cap-4 + JSON pre-sized buffers */"
            "  let s = 'prefix_0123456789_0123456789';"
            "  for (let i = 0; i < 6; i++) s += '_chunk_' + i;"
            "  let arr = [];"
            "  for (let i = 0; i < 8; i++) arr.push(i);"
            "  let obj = { a: 1, b: 2, c: 3, d: 4, e: 5, f: s };"
            "  let j1 = JSON.stringify(obj);"
            "  let j2 = JSON.stringify(arr);"
            "  total += j1.length + j2.length;"
            "  /* Object.create(null) + RegExp compile cache */"
            "  for (let i = 0; i < 12; i++) {"
            "    let m = Object.create(null); m.v = i;"
            "    let re = new RegExp('item_' + (i & 3) + '\\\\d+', 'g');"
            "    total += m.v + (re.test('item_0123') ? 1 : 0);"
            "  }"
            "  /* Promises, reactions, and 2-arg jobs */"
            "  globalThis._fpAsyncSum = 0;"
            "  for (let i = 0; i < 24; i++) {"
            "    Promise.resolve(i).then(v => v + 1).then(v => { globalThis._fpAsyncSum += v; });"
            "  }"
            "  return total;"
            "})()";
        int32_t res = eval_int32(ctx, workload, "custom_alloc_fast_pools.js");
        assert(res > 0);

        JSContext *jctx = NULL;
        int jret;
        while ((jret = JS_ExecutePendingJob(rt, &jctx)) > 0)
            assert(jctx == ctx);
        assert(jret == 0);
        assert(eval_int32(ctx, "globalThis._fpAsyncSum", "check_async.js") == 300);

        /* Memory usage accounting must remain consistent with pooled allocations. */
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        assert(mu.malloc_count > 0 && mu.malloc_size > 0);
        assert(mu.memory_used_count <= mu.malloc_count);

        JS_RunGC(rt);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(st.live_allocs == 0 && st.live_bytes == 0);
    }

    /* 4. Process-wide OFF disables pools even on JS_NewRuntime(), and DEFAULT restores policy. */
    {
        QJSTurboOptions opts, got;
        QJS_TurboOptionsInit(&opts);
        opts.flags = QJS_TURBO_OPT_FAST_POOLS_OFF;
        assert(QJS_SetTurboDefaults(&opts) == 0);
        QJS_GetTurboDefaults(&got);
        assert(got.flags == QJS_TURBO_OPT_FAST_POOLS_OFF);

        QJSTurboInfo pinfo = {0};
        assert(QJS_GetTurboInfo(NULL, &pinfo) == 0);
        assert(pinfo.fast_value_pools_enabled == 0u);

        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        QJSTurboInfo info = {0};
        assert(QJS_GetTurboInfo(rt, &info) == 0);
        assert(info.fast_value_pools_enabled == 0u);
        JS_FreeRuntime(rt);

        QJS_TurboOptionsInit(&opts);
        opts.flags = QJS_TURBO_OPT_FAST_POOLS_DEFAULT;
        assert(QJS_SetTurboDefaults(&opts) == 0);
        QJS_GetTurboDefaults(&got);
        assert(got.flags == 0u);
        memset(&pinfo, 0, sizeof(pinfo));
        assert(QJS_GetTurboInfo(NULL, &pinfo) == 0);
        assert(pinfo.fast_value_pools_enabled == 1u);
    }

    /* 5. Per-runtime live toggling (OFF -> ON -> populate -> OFF drain -> ON -> DEFAULT)
     * on both custom and default allocators, keeping existing live JS values valid. */
    {
        F4TrackAlloc st;
        memset(&st, 0, sizeof(st));
        JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
        assert(rt != NULL);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);

        QJSTurboInfo info = {0};
        assert(QJS_GetTurboInfo(rt, &info) == 0);
        assert(info.fast_value_pools_enabled == 0u);

        QJSTurboOptions opt_on, opt_off, opt_def;
        QJS_TurboOptionsInit(&opt_on);
        opt_on.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        QJS_TurboOptionsInit(&opt_off);
        opt_off.flags = QJS_TURBO_OPT_FAST_POOLS_OFF;
        QJS_TurboOptionsInit(&opt_def);
        opt_def.flags = QJS_TURBO_OPT_FAST_POOLS_DEFAULT;

        assert(JS_SetRuntimeTurboOptions(rt, &opt_on) == 0);
        assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 1u);
        assert(
            eval_int32(
                ctx,
                "globalThis.heldA = String.fromCharCode(65);"
                "globalThis.held42 = String(42);"
                "(function(){ let s = 0; for (let i = 0; i < 20; i++)"
                "  s += String(10 + i).length + String.fromCharCode(65 + i).length; return s; })()",
                "toggle_populate.js") == 60);

        /* Keep each string live so allocator address reuse cannot fake a hit. */
        JSValue held = JS_ToString(ctx, JS_NewInt32(ctx, 42));
        JSValue hit = JS_ToString(ctx, JS_NewInt32(ctx, 42));
        assert(JS_IsString(held) && JS_IsString(hit));
#ifndef FORCE_GC_AT_MALLOC
        assert(JS_VALUE_GET_PTR(held) == JS_VALUE_GET_PTR(hit));
#endif
        JS_FreeValue(ctx, hit);
        JS_PurgePropertyIC(rt);
        assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 1u);
        JSValue fresh = JS_ToString(ctx, JS_NewInt32(ctx, 42));
        assert(JS_IsString(fresh) && JS_VALUE_GET_PTR(fresh) != JS_VALUE_GET_PTR(held));
        JS_SetMemoryLimit(rt, 32u * 1024 * 1024);
        assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 0u);
        assert(JS_SetRuntimeTurboOptions(rt, &opt_on) == 0);
        assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 0u);
        /* A capped runtime must return newly emptied arenas to the allocator. */
        size_t live_before = st.live_bytes;
        void *blocks[32];
        for (size_t i = 0; i < 32; i++) {
            blocks[i] = js_malloc_rt(rt, 480);
            assert(blocks[i]);
        }
        for (size_t i = 0; i < 32; i++)
            js_free_rt(rt, blocks[i]);
        assert(st.live_bytes <= live_before);
        JSValue capped = JS_ToString(ctx, JS_NewInt32(ctx, 42));
        JSValue again = JS_ToString(ctx, JS_NewInt32(ctx, 42));
        assert(JS_IsString(capped) && JS_IsString(again));
        assert(JS_VALUE_GET_PTR(capped) != JS_VALUE_GET_PTR(fresh));
        assert(JS_VALUE_GET_PTR(capped) != JS_VALUE_GET_PTR(again));
        JS_FreeValue(ctx, again);
        JS_FreeValue(ctx, capped);
        JS_FreeValue(ctx, fresh);
        JS_FreeValue(ctx, held);
        JS_SetMemoryLimit(rt, 0);
        assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 1u);

        /* Disable live: drains rt->fast_pools while preserving live JS references. */
        assert(JS_SetRuntimeTurboOptions(rt, &opt_off) == 0);
        assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 0u);
        assert(eval_int32(ctx, "(globalThis.heldA === 'A' && globalThis.held42 === '42') ? 1 : 0",
                          "toggle_held_ok.js") == 1);

        /* Re-enable, repopulate, then restore allocator-native default (OFF for JS_NewRuntime2). */
        assert(JS_SetRuntimeTurboOptions(rt, &opt_on) == 0);
        assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 1u);
        assert(eval_int32(ctx, "String(77).length + String.fromCharCode(90).length",
                          "toggle_repop.js") == 3);
        assert(JS_SetRuntimeTurboOptions(rt, &opt_def) == 0);
        assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 0u);

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(st.live_allocs == 0 && st.live_bytes == 0);

        /* Default runtime: DEFAULT restores ON after OFF. */
        JSRuntime *rt_def = JS_NewRuntime();
        assert(rt_def != NULL);
        assert(JS_SetRuntimeTurboOptions(rt_def, &opt_off) == 0);
        assert(QJS_GetTurboInfo(rt_def, &info) == 0 && info.fast_value_pools_enabled == 0u);
        assert(JS_SetRuntimeTurboOptions(rt_def, &opt_def) == 0);
        assert(QJS_GetTurboInfo(rt_def, &info) == 0 && info.fast_value_pools_enabled == 1u);
        JS_FreeRuntime(rt_def);
    }

    /* 6. OOM injection sweep with JS_NewRuntime2 + QJS_TURBO_OPT_FAST_POOLS_ON:
     * must never crash or leak when QJSFastValuePools or pooled objects hit OOM. */
    {
        for (size_t fail_at = 1; fail_at <= 48; fail_at++) {
            F4TrackAlloc st;
            memset(&st, 0, sizeof(st));
            JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
            assert(rt != NULL);
            QJSTurboOptions opt_on;
            QJS_TurboOptionsInit(&opt_on);
            opt_on.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
            assert(JS_SetRuntimeTurboOptions(rt, &opt_on) == 0);
            JSContext *ctx = JS_NewContext(rt);
            assert(ctx != NULL);

            st.fail_countdown = fail_at;
            const char *oom_js = "let a = String.fromCharCode(65) + String(42);"
                                 "let b = (1n << 70n) + 1n;"
                                 "let p = Promise.resolve(1).then(x => x + 1);"
                                 "JSON.stringify({a:1,b:2,c:3,d:4,e:5,f:a});";
            JSValue v = JS_Eval(ctx, oom_js, strlen(oom_js), "fp_oom.js", JS_EVAL_TYPE_GLOBAL);
            st.fail_countdown = 0;
            if (JS_IsException(v)) {
                JSValue ex = JS_GetException(ctx);
                JS_FreeValue(ctx, ex);
            } else {
                JS_FreeValue(ctx, v);
            }
            JSContext *jctx = NULL;
            while (JS_ExecutePendingJob(rt, &jctx) > 0) {}
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            assert(st.live_allocs == 0 && st.live_bytes == 0);
        }
    }

    /* 7. Non-final JS_FreeContext (JS_DupContext/JS_FreeContext refcount decrement, e.g.
     * rquickjs/Rust host bindings) must preserve live context state without tearing down
     * fast pools prematurely, while final JS_FreeContext still clears caches cleanly. */
    {
        F4TrackAlloc st;
        memset(&st, 0, sizeof(st));
        JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
        assert(rt != NULL);
        QJSTurboOptions opt_on;
        QJS_TurboOptionsInit(&opt_on);
        opt_on.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        assert(JS_SetRuntimeTurboOptions(rt, &opt_on) == 0);

        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);
        for (int i = 0; i < 16; i++) {
            JSContext *dup = JS_DupContext(ctx);
            assert(dup == ctx);
            assert(
                eval_int32(
                    dup,
                    "(function(){ let o = {}; o['k' + 1] = 10; o.b = 32; return o.k1 + o.b; })()",
                    "dup_ctx_fp.js") == 42);
            JS_FreeContext(dup);
        }
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        assert(st.live_allocs == 0 && st.live_bytes == 0);
    }

    /* 7b. PR #47 Gate B-1a: Final external JS_FreeContext(req_ctx) must evict req_ctx's
     * dyn_trans_shapes and iter_result_shape immediately so Hybrid Minor GC / QJS_RunGCIdle
     * collects the closed context in Young Gen without promoting its globalThis to Old Gen. */
    {
        for (int shape_kind = 0; shape_kind < 2; shape_kind++) {
            JSRuntime *rt = JS_NewRuntime();
            assert(rt != NULL);
            QJSTurboInfo tinfo = {0};
            assert(QJS_GetTurboInfo(rt, &tinfo) == 0);
            if (!tinfo.hybrid_gc_compiled) {
                JS_FreeRuntime(rt);
                continue;
            }
            JSContext *base_ctx = JS_NewContext(rt);
            assert(base_ctx != NULL);
            assert(eval_int32(
                       base_ctx,
                       "globalThis.__base = Array.from({length: 15000}, (_, i) => ({a: i, b: i + "
                       "1, c: i + 2, d: i + 3})); globalThis.__base.length;",
                       "b1a_base.js") == 15000);
            JS_RunGC(rt); /* Promote base_ctx (~5 MiB) into Old Generation */
#ifndef FORCE_GC_AT_MALLOC
            /* Keep req_ctx young until the idle collection below. */
            JS_SetGCThreshold(rt, 16u * 1024u * 1024u);
#endif

            JSContext *req_ctx = JS_NewContext(rt);
            assert(req_ctx != NULL);
            const char *req_js =
                shape_kind == 0
                    ? "globalThis.__req = new Array(25000).fill('short_lived_req_payload');"
                      "(function(){ let s = 0; for (let i = 0; i < 16; i++) { const o = {}; o['k' "
                      "+ i] = i; s += o['k' + i]; } return s; })()"
                    : "globalThis.__req = new Array(25000).fill('short_lived_req_payload');"
                      "(function(){ function* g(){ for (let i = 0; i < 16; i++) yield i; }"
                      " let s = 0; for (const x of g()) s += x; return s; })()";
            assert(eval_int32(req_ctx, req_js, "b1a_req.js") == 120);

            JSMemoryUsage mu_during = {0}, mu_after = {0};
            JS_ComputeMemoryUsage(rt, &mu_during);
            JS_FreeContext(req_ctx);
#ifdef FORCE_GC_AT_MALLOC
            /* Stress collections ignore the threshold and promote req_ctx during setup.
             * A minor collection cannot reclaim the resulting old-generation cycle. */
            JS_RunGC(rt);
#else
            QJS_RunGCIdle(rt, 10000u);
#endif
            JS_ComputeMemoryUsage(rt, &mu_after);
            assert(mu_after.malloc_size + 128u * 1024u < mu_during.malloc_size);

            /* Sibling base_ctx must remain completely intact. */
            assert(eval_int32(base_ctx, "globalThis.__base.length", "b1a_base_ok.js") == 15000);
            JS_FreeContext(base_ctx);
            JS_FreeRuntime(rt);
        }
    }

    /* 7c. PR #47 Gate B-1b: Non-final JS_FreeContext(dup) inside an active Wave G1.5 frame
     * must NOT drain hybrid_deferred_free_stack synchronously mid-frame. */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        QJSGCSchedulerConfig scfg;
        QJS_GCSchedulerConfigInit(&scfg);
        scfg.sync_free_budget = 64u;
        scfg.max_deferred_objs = 4096u;
        if (QJS_SetGCScheduler(rt, &scfg) == 0) {
            JSContext *ctx = JS_NewContext(rt);
            assert(ctx != NULL);
            assert(eval_int32(ctx,
                              "globalThis.__tree = Array.from({length: 600}, (_, i) => ({id: i, "
                              "child: {v: i * 2}})); 1;",
                              "b1b_setup.js") == 1);
            QJS_SetGCFrameMode(rt, 1);
            assert(eval_int32(ctx, "globalThis.__tree = null; 1;", "b1b_unmount.js") == 1);
            JSMemoryUsage mu_before = {0}, mu_after_dup = {0}, mu_after_idle = {0};
            JS_ComputeMemoryUsage(rt, &mu_before);

            JSContext *dup = JS_DupContext(ctx);
            assert(dup == ctx);
            JS_FreeContext(dup);
            JS_ComputeMemoryUsage(rt, &mu_after_dup);

            /* Non-final JS_FreeContext(dup) must keep deferred objects deferred (> 400 live). */
            assert(mu_after_dup.malloc_count + 32 > mu_before.malloc_count);

            QJS_SetGCFrameMode(rt, 0);
            assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
            JS_ComputeMemoryUsage(rt, &mu_after_idle);
            assert(mu_after_idle.malloc_count + 400 < mu_after_dup.malloc_count);

            JS_FreeContext(ctx);
        }
        JS_FreeRuntime(rt);
    }

#if !defined(__wasi__)
    /* 8. Environment variable fallback & PR #47 Gate B-2: QJS_TURBO_OPT_FAST_POOLS_DEFAULT
     * on JS_SetRuntimeTurboOptions must honor both process defaults and env overrides. */
    {
        QJSTurboOptions reset, opt_def, opt_off, opt_on;
        QJS_TurboOptionsInit(&reset);
        reset.flags = QJS_TURBO_OPT_FAST_POOLS_DEFAULT;
        QJS_TurboOptionsInit(&opt_def);
        opt_def.flags = QJS_TURBO_OPT_FAST_POOLS_DEFAULT;
        QJS_TurboOptionsInit(&opt_off);
        opt_off.flags = QJS_TURBO_OPT_FAST_POOLS_OFF;
        QJS_TurboOptionsInit(&opt_on);
        opt_on.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        assert(QJS_SetTurboDefaults(&reset) == 0);

        test_set_env_var("QJS_DISABLE_FAST_VALUE_POOLS", NULL);
        test_set_env_var("QJS_ENABLE_CUSTOM_ALLOC_FAST_POOLS", "1");
        {
            F4TrackAlloc st;
            memset(&st, 0, sizeof(st));
            JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
            assert(rt != NULL);
            QJSTurboInfo info = {0};
            assert(QJS_GetTurboInfo(rt, &info) == 0);
            assert(info.fast_value_pools_enabled == 1u);
            assert(JS_SetRuntimeTurboOptions(rt, &opt_off) == 0);
            assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 0u);
            assert(JS_SetRuntimeTurboOptions(rt, &opt_def) == 0);
            assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 1u);
            JS_FreeRuntime(rt);
            assert(st.live_allocs == 0 && st.live_bytes == 0);
        }

        /* PROBE_C1: QJS_DISABLE_FAST_VALUE_POOLS=1 must remain authoritative across DEFAULT. */
        test_set_env_var("QJS_DISABLE_FAST_VALUE_POOLS", "1");
        {
            JSRuntime *rt = JS_NewRuntime();
            assert(rt != NULL);
            QJSTurboInfo info = {0};
            assert(QJS_GetTurboInfo(rt, &info) == 0);
            assert(info.fast_value_pools_enabled == 0u);
            assert(JS_SetRuntimeTurboOptions(rt, &opt_def) == 0);
            assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 0u);
            JS_FreeRuntime(rt);
        }
        test_set_env_var("QJS_DISABLE_FAST_VALUE_POOLS", NULL);
        test_set_env_var("QJS_ENABLE_CUSTOM_ALLOC_FAST_POOLS", NULL);

        /* PROBE_C2: QJS_SetTurboDefaults(ON) must remain authoritative across DEFAULT. */
        assert(QJS_SetTurboDefaults(&opt_on) == 0);
        {
            F4TrackAlloc st;
            memset(&st, 0, sizeof(st));
            JSRuntime *rt = JS_NewRuntime2(&f4_track_mf, &st);
            assert(rt != NULL);
            QJSTurboInfo info = {0};
            assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 1u);
            assert(JS_SetRuntimeTurboOptions(rt, &opt_off) == 0);
            assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 0u);
            assert(JS_SetRuntimeTurboOptions(rt, &opt_def) == 0);
            assert(QJS_GetTurboInfo(rt, &info) == 0 && info.fast_value_pools_enabled == 1u);
            JS_FreeRuntime(rt);
            assert(st.live_allocs == 0 && st.live_bytes == 0);
        }
        assert(QJS_SetTurboDefaults(&reset) == 0);
    }
#endif
}

static int test_attr_dummy_init(JSContext *ctx, JSModuleDef *m)
{
    (void)ctx;
    (void)m;
    return 0;
}

static JSModuleDef *test_attr_module_loader(JSContext *ctx, const char *module_name, void *opaque,
                                            JSValueConst attributes)
{
    (void)opaque;
    (void)attributes;
    JSModuleDef *m = JS_NewCModule(ctx, module_name, test_attr_dummy_init);
    if (m)
        JS_AddModuleExport(ctx, m, "default");
    return m;
}

static int test_accept_import_attrs(JSContext *ctx, void *opaque, JSValueConst attributes)
{
    (void)ctx;
    (void)opaque;
    (void)attributes;
    return 0;
}

static void test_audit_2026_12_17_regressions(void)
{
    /* QJT-1217-02: Unmaterialized QBC v2 function .fileName / .lineNumber / .columnNumber
     * must materialize on demand and return identical values before and after first call. */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);

        const char *src = "\n\n\n         function innerLazy(a, b) { return a + b; }\n"
                          "globalThis.fn1 = innerLazy;\n"
                          "1;\n";
        JSValue bc = JS_Eval(ctx, src, strlen(src), "bundle.js",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(bc));
        size_t qbc_len = 0;
        uint8_t *qbc = QJS_WriteLazyBytecode(ctx, &qbc_len, bc, 0);
        assert(qbc != NULL && qbc_len > 0);
        JS_FreeValue(ctx, bc);

        uint8_t *buf = (uint8_t *)malloc(qbc_len);
        assert(buf != NULL);
        memcpy(buf, qbc, qbc_len);
        js_free(ctx, qbc);

        JSValue loaded = QJS_ReadLazyBytecode(ctx, buf, qbc_len, NULL, NULL, 0);
        assert(!JS_IsException(loaded));
        JSValue r = JS_EvalFunction(ctx, loaded);
        assert(!JS_IsException(r));
        JS_FreeValue(ctx, r);

        const char *check_before =
            "(fn1.fileName === 'bundle.js' && fn1.lineNumber === 4 && fn1.columnNumber === 10) ? "
            "1 : 0;";
        assert(eval_int32(ctx, check_before, "qjt_1217_02_before.js") == 1);
        assert(eval_int32(ctx, "fn1(19, 23);", "qjt_1217_02_call.js") == 42);
        assert(eval_int32(ctx, check_before, "qjt_1217_02_after.js") == 1);

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        free(buf);
    }

    /* QJT-1217-03 & QJT-1217-04: Error.stackTraceLimit = 0 / -1 must NOT suppress
     * QJS_GetErrorSourceLocation, and absent column must report -1 (not 0). */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);

        const char *js_zero_limit = "Error.stackTraceLimit = 0;\n"
                                    "function boom() {\n"
                                    "  throw new Error('fail');\n"
                                    "}\n"
                                    "try { boom(); } catch (e) { globalThis.caught0 = e; }\n"
                                    "Error.stackTraceLimit = -5;\n"
                                    "try { boom(); } catch (e) { globalThis.caughtNeg = e; }\n"
                                    "function helper() {\n"
                                    "  const err = {};\n"
                                    "  Error.captureStackTrace(err, helper);\n"
                                    "  return err;\n"
                                    "}\n"
                                    "globalThis.caughtCap = (function caller() {\n"
                                    "  const e = new Error('cap');\n"
                                    "  Error.captureStackTrace(e, helper);\n"
                                    "  return e;\n"
                                    "})();\n"
                                    "1;\n";
        assert(eval_int32(ctx, js_zero_limit, "app.js") == 1);

        const char *names[3] = {"caught0", "caughtNeg", "caughtCap"};
        const int expected_lines[3] = {3, 3, 14};
        JSValue global = JS_GetGlobalObject(ctx);
        for (int k = 0; k < 3; k++) {
            JSValue err = JS_GetPropertyStr(ctx, global, names[k]);
            assert(JS_IsObject(err));
            JSValue fn = JS_UNDEFINED;
            int line = 0, col = -99;
            QJS_GetErrorSourceLocation(ctx, err, &fn, &line, &col);
            assert(JS_IsString(fn));
            const char *cs = JS_ToCString(ctx, fn);
            assert(cs != NULL && strcmp(cs, "app.js") == 0);
            JS_FreeCString(ctx, cs);
            JS_FreeValue(ctx, fn);
            assert(line == expected_lines[k]);
            assert(col >= 0);
            JS_FreeValue(ctx, err);
        }

        /* Non-error / stripped source returns absent column == -1. */
        {
            JSValue fn = JS_UNDEFINED;
            int line = 99, col = 99;
            QJS_GetErrorSourceLocation(ctx, JS_UNDEFINED, &fn, &line, &col);
            assert(JS_IsUndefined(fn) && line == 0 && col == -1);
        }

        JS_FreeValue(ctx, global);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* QJT-1217-05: QJS_GetLazyBytecodeStats must preserve funcs_materialized <= funcs_total
     * across repeated QJS_NewLazyClosure calls, and roll back atoms_interned on load failure. */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        JSContext *ctx = JS_NewContext(rt);
        assert(ctx != NULL);

        const char *src = "function f1(x){return x+1;} function f2(x){return x+2;}\n"
                          "function f3(x){return x+3;} function f4(x){return x+4;}\n"
                          "f1(1) + f2(2);\n";
        JSValue root_bc = JS_Eval(ctx, src, strlen(src), "stats5.js",
                                  JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        JSValue entry_bc =
            JS_Eval(ctx, "(function e(x){ return x * 3; })", 32, "entry.js", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(root_bc) && !JS_IsException(entry_bc));

        JSValueConst entries[2] = {root_bc, entry_bc};
        uint32_t ids[2] = {0, 0};
        size_t qbc_len = 0;
        uint8_t *qbc = QJS_WriteLazyBytecodeEntries(ctx, &qbc_len, 2u, entries, ids, 0);
        assert(qbc != NULL && qbc_len > 0);
        JS_FreeValue(ctx, root_bc);
        JS_FreeValue(ctx, entry_bc);

        uint8_t *buf = (uint8_t *)malloc(qbc_len);
        assert(buf != NULL);
        memcpy(buf, qbc, qbc_len);
        js_free(ctx, qbc);

        JSValue loaded = QJS_ReadLazyBytecode(ctx, buf, qbc_len, NULL, NULL, 0);
        assert(!JS_IsException(loaded));
        QJSLazyImage *img = QJS_RetainLazyImage(ctx, loaded);
        assert(img != NULL);

        /* Instantiate and run the same entry func_id 5 times. */
        for (int i = 0; i < 5; i++) {
            JSValue cl = QJS_NewLazyClosure(ctx, img, ids[1]);
            assert(!JS_IsException(cl));
            JSValue arg = JS_NewInt32(ctx, 14);
            JSValue out = JS_Call(ctx, cl, JS_UNDEFINED, 1, &arg);
            int32_t iv = 0;
            assert(!JS_IsException(out) && JS_ToInt32(ctx, &iv, out) == 0 && iv == 42);
            JS_FreeValue(ctx, out);
            JS_FreeValue(ctx, arg);
            JS_FreeValue(ctx, cl);
        }

        JSValue r = JS_EvalFunction(ctx, loaded);
        assert(!JS_IsException(r));
        JS_FreeValue(ctx, r);

        QJSLazyBytecodeStats st;
        QJS_GetLazyBytecodeStats(rt, &st);
        assert(st.funcs_total > 0);
        assert(st.funcs_materialized <= st.funcs_total);
        assert(st.atoms_interned <= st.atoms_total);

        QJS_ReleaseLazyImage(rt, img);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);

        /* Failure rollback: serialize a named closure whose func_name interns 1 atom, then
         * corrupt stub flags (has_source_offset without has_debug_info) so stub validation
         * fails AFTER qlzy_get_atom() incremented atoms_interned; stats must roll back to 0. */
        {
            F4TrackAlloc tst;
            memset(&tst, 0, sizeof(tst));
            JSRuntime *rt2 = JS_NewRuntime2(&f4_track_mf, &tst);
            assert(rt2 != NULL);
            JSContext *ctx2 = JS_NewContext(rt2);
            assert(ctx2 != NULL);

            JSValue named = JS_Eval(ctx2, "(function uniqueAuditRollbackFn(){ return 1; })", 45,
                                    "rb.js", JS_EVAL_TYPE_GLOBAL);
            assert(!JS_IsException(named));
            size_t rb_len = 0;
            uint8_t *rb_qbc = QJS_WriteLazyBytecode(ctx2, &rb_len, named, 0);
            assert(rb_qbc != NULL && rb_len >= 32u);
            JS_FreeValue(ctx2, named);

            uint8_t *bad = (uint8_t *)malloc(rb_len);
            assert(bad != NULL);
            memcpy(bad, rb_qbc, rb_len);
            js_free(ctx2, rb_qbc);

            uint32_t fdir = (uint32_t)bad[24] | ((uint32_t)bad[25] << 8) |
                            ((uint32_t)bad[26] << 16) | ((uint32_t)bad[27] << 24);
            assert(fdir + 8u <= rb_len);
            uint32_t stub_off = (uint32_t)bad[fdir] | ((uint32_t)bad[fdir + 1] << 8) |
                                ((uint32_t)bad[fdir + 2] << 16) | ((uint32_t)bad[fdir + 3] << 24);
            assert(stub_off + 2u <= rb_len);
            /* Clear bit 11 (has_debug_info) and set bit 12 (has_source_offset) in u16 flags. */
            bad[stub_off + 1] = (uint8_t)((bad[stub_off + 1] & ~0x08u) | 0x10u);

            JSValue fail_v = QJS_ReadLazyBytecode(ctx2, bad, rb_len, NULL, NULL, 0);
            assert(JS_IsException(fail_v));
            JSValue ex = JS_GetException(ctx2);
            JS_FreeValue(ctx2, ex);

            QJSLazyBytecodeStats st2;
            QJS_GetLazyBytecodeStats(rt2, &st2);
            assert(st2.funcs_total == 0 && st2.funcs_materialized == 0);
            assert(st2.atoms_total == 0 && st2.atoms_interned == 0);

            free(bad);
            JS_FreeContext(ctx2);
            JS_FreeRuntime(rt2);
            assert(tst.live_allocs == 0 && tst.live_bytes == 0);
        }

        free(buf);
    }

    /* QJT-1217-06 (incl. PR #48 Gate B-1): StartupGCWindow nesting, unmatched End no-op,
     * and interleaved QJS_SetGCFrameMode(rt, 0/1) transitions inside an open startup window. */
    {
        JSRuntime *rt = JS_NewRuntime();
        assert(rt != NULL);
        QJSGCSchedulerConfig scfg;
        QJS_GCSchedulerConfigInit(&scfg);
        scfg.sync_free_budget = 64u;
        scfg.max_deferred_objs = 4096u;
        if (QJS_SetGCScheduler(rt, &scfg) == 0) {
            JSContext *ctx = JS_NewContext(rt);
            assert(ctx != NULL);
            assert(eval_int32(ctx,
                              "globalThis.__old = Array.from({length: 600}, (_, i) => ({id: i, "
                              "c: {v: i}})); 1;",
                              "qjt_1217_06_old.js") == 1);
            JS_RunGC(rt);

            /* B-1b: Unmatched QJS_EndStartupGCWindow(rt) when depth == 0 must be a strict no-op
             * and must NOT shrink a host-configured JS_SetGCThreshold(). */
            JS_SetGCThreshold(rt, 16u * 1024u * 1024u);
            QJS_EndStartupGCWindow(rt);
            assert(JS_GetGCThreshold(rt) == 16u * 1024u * 1024u);

            /* B-1a: Nested Begin -> Begin -> inner End must keep the outer startup budget intact
             * until the outermost End closes. */
            QJS_SetGCFrameMode(rt, 1);
            QJS_BeginStartupGCWindow(rt, 32u * 1024u * 1024u);
            size_t outer_thresh = JS_GetGCThreshold(rt);
            assert(outer_thresh >= 32u * 1024u * 1024u);
            QJS_BeginStartupGCWindow(rt, 4u * 1024u * 1024u);
            QJS_EndStartupGCWindow(rt); /* inner End: depth 2 -> 1 */
            assert(JS_GetGCThreshold(rt) == outer_thresh);
            QJS_EndStartupGCWindow(rt); /* outer End: depth 1 -> 0, restores in_frame == 1 */
            QJS_EndStartupGCWindow(rt); /* unmatched extra End: strict no-op */

            /* Verify frame mode is still active after nested window inside frame. */
            JSMemoryUsage mu_before = {0}, mu_in_frame = {0}, mu_after_idle = {0};
            JS_ComputeMemoryUsage(rt, &mu_before);
            assert(eval_int32(ctx, "globalThis.__old = null; 1;", "qjt_1217_06_drop.js") == 1);
            JS_ComputeMemoryUsage(rt, &mu_in_frame);
            assert(mu_in_frame.malloc_count + 300 > mu_before.malloc_count);

            QJS_SetGCFrameMode(rt, 0);
            assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
            JS_ComputeMemoryUsage(rt, &mu_after_idle);
            assert(mu_after_idle.malloc_count + 300 < mu_in_frame.malloc_count);

            /* B-1c: Interleaved Begin(in_frame=0) -> QJS_SetGCFrameMode(rt, 1) -> End()
             * must preserve Frame 1's active in_frame == 1 rather than clobbering it to 0. */
            assert(eval_int32(ctx,
                              "globalThis.__old2 = Array.from({length: 600}, (_, i) => ({id: i, "
                              "c: {v: i}})); 1;",
                              "qjt_1217_06_old2.js") == 1);
            JS_RunGC(rt);
            QJS_BeginStartupGCWindow(rt, 8u * 1024u * 1024u);
            QJS_SetGCFrameMode(rt, 1);  /* Frame 1 begins while startup window is open */
            QJS_EndStartupGCWindow(rt); /* Startup window ends mid-Frame 1: must keep in_frame=1 */

            JS_ComputeMemoryUsage(rt, &mu_before);
            assert(eval_int32(ctx, "globalThis.__old2 = null; 1;", "qjt_1217_06_drop2.js") == 1);
            JS_ComputeMemoryUsage(rt, &mu_in_frame);
            assert(mu_in_frame.malloc_count + 300 > mu_before.malloc_count);

            QJS_SetGCFrameMode(rt, 0);
            assert(QJS_RunGCIdle(rt, 0) == QJS_GC_IDLE_DONE);
            JS_ComputeMemoryUsage(rt, &mu_after_idle);
            assert(mu_after_idle.malloc_count + 300 < mu_in_frame.malloc_count);

            JS_FreeContext(ctx);
        }
        JS_FreeRuntime(rt);
    }

    /* Both completion paths must keep the exported binding, not the entry. */
    for (int async = 0; async < 2; async++) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        const char *source =
            async ? "export let x = await Promise.resolve(41); function cold() {} "
                    "export function inc() { return ++x; }"
                  : "export let x = 41; function cold() {} export function inc() { return ++x; }";
        JSValue module = JS_Eval(ctx, source, strlen(source), "entry.mjs",
                                 JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(module));
        JS_RunGC(rt);
        JSMemoryUsage before, after;
        JS_ComputeMemoryUsage(rt, &before);
        JSValue result = JS_EvalFunction(ctx, JS_DupValue(ctx, module));
        JSContext *job;
        while (JS_IsJobPending(rt))
            assert(JS_ExecutePendingJob(rt, &job) > 0);
        assert(JS_PromiseState(ctx, result) == JS_PROMISE_FULFILLED);
        JS_FreeValue(ctx, result);
        JS_RunGC(rt);
        JS_ComputeMemoryUsage(rt, &after);
        assert(after.js_func_count < before.js_func_count);
        JSValue ns = JS_GetModuleNamespace(ctx, JS_VALUE_GET_PTR(module));
        JSValue inc = JS_GetPropertyStr(ctx, ns, "inc");
        JSValue answer = JS_Call(ctx, inc, JS_UNDEFINED, 0, NULL);
        JSValue x = JS_GetPropertyStr(ctx, ns, "x");
        assert(JS_VALUE_GET_TAG(answer) == JS_TAG_INT && JS_VALUE_GET_INT(answer) == 42);
        assert(JS_IsStrictEqual(ctx, answer, x));
        JS_FreeValue(ctx, x);
        JS_FreeValue(ctx, answer);
        JS_FreeValue(ctx, inc);
        JS_FreeValue(ctx, ns);
        JS_FreeValue(ctx, module);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* Unified QBC v2 ES Module auto-detection:
     * - QJS_WriteLazyBytecode(ctx, &sz, mod, 0) and JS_WriteObject(..., QJS_WRITE_OBJ_LAZY)
     *   both emit unified QBC v2 (version=2, image_flags bit 8 = QJS_QBC_IMAGE_FLAG_MODULE).
     * - Modules with import attributes throw TypeError in QJS_WriteLazyBytecode and
     *   transparently fall back to standard .qbc in JS_WriteObject(..., QJS_WRITE_OBJ_LAZY).
     * - QJS_READ_OBJ_STATIC_BUF avoids the full-image heap copy while preserving pc2line. */
    {
        JSRuntime *w_rt = JS_NewRuntime();
        assert(w_rt != NULL);
        JSContext *w_ctx = JS_NewContext(w_rt);
        assert(w_ctx != NULL);

        const char *mod_src = "export function foo(x) { return x * 2; }\n"
                              "export const ans = foo(21);\n";
        JSValue mod = JS_Eval(w_ctx, mod_src, strlen(mod_src), "esm_mod.mjs",
                              JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(mod));

        size_t sz1 = 0;
        uint8_t *lazy_mod = QJS_WriteLazyBytecode(w_ctx, &sz1, mod, 0);
        assert(lazy_mod != NULL && sz1 > 32 && memcmp(lazy_mod, "QBC\0\2\0\0\0", 8) == 0 &&
               (lazy_mod[9] & 1u) == 1u);
        js_free(w_ctx, lazy_mod);

        size_t sz2 = 0;
        uint8_t *wo_mod =
            JS_WriteObject(w_ctx, &sz2, mod, JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY);
        assert(wo_mod != NULL && sz2 > 32 && memcmp(wo_mod, "QBC\0\2\0\0\0", 8) == 0 &&
               (wo_mod[9] & 1u) == 1u);
        JS_FreeValue(w_ctx, mod);

        uint8_t *static_mod = (uint8_t *)malloc(sz2);
        assert(static_mod != NULL);
        memcpy(static_mod, wo_mod, sz2);
        js_free(w_ctx, wo_mod);

        /* Module with import attributes: QJS_WriteLazyBytecode rejects with TypeError, while
         * JS_WriteObject(..., QJS_WRITE_OBJ_LAZY) falls back transparently to standard .qbc. */
        JS_SetModuleLoaderFunc2(w_rt, NULL, test_attr_module_loader, test_accept_import_attrs,
                                NULL);
        const char *attr_src = "import cfg from './cfg.json' with { type: 'json' };\n"
                               "export const v = cfg;\n";
        JSValue attr_mod = JS_Eval(w_ctx, attr_src, strlen(attr_src), "attr_mod.mjs",
                                   JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(attr_mod));
        size_t attr_sz = 1;
        uint8_t *attr_lazy = QJS_WriteLazyBytecode(w_ctx, &attr_sz, attr_mod, 0);
        assert(attr_lazy == NULL && attr_sz == 0);
        JSValue attr_ex = JS_GetException(w_ctx);
        assert(!JS_IsUndefined(attr_ex));
        JS_FreeValue(w_ctx, attr_ex);

        uint8_t *attr_fb =
            JS_WriteObject(w_ctx, &attr_sz, attr_mod, JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY);
        assert(
            attr_fb != NULL && attr_sz > 4 &&
            !(attr_fb[0] == 'Q' && attr_fb[1] == 'B' && attr_fb[2] == 'C' && attr_fb[3] == '\0'));
        js_free(w_ctx, attr_fb);
        JS_FreeValue(w_ctx, attr_mod);

        /* Build a large (~20 KiB) QBC v2 script to verify QJS_READ_OBJ_STATIC_BUF zero-copy. */
        size_t big_cap = 32768;
        char *big_src = (char *)malloc(big_cap);
        assert(big_src != NULL);
        size_t pos = (size_t)snprintf(big_src, big_cap,
                                      "function boom() {\n  return new Error('static_loc');\n}\n"
                                      "globalThis.__boom = boom;\n");
        for (int i = 0; i < 120; ++i) {
            pos +=
                (size_t)snprintf(big_src + pos, big_cap - pos,
                                 "function cold_%d(x) { return x * %d + '%032d'; }\n", i, i + 3, i);
        }
        JSValue big_fn = JS_Eval(w_ctx, big_src, pos, "static_zero_copy.js",
                                 JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        free(big_src);
        assert(!JS_IsException(big_fn));
        size_t big_sz = 0;
        uint8_t *big_qbc_tmp = QJS_WriteLazyBytecode(w_ctx, &big_sz, big_fn, 0);
        JS_FreeValue(w_ctx, big_fn);
        assert(big_qbc_tmp != NULL && big_sz > 4096);
        uint8_t *big_static = (uint8_t *)malloc(big_sz);
        assert(big_static != NULL);
        memcpy(big_static, big_qbc_tmp, big_sz);
        js_free(w_ctx, big_qbc_tmp);
        JS_FreeContext(w_ctx);
        JS_FreeRuntime(w_rt);

        /* Execute static module + compare owned vs static-buf memory usage & pc2line accuracy. */
        JSRuntime *r_rt = JS_NewRuntime();
        assert(r_rt != NULL);
        JSContext *r_ctx = JS_NewContext(r_rt);
        assert(r_ctx != NULL);
        JSValue reloaded =
            JS_ReadObject(r_ctx, static_mod, sz2, JS_READ_OBJ_BYTECODE | QJS_READ_OBJ_STATIC_BUF);
        assert(!JS_IsException(reloaded) && JS_VALUE_GET_TAG(reloaded) == JS_TAG_MODULE);
        assert(JS_ResolveModule(r_ctx, reloaded) == 0);
        JSValue ev = JS_EvalFunction(r_ctx, JS_DupValue(r_ctx, reloaded));
        assert(!JS_IsException(ev));
        JS_FreeValue(r_ctx, ev);
        JSValue ns = JS_GetModuleNamespace(r_ctx, JS_VALUE_GET_PTR(reloaded));
        JSValue ans = JS_GetPropertyStr(r_ctx, ns, "ans");
        assert(JS_VALUE_GET_TAG(ans) == JS_TAG_INT && JS_VALUE_GET_INT(ans) == 42);
        JS_FreeValue(r_ctx, ans);
        JS_FreeValue(r_ctx, ns);
        JS_FreeValue(r_ctx, reloaded);

        JSMemoryUsage mem_before, mem_static, mem_owned;
        JS_ComputeMemoryUsage(r_rt, &mem_before);
        JSValue v_static = JS_ReadObject(r_ctx, big_static, big_sz,
                                         JS_READ_OBJ_BYTECODE | QJS_READ_OBJ_STATIC_BUF);
        assert(!JS_IsException(v_static));
        JS_ComputeMemoryUsage(r_rt, &mem_static);
        int64_t delta_static = mem_static.malloc_size - mem_before.malloc_size;
        assert(delta_static < (int64_t)big_sz);

        JSValue v_owned = JS_ReadObject(r_ctx, big_static, big_sz, JS_READ_OBJ_BYTECODE);
        assert(!JS_IsException(v_owned));
        JS_ComputeMemoryUsage(r_rt, &mem_owned);
        int64_t delta_owned = mem_owned.malloc_size - mem_static.malloc_size;
        assert(delta_owned >= (int64_t)big_sz);
        JS_FreeValue(r_ctx, v_owned);

        JSValue eval_res = JS_EvalFunction(r_ctx, v_static);
        assert(!JS_IsException(eval_res));
        JS_FreeValue(r_ctx, eval_res);
        JSValue err_val = eval_val(r_ctx, "__boom()", "call_boom.js");
        JSValue fname = JS_UNDEFINED;
        int line = 0, col = -1;
        QJS_GetErrorSourceLocation(r_ctx, err_val, &fname, &line, &col);
        const char *fname_c = JS_ToCString(r_ctx, fname);
        assert(fname_c != NULL && strcmp(fname_c, "static_zero_copy.js") == 0);
        assert(line == 2 && col >= 9);
        JS_FreeCString(r_ctx, fname_c);
        JS_FreeValue(r_ctx, fname);
        JS_FreeValue(r_ctx, err_val);

        JS_FreeContext(r_ctx);
        JS_FreeRuntime(r_rt);
        free(big_static);
        free(static_mod);
    }
}

static void test_lazy_globals(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue loader =
        eval_val(ctx,
                 "(name => { globalThis.calls = (globalThis.calls || 0) + 1;"
                 " if (name === 'Retry' && calls === 1) throw Error('retry');"
                 " if (name === 'Loop') return Loop;"
                 " if (name === 'Replace') { delete globalThis.Replace; globalThis.Replace = 42; }"
                 " if (name === 'Assign') globalThis.Assign = 11;"
                 " if (name === 'DefineValue')"
                 "   Object.defineProperty(globalThis, name, {value:22, configurable:false});"
                 " if (name === 'DefineGetter')"
                 "   Object.defineProperty(globalThis, name, {get(){return 33;}});"
                 " if (name === 'FlagsOnly')"
                 "   Object.defineProperty(globalThis, name, {writable:false});"
                 " if (name === 'ReadOnly' && Reflect.set(globalThis, name, 44))"
                 "   throw Error('read-only write succeeded');"
                 " for (let i=0; i<64; ++i) globalThis['added'+i] = i;"
                 " return {name}; })",
                 "loader.js");
    assert(JS_IsFunction(ctx, loader));
    const char *names[] = {"Retry",  "Loop",        "Replace",      "Deleted",  "Unused",
                           "Assign", "DefineValue", "DefineGetter", "FlagsOnly"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        JSAtom name = JS_NewAtom(ctx, names[i]);
        assert(QJS_DefineLazyGlobal(ctx, name, loader, JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE) ==
               1);
        assert(QJS_DefineLazyGlobal(ctx, name, loader, 0) == -1);
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeAtom(ctx, name);
    }
    JSAtom read_only = JS_NewAtom(ctx, "ReadOnly");
    assert(QJS_DefineLazyGlobal(NULL, read_only, loader, JS_PROP_CONFIGURABLE) == -1);
    assert(QJS_DefineLazyGlobal(ctx, read_only, loader, JS_PROP_CONFIGURABLE) == 1);
    JS_FreeAtom(ctx, read_only);
    JS_FreeValue(ctx, loader);
    JS_RunGC(rt);
    assert(
        eval_int32(
            ctx,
            "(() => {"
            " if (!Reflect.ownKeys(globalThis).includes('Retry') || !Object.hasOwn(globalThis, 'Unused')"
            "     || !delete globalThis.Deleted || 'Deleted' in globalThis || globalThis.calls) return 1;"
            " try { void Retry; return 2; } catch(e) { if(e.message !== 'retry') return 3; }"
            " const d = Object.getOwnPropertyDescriptor(globalThis, 'Retry');"
            " if (d.value !== Retry || !d.configurable || d.enumerable || !d.writable ||"
            "     Retry.name !== 'Retry' || calls !== 2) return 4;"
            " try { void Loop; return 5; } catch(e) { if (!(e instanceof TypeError)) return 6; }"
            " return Replace === 42 && globalThis.Replace === 42 ? 0 : 7;"
            "})()",
            "lazy-globals.js") == 0);
    assert(
        eval_int32(
            ctx,
            "(() => {"
            " const before = calls;"
            " const desc = key => Object.getOwnPropertyDescriptor(globalThis, key);"
            " if (Assign !== 11 || desc('Assign').value !== 11) return 1;"
            " if (DefineValue !== 22 || desc('DefineValue').configurable) return 2;"
            " if (DefineGetter !== 33 || typeof desc('DefineGetter').get !== 'function') return 3;"
            " for (const key of ['FlagsOnly', 'ReadOnly']) {"
            "   const value = globalThis[key], d = desc(key);"
            "   if (value.name !== key || d.value !== value || d.writable || !d.configurable)"
            "     return 4;"
            " }"
            " return calls === before + 5 ? 0 : 5;"
            "})()",
            "lazy-global-writes.js") == 0);
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JS_FreeRuntime(rt);
}

static void check_qbc_reject(JSContext *ctx, const uint8_t *buf, size_t len)
{
    int releases = 0;
    JSValue v = QJS_ReadLazyBytecode(ctx, buf, len, test_qlzy_release_cb, &releases, 0);
    assert(JS_IsException(v) && releases == 1);
    JS_FreeValue(ctx, JS_GetException(ctx));
    v = JS_ReadObject(ctx, buf, len, JS_READ_OBJ_BYTECODE);
    assert(JS_IsException(v));
    JS_FreeValue(ctx, JS_GetException(ctx));
}

static void check_module_methods(JSContext *ctx, int deferred)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue cls = JS_GetPropertyStr(ctx, global, "Subject");
    JSValue proto = JS_GetPropertyStr(ctx, cls, "prototype");
    JSAtom key = JS_NewAtom(ctx, "method");
    JS_RunGC(rt);
    JSMemoryUsage before, after;
    JS_ComputeMemoryUsage(rt, &before);
    if (deferred) {
        JS_SetMemoryLimit(rt, 1);
        JSValue failed = JS_GetProperty(ctx, proto, key);
        JS_SetMemoryLimit(rt, (size_t)-1);
        assert(JS_IsException(failed));
        JS_FreeValue(ctx, JS_GetException(ctx));
    }
    JSValue first = JS_GetProperty(ctx, proto, key);
    JS_RunGC(rt);
    JSValue again = JS_GetProperty(ctx, proto, key);
    assert(JS_IsFunction(ctx, first) && JS_IsStrictEqual(ctx, first, again));
    JS_ComputeMemoryUsage(rt, &after);
    assert(after.js_func_count == before.js_func_count + deferred);
    JS_FreeValue(ctx, first);
    JS_FreeValue(ctx, again);
    JS_FreeAtom(ctx, key);
    JS_FreeValue(ctx, proto);
    JS_FreeValue(ctx, cls);
    JS_FreeValue(ctx, global);
    assert(
        eval_int32(
            ctx,
            "(() => { const p = Subject.prototype;"
            " const d = Object.getOwnPropertyDescriptor(p,'method');"
            " if (!d.configurable || !d.writable || d.enumerable || d.value !== p.method ||"
            "     d.value.name !== 'method' || d.value.length !== 1 || new Subject().method(2) !== 42 ||"
            "     !d.value.toString().includes('super.base')) return 1;"
            " if (!delete p.drop || 'drop' in p || Subject.staticFn() !== 42 || p.capture() !== 42 ||"
            "     p.computed() !== 5 || p.dup() !== 2 || p.getter !== 9) return 2;"
            " p.replace = 42; Object.freeze(p);"
            " return p.replace === 42 && p.frozen() === 4 &&"
            "     !Object.getOwnPropertyDescriptor(p,'frozen').writable ? 0 : 3;"
            "})()",
            "methods.js") == 0);
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &before);
    assert(eval_int32(
               ctx, "Peers.forEach(({prototype:p},i)=>{void p[i%2?'a':'b'];void p.a;void p.b;});0",
               "layouts.js") == 0);
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &after);
    assert(after.shape_count <= before.shape_count + 1);
    assert(
        eval_int32(
            ctx,
            "(() => { const [a,b,c,d] = Peers.map(C=>C.prototype);"
            " if (a.a === b.a || a.a() !== 1 || b.a() !== 3) return 1;"
            " const read = p => p.b(); for (let i=0;i<100;i++) if (read(d)!==8) return 2;"
            " a.b=()=>42; delete b.b; Object.freeze(c); d.extra=1;"
            " return read(a)===42 && !('b' in b) && read(c)===6 && read(d)===8 && !('extra' in c) ? 0:3;"
            "})()",
            "mutations.js") == 0);
}

/* Even a module with no local bindings must retain its module identity. */
static void check_module_completion(int reject)
{
    const char *source =
        reject ? "export {}; await Promise.reject(42);" : "export {}; globalThis.loaded = 42;";
    JSRuntime *rt = JS_NewRuntime();
    JSContext *writer = JS_NewContext(rt);
    JSContext *reader = JS_NewContext(rt);
    size_t len = 0;
    JSValue script =
        JS_Eval(writer, "42", 2, "script.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    uint8_t *buf = QJS_WriteLazyBytecode(writer, &len, script, QJS_WRITE_OBJ_LAZY_MODULE);
    assert(buf && len > 32 && memcmp(buf, "QBC\0\2\0\0\0", 8) == 0 && (buf[9] & 1u) == 0u);
    buf[11] |= 0x80;
    check_qbc_reject(reader, buf, len);
    js_free(writer, buf);
    JS_FreeValue(writer, script);
    JSValue mod = JS_Eval(writer, source, strlen(source), "empty.mjs",
                          JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(mod));
    buf = QJS_WriteLazyBytecode(writer, &len, mod, JS_WRITE_OBJ_STRIP_DEBUG);
    assert(buf && len > 32 && memcmp(buf, "QBC\0\2\0\0\0", 8) == 0 && (buf[9] & 1u) == 1u);
    JS_FreeValue(writer, mod);
    JSValue entry = JS_ReadObject(reader, buf, len, JS_READ_OBJ_BYTECODE);
    js_free(writer, buf);
    JS_FreeContext(writer);
    assert(JS_VALUE_GET_TAG(entry) == JS_TAG_MODULE && JS_ResolveModule(reader, entry) == 0);
    JSValue result = JS_EvalFunction(reader, entry);
    JSContext *job;
    while (JS_IsJobPending(rt))
        assert(JS_ExecutePendingJob(rt, &job) > 0);
    if (reject) {
        assert(JS_PromiseState(reader, result) == JS_PROMISE_REJECTED);
        JSValue reason = JS_PromiseResult(reader, result);
        assert(JS_VALUE_GET_TAG(reason) == JS_TAG_INT && JS_VALUE_GET_INT(reason) == 42);
        JS_FreeValue(reader, reason);
    } else {
        assert(JS_PromiseState(reader, result) == JS_PROMISE_FULFILLED);
        assert(eval_int32(reader, "loaded", "loaded.js") == 42);
    }
    JS_FreeValue(reader, result);
    JS_FreeContext(reader);
    JS_FreeRuntime(rt);
}

static void test_lazy_modules(void)
{
    check_module_completion(0);
    check_module_completion(1);
    static const char source[] =
        "import {read} from './peer.mjs'; export {read} from './peer.mjs';"
        "export let x = await Promise.resolve(41); export function inc(){++x;return read();}"
        "class Base {base(){return 40;}}"
        "globalThis.Subject=class extends Base {method(n){return super.base()+n;}"
        " drop(){} replace(){} frozen(){return 4;} capture(){return x;}"
        " static staticFn(){return 42;} ['computed'](){return 5;} dup(){return 1;}"
        " dup(){return 2;} get getter(){return 9;} };"
        "globalThis.Peers=[class{a(){return 1;} b(){return 2;}},"
        " class{a(){return 3;} b(){return 4;}},class{a(){return 5;} b(){return 6;}},"
        " class{a(){return 7;} b(){return 8;}}];";
    TestMemModule deps[] = {
        {"peer.mjs", "import {x} from './entry.mjs'; export function read(){return x;}"},
        {NULL, NULL}};
    JSRuntime *writer = JS_NewRuntime();
    JSContext *wc = JS_NewContext(writer);
    JS_SetModuleLoaderFunc(writer, NULL, hu_mem_module_loader, deps);
    QJS_SetImmutableSource(writer, source, sizeof(source) - 1);
    JSValue mod = JS_Eval(wc, source, sizeof(source) - 1, "entry.mjs",
                          JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    assert(!JS_IsException(mod));
    size_t len = 0;
    const int flags = JS_WRITE_OBJ_SOURCE_OFFSETS;
    assert(!QJS_WriteLazyBytecodeEntries(wc, &len, 1, &mod, NULL, flags) && len == 0);
    JS_FreeValue(wc, JS_GetException(wc));
    uint8_t *image = QJS_WriteLazyBytecode(wc, &len, mod, flags);
    assert(image && len > 32 && memcmp(image, "QBC\0\2\0\0\0", 8) == 0 && (image[9] & 1u) == 1u);
    JS_FreeValue(wc, mod);
    JS_FreeContext(wc);
    for (int mode = 0; mode < 4; ++mode) {
        const int owned = mode & 1;
        const int deferred = mode >> 1;
        const int options = JS_READ_OBJ_BYTECODE | (deferred ? QJS_READ_OBJ_LAZY_METHODS : 0);
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        JS_SetModuleLoaderFunc(rt, NULL, hu_mem_module_loader, deps);
        QJS_SetImmutableSource(rt, source, sizeof(source) - 1);
        if (!mode) {
            check_qbc_reject(ctx, image, 32);
            image[11] |= 0x80;
            check_qbc_reject(ctx, image, len);
            image[11] &= 0x7f;
            /* Legacy v3 header cannot carry v2-only module bit (bit 8). */
            image[4] = 3;
            check_qbc_reject(ctx, image, len);
            image[4] = 2;
            /* Corrupt module descriptor checksum must fail closed. */
            image[33] ^= 1;
            check_qbc_reject(ctx, image, len);
            image[33] ^= 1;
            /* Legacy turbo.4 version=3 module header (without bit 8) must remain readable
             * and executable (tested in an isolated runtime so loaded_modules stays clean). */
            uint8_t *v3_copy = malloc(len);
            assert(v3_copy != NULL);
            memcpy(v3_copy, image, len);
            v3_copy[4] = 3;
            v3_copy[9] &= 0xfeu;
            JSRuntime *v3_rt = JS_NewRuntime();
            assert(v3_rt != NULL);
            JSContext *v3_ctx = JS_NewContext(v3_rt);
            assert(v3_ctx != NULL);
            JS_SetModuleLoaderFunc(v3_rt, NULL, hu_mem_module_loader, deps);
            QJS_SetImmutableSource(v3_rt, source, sizeof(source) - 1);
            JSValue v3_mod = JS_ReadObject(v3_ctx, v3_copy, len, JS_READ_OBJ_BYTECODE);
            free(v3_copy);
            assert(!JS_IsException(v3_mod) && JS_VALUE_GET_TAG(v3_mod) == JS_TAG_MODULE);
            assert(JS_ResolveModule(v3_ctx, v3_mod) == 0);
            JSValue v3_res = JS_EvalFunction(v3_ctx, JS_DupValue(v3_ctx, v3_mod));
            JSContext *v3_job;
            while (JS_IsJobPending(v3_rt))
                assert(JS_ExecutePendingJob(v3_rt, &v3_job) > 0);
            assert(JS_PromiseState(v3_ctx, v3_res) == JS_PROMISE_FULFILLED);
            JS_FreeValue(v3_ctx, v3_res);
            JSValue v3_ns = JS_GetModuleNamespace(v3_ctx, JS_VALUE_GET_PTR(v3_mod));
            JSValue v3_inc = JS_GetPropertyStr(v3_ctx, v3_ns, "inc");
            JSValue v3_ans = JS_Call(v3_ctx, v3_inc, JS_UNDEFINED, 0, NULL);
            assert(JS_VALUE_GET_TAG(v3_ans) == JS_TAG_INT && JS_VALUE_GET_INT(v3_ans) == 42);
            JS_FreeValue(v3_ctx, v3_ans);
            JS_FreeValue(v3_ctx, v3_inc);
            JS_FreeValue(v3_ctx, v3_ns);
            JS_FreeValue(v3_ctx, v3_mod);
            JS_FreeContext(v3_ctx);
            JS_FreeRuntime(v3_rt);
        }
        int releases = 0;
        JSValue module =
            owned ? JS_ReadObject(ctx, image, len, options)
                  : QJS_ReadLazyBytecode(ctx, image, len, test_qlzy_release_cb, &releases, options);
        assert(JS_VALUE_GET_TAG(module) == JS_TAG_MODULE);
        QJS_SetImmutableSource(rt, "next", 4);
        assert(JS_ResolveModule(ctx, module) == 0);
        JSValue result = JS_EvalFunction(ctx, JS_DupValue(ctx, module));
        JSContext *job;
        while (JS_IsJobPending(rt))
            assert(JS_ExecutePendingJob(rt, &job) > 0);
        assert(JS_PromiseState(ctx, result) == JS_PROMISE_FULFILLED);
        JS_FreeValue(ctx, result);
        JSValue ns = JS_GetModuleNamespace(ctx, JS_VALUE_GET_PTR(module));
        size_t invalid = 1;
        assert(!QJS_WriteLazyBytecode(ctx, &invalid, module, flags) && !invalid);
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, module);
        JS_RunGC(rt);
        assert(releases == 0);
        JSValue inc = JS_GetPropertyStr(ctx, ns, "inc");
        JSValue answer = JS_Call(ctx, inc, JS_UNDEFINED, 0, NULL);
        JSValue read = JS_GetPropertyStr(ctx, ns, "read");
        JSValue current = JS_Call(ctx, read, JS_UNDEFINED, 0, NULL);
        assert(JS_VALUE_GET_TAG(answer) == JS_TAG_INT && JS_VALUE_GET_INT(answer) == 42);
        assert(JS_IsStrictEqual(ctx, answer, current));
        JS_FreeValue(ctx, answer);
        JS_FreeValue(ctx, current);
        JS_FreeValue(ctx, read);
        JS_FreeValue(ctx, inc);
        JS_FreeValue(ctx, ns);
        check_module_methods(ctx, deferred);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JS_FreeRuntime(rt);
        assert(releases == !owned);
    }
    js_free_rt(writer, image);
    JS_FreeRuntime(writer);
}

typedef struct TurboAbufReentState {
    JSContext *ctx;
    JSValue raw_ab;
    int free_count;
    int realloc_count;
    int cb_observed_detached_and_zeroed;
    int reent_resize_threw_typeerror;
} TurboAbufReentState;

static void *turbo_test_reent_realloc(JSRuntime *rt, void *opaque, void *ptr, size_t size)
{
    TurboAbufReentState *st = (TurboAbufReentState *)opaque;
    (void)rt;
    if (size == 0) {
        st->free_count++;
        if (st->ctx && JS_IsObject(st->raw_ab)) {
            JS_DetachArrayBuffer(st->ctx, st->raw_ab);
            JSValue chk = eval_val(st->ctx,
                                   "(typeof __turboU8 !== 'undefined' && __turboU8.byteLength === 0"
                                   " && __turboU8[0] === undefined) ? 1 : 0;",
                                   "<turbo_abuf_free_cb>");
            int32_t ok = 0;
            assert(JS_ToInt32(st->ctx, &ok, chk) == 0);
            JS_FreeValue(st->ctx, chk);
            if (ok == 1)
                st->cb_observed_detached_and_zeroed = 1;
        }
        free(ptr);
        return NULL;
    }
    st->realloc_count++;
    if (st->ctx && JS_IsObject(st->raw_ab)) {
        JS_DetachArrayBuffer(st->ctx, st->raw_ab);
        JSValue r2 = eval_val(st->ctx,
                              "try { globalThis.__turboRab.resize(8); 0; } catch (e) {"
                              " e instanceof TypeError ? 1 : 0; }",
                              "<turbo_abuf_reent_resize>");
        int32_t threw = 0;
        assert(JS_ToInt32(st->ctx, &threw, r2) == 0);
        JS_FreeValue(st->ctx, r2);
        if (threw == 1)
            st->reent_resize_threw_typeerror = 1;
    }
    return realloc(ptr, size);
}

static void test_nonreentrant_external_array_buffer(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);
    JSValue g = JS_GetGlobalObject(ctx);

    /* A. Detach pre-zeroes TypedArray views before realloc_func(0) and blocks re-entrant detach. */
    TurboAbufReentState st1;
    memset(&st1, 0, sizeof(st1));
    st1.ctx = ctx;
    uint8_t *raw1 = (uint8_t *)malloc(16);
    assert(raw1 != NULL);
    memset(raw1, 9, 16);
    JSValue ab1 = JS_NewArrayBuffer(ctx, raw1, 16, 0, turbo_test_reent_realloc, &st1, false);
    assert(!JS_IsException(ab1));
    st1.raw_ab = ab1;
    assert(JS_SetPropertyStr(ctx, g, "__turboAb", JS_DupValue(ctx, ab1)) >= 0);
    JSValue v1 = eval_val(ctx, "globalThis.__turboU8 = new Uint8Array(__turboAb); __turboU8[0];",
                          "<turbo_abuf_a>");
    int32_t iv1 = 0;
    assert(JS_ToInt32(ctx, &iv1, v1) == 0 && iv1 == 9);
    JS_FreeValue(ctx, v1);
    JS_DetachArrayBuffer(ctx, ab1);
    assert(st1.free_count == 1 && st1.cb_observed_detached_and_zeroed == 1);
    st1.raw_ab = JS_UNDEFINED;
    JS_SetPropertyStr(ctx, g, "__turboAb", JS_UNDEFINED);
    JS_SetPropertyStr(ctx, g, "__turboU8", JS_UNDEFINED);
    JS_FreeValue(ctx, ab1);

    /* B. Resizable external ArrayBuffer blocks re-entrant resize() and JS_DetachArrayBuffer(). */
    TurboAbufReentState st2;
    memset(&st2, 0, sizeof(st2));
    st2.ctx = ctx;
    uint8_t *raw2 = (uint8_t *)malloc(16);
    assert(raw2 != NULL);
    memset(raw2, 5, 16);
    JSValue ab2 = JS_NewArrayBuffer(ctx, raw2, 16, 64, turbo_test_reent_realloc, &st2, false);
    assert(!JS_IsException(ab2));
    st2.raw_ab = ab2;
    assert(JS_SetPropertyStr(ctx, g, "__turboRab", JS_DupValue(ctx, ab2)) >= 0);
    JSValue v2 = eval_val(ctx, "__turboRab.resize(32); __turboRab.byteLength;", "<turbo_abuf_b>");
    int32_t iv2 = 0;
    assert(JS_ToInt32(ctx, &iv2, v2) == 0 && iv2 == 32);
    JS_FreeValue(ctx, v2);
    assert(st2.realloc_count == 1 && st2.reent_resize_threw_typeerror == 1 && st2.free_count == 0);
    st2.raw_ab = JS_UNDEFINED;
    JS_SetPropertyStr(ctx, g, "__turboRab", JS_UNDEFINED);
    JS_FreeValue(ctx, ab2);

    JS_FreeValue(ctx, g);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_audit_2026_12_22_regressions(void)
{
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* 1. QJT-1222-01: JSON float parsing must stay locale-independent under comma-decimal
     * LC_NUMERIC locales (all native/portable/JIT JSON paths use js_atod rather than strtod). */
    {
        const char *saved_loc = setlocale(LC_NUMERIC, NULL);
        char saved_buf[128];
        saved_buf[0] = '\0';
        if (saved_loc)
            snprintf(saved_buf, sizeof(saved_buf), "%s", saved_loc);

        static const char *const kCommaLocales[] = {
            "de_DE.UTF-8", "de_DE", "fr_FR.UTF-8", "German_Germany", "de-DE",
        };
        const char *applied = NULL;
        for (size_t i = 0; i < sizeof(kCommaLocales) / sizeof(kCommaLocales[0]); i++) {
            if (setlocale(LC_NUMERIC, kCommaLocales[i]) != NULL) {
                applied = kCommaLocales[i];
                break;
            }
        }
        (void)applied;

        const char *json_src =
            "(function() {"
            "  const o = JSON.parse('{\"price\":1.5,\"tax\":0.08,\"sci\":3.14e2,\"neg\":-2.25,"
            "\"precise\":1.2345678901234567}');"
            "  if (o.price !== 1.5) return -1;"
            "  if (o.tax !== 0.08) return -2;"
            "  if (o.sci !== 314) return -3;"
            "  if (o.neg !== -2.25) return -4;"
            "  if (o.precise !== 1.2345678901234567) return -5;"
            "  const arr = JSON.parse('[1.25, 2.5, 3.75, 0.001, -99.5]');"
            "  if (arr[0] !== 1.25 || arr[1] !== 2.5 || arr[2] !== 3.75 || arr[3] !== 0.001 ||"
            "      arr[4] !== -99.5) return -6;"
            "  const u16 = JSON.parse('{\"\\u00e9\":1.5,\"\\u4e2d\":-0.125}');"
            "  if (u16['\\u00e9'] !== 1.5 || u16['\\u4e2d'] !== -0.125) return -7;"
            "  const rev = JSON.parse('{\"a\":1.5,\"b\":0.25}', function(k, v) { return v; });"
            "  if (rev.a !== 1.5 || rev.b !== 0.25) return -8;"
            "  const rev16 = JSON.parse('{\"\\u00e9\":2.75}', function(k, v, ctx) { return v; });"
            "  if (rev16['\\u00e9'] !== 2.75) return -9;"
            "  const longNum = '1.' + '5' + '0'.repeat(140);"
            "  if (JSON.parse(longNum) !== 1.5) return -10;"
            "  return 1;"
            "})()";
        assert(eval_int32(ctx, json_src, "qjt_1222_01_locale_json.js") == 1);

        const char *raw_json = "{\"price\":1.5,\"tax\":0.08,\"sci\":3.14e2}";
        JSValue parsed = JS_ParseJSON(ctx, raw_json, strlen(raw_json), "qjt_1222_01_c.json");
        assert(!JS_IsException(parsed));
        JSValue v_price = JS_GetPropertyStr(ctx, parsed, "price");
        JSValue v_tax = JS_GetPropertyStr(ctx, parsed, "tax");
        JSValue v_sci = JS_GetPropertyStr(ctx, parsed, "sci");
        double d_price = 0.0, d_tax = 0.0, d_sci = 0.0;
        assert(JS_ToFloat64(ctx, &d_price, v_price) == 0 && d_price == 1.5);
        assert(JS_ToFloat64(ctx, &d_tax, v_tax) == 0 && d_tax == 0.08);
        assert(JS_ToFloat64(ctx, &d_sci, v_sci) == 0 && d_sci == 314.0);
        JS_FreeValue(ctx, v_sci);
        JS_FreeValue(ctx, v_tax);
        JS_FreeValue(ctx, v_price);
        JS_FreeValue(ctx, parsed);

        if (saved_buf[0])
            (void)setlocale(LC_NUMERIC, saved_buf);
        else
            (void)setlocale(LC_NUMERIC, "C");
    }

    /* 2. QJT-1221-C1: deduplicated 2^255 - c 64-bit pseudo-Mersenne fold edge cases. */
    {
        const char *pm_src = "(function() {"
                             "  const P = (1n << 255n) - 19n;"
                             "  const cases = ["
                             "    [0n, 0n],"
                             "    [P, 0n],"
                             "    [-P, 0n],"
                             "    [P - 1n, P - 1n],"
                             "    [-(P - 1n), -(P - 1n)],"
                             "    [P + 1n, 1n],"
                             "    [-(P + 1n), -1n],"
                             "    [(1n << 255n) - 1n, 18n],"
                             "    [-((1n << 255n) - 1n), -18n],"
                             "    [(P - 1n) * (P - 1n), 1n],"
                             "    [-((P - 1n) * (P - 1n)), -1n],"
                             "    [(1n << 510n) - 1n, ((19n * 19n) - 1n)],"
                             "    [-((1n << 510n) - 1n), -((19n * 19n) - 1n)],"
                             "    [(1n << 511n) + P + 7n, (2n * 19n * 19n + 7n)],"
                             "    [-((1n << 511n) + P + 7n), -(2n * 19n * 19n + 7n)],"
                             "  ];"
                             "  for (let i = 0; i < cases.length; i++) {"
                             "    const [a, exp] = cases[i];"
                             "    if ((a % P) !== exp) return -(i + 1);"
                             "    if ((a % (-P)) !== exp) return -(100 + i + 1);"
                             "  }"
                             "  return 1;"
                             "})()";
        assert(eval_int32(ctx, pm_src, "qjt_1221_c1_pm255.js") == 1);
    }

    /* 3. QJT-1221-C2: async-generator await on ShortBigInt, BigInt64Array, and custom thenable. */
    {
        const char *agen_src = "globalThis.__qjt1221_c2_res = 0;\n"
                               "(async function() {\n"
                               "  async function* gen() {\n"
                               "    const a = await 42n;\n"
                               "    const b = await -7n;\n"
                               "    const ta = await new BigInt64Array([10n, 20n]);\n"
                               "    const tu = await new BigUint64Array([3n]);\n"
                               "    const th = await { then(res) { res(100n); } };\n"
                               "    yield a + b + ta[0] + ta[1] + tu[0] + th;\n"
                               "  }\n"
                               "  let total = 0n;\n"
                               "  for await (const v of gen()) total += v;\n"
                               "  globalThis.__qjt1221_c2_res = (total === 168n) ? 1 : -1;\n"
                               "})();\n";
        JSValue v = eval_val(ctx, agen_src, "qjt_1221_c2_agen.js");
        assert(!JS_IsException(v));
        JS_FreeValue(ctx, v);
        for (;;) {
            JSContext *ctx1 = NULL;
            int err = JS_ExecutePendingJob(rt, &ctx1);
            assert(err >= 0);
            if (err == 0)
                break;
        }
        assert(eval_int32(ctx, "globalThis.__qjt1221_c2_res", "qjt_1221_c2_check.js") == 1);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_jit_toggle_api(void)
{
    /* 1. Reject conflicting QJS_TURBO_OPT_JIT_* flag combinations without mutating state. */
    QJSTurboOptions def_before, def_after, bad;
    QJS_GetTurboDefaults(&def_before);
    QJS_TurboOptionsInit(&bad);
    bad.flags = QJS_TURBO_OPT_JIT_ON | QJS_TURBO_OPT_JIT_OFF;
    assert(QJS_SetTurboDefaults(&bad) == -1);
    bad.flags = QJS_TURBO_OPT_JIT_ON | QJS_TURBO_OPT_JIT_DEFAULT;
    assert(QJS_SetTurboDefaults(&bad) == -1);
    bad.flags = QJS_TURBO_OPT_JIT_OFF | QJS_TURBO_OPT_JIT_DEFAULT;
    assert(QJS_SetTurboDefaults(&bad) == -1);
    QJS_GetTurboDefaults(&def_after);
    assert(def_after.flags == def_before.flags);

    /* 2. Process-wide QJS_TURBO_OPT_JIT_OFF disables JIT while keeping native/WASM VM active. */
    QJSTurboInfo base_info = {0};
    assert(QJS_GetTurboInfo(NULL, &base_info) == 0);

    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.flags = QJS_TURBO_OPT_JIT_OFF;
    assert(QJS_SetTurboDefaults(&opts) == 0);

    QJSTurboOptions got;
    QJS_GetTurboDefaults(&got);
    assert((got.flags & QJS_TURBO_OPT_JIT_MASK) == QJS_TURBO_OPT_JIT_OFF);

    QJSTurboInfo off_proc_info = {0};
    assert(QJS_GetTurboInfo(NULL, &off_proc_info) == 0);
    assert(off_proc_info.jit_compiled == base_info.jit_compiled);
    assert(off_proc_info.jit_enabled == 0u);
    assert(off_proc_info.native_vm_active == base_info.native_vm_active);

    JSRuntime *rt_off = JS_NewRuntime();
    assert(rt_off != NULL);
    QJSTurboInfo rt_off_info = {0};
    assert(QJS_GetTurboInfo(rt_off, &rt_off_info) == 0);
    assert(rt_off_info.jit_enabled == 0u);
    assert(rt_off_info.native_vm_active == base_info.native_vm_active);

    /* Verify hot JS loop & RegExp execute accurately on interpreter fallback. */
    static const char *kWorkload = "function hotSum(n) {\n"
                                   "  let s = 0;\n"
                                   "  for (let i = 0; i < n; i++) s += (i & 7);\n"
                                   "  return s;\n"
                                   "}\n"
                                   "let total = 0;\n"
                                   "for (let k = 0; k < 40; k++) total += hotSum(50);\n"
                                   "let m = 0;\n"
                                   "const re = /ab+c/;\n"
                                   "for (let k = 0; k < 40; k++) if (re.test('xxabbbcyy')) m++;\n"
                                   "total + m;\n";
    JSContext *ctx_off = JS_NewContext(rt_off);
    assert(ctx_off != NULL);
    assert(eval_int32(ctx_off, kWorkload, "<jit_off>") == 6800);
    JS_FreeContext(ctx_off);

    /* 3. Per-runtime override: explicitly enable JIT on a second runtime while process default
     *    remains OFF, and verify combining FAST_POOLS + JIT flags works in one call. */
    JSRuntime *rt_on = JS_NewRuntime();
    assert(rt_on != NULL);
    QJSTurboOptions rt_opts;
    QJS_TurboOptionsInit(&rt_opts);
    rt_opts.flags = QJS_TURBO_OPT_FAST_POOLS_DEFAULT | QJS_TURBO_OPT_JIT_ON;
    assert(JS_SetRuntimeTurboOptions(rt_on, &rt_opts) == 0);

    QJSTurboInfo rt_on_info = {0};
    assert(QJS_GetTurboInfo(rt_on, &rt_on_info) == 0);
    if (rt_on_info.jit_compiled &&
        (rt_on_info.native_vm_active || strcmp(rt_on_info.backend_name, "C_FALLBACK") == 0))
        assert(rt_on_info.jit_enabled == 1u);
    else
        assert(rt_on_info.jit_enabled == 0u);

    /* rt_off must remain unaffected, including across JS_PurgePropertyIC(rt_off). */
    (void)JS_PurgePropertyIC(rt_off);
    assert(QJS_GetTurboInfo(rt_off, &rt_off_info) == 0);
    assert(rt_off_info.jit_enabled == 0u);

    JSContext *ctx_on = JS_NewContext(rt_on);
    assert(ctx_on != NULL);
    assert(eval_int32(ctx_on, kWorkload, "<jit_on>") == 6800);
    JS_FreeContext(ctx_on);

    /* 4. Per-runtime JIT_OFF survives toggling frame_backend OFF -> ON,
     *    single-call { frame_backend = ON, flags = JIT_OFF }, and JS_PurgePropertyIC(). */
    QJS_TurboOptionsInit(&rt_opts);
    rt_opts.flags = QJS_TURBO_OPT_JIT_OFF;
    assert(JS_SetRuntimeTurboOptions(rt_on, &rt_opts) == 0);
    assert(QJS_GetTurboInfo(rt_on, &rt_on_info) == 0);
    assert(rt_on_info.jit_enabled == 0u);

    QJS_TurboOptionsInit(&rt_opts);
    rt_opts.frame_backend = QJS_TURBO_OFF;
    assert(JS_SetRuntimeTurboOptions(rt_on, &rt_opts) == 0);
    QJS_TurboOptionsInit(&rt_opts);
    rt_opts.frame_backend = QJS_TURBO_ON;
    assert(JS_SetRuntimeTurboOptions(rt_on, &rt_opts) == 0);
    assert(QJS_GetTurboInfo(rt_on, &rt_on_info) == 0);
    assert(rt_on_info.jit_enabled == 0u);
    (void)JS_PurgePropertyIC(rt_on);
    assert(QJS_GetTurboInfo(rt_on, &rt_on_info) == 0);
    assert(rt_on_info.jit_enabled == 0u);

    /* Single combined call on a fresh runtime created under process default OFF -> reset DEFAULT */
    {
        JSRuntime *rt_comb = JS_NewRuntime();
        assert(rt_comb != NULL);
        QJS_TurboOptionsInit(&opts);
        opts.flags = QJS_TURBO_OPT_JIT_DEFAULT;
        assert(QJS_SetTurboDefaults(&opts) == 0);

        QJSTurboOptions comb;
        QJS_TurboOptionsInit(&comb);
        comb.frame_backend = QJS_TURBO_ON;
        comb.flags = QJS_TURBO_OPT_JIT_OFF;
        assert(JS_SetRuntimeTurboOptions(rt_comb, &comb) == 0);
        QJSTurboInfo ci = {0};
        assert(QJS_GetTurboInfo(rt_comb, &ci) == 0);
        assert(ci.jit_enabled == 0u);
        JS_FreeRuntime(rt_comb);
    }

#ifdef QJS_DEBUGGER
    /* 5. Debugger attach/detach preserves explicit JIT_ON / JIT_DEFAULT intent. */
    {
        JSRuntime *rt_dbg = JS_NewRuntime();
        assert(rt_dbg != NULL);
        JSContext *ctx_dbg = JS_NewContext(rt_dbg);
        assert(ctx_dbg != NULL);
        QJSTurboInfo before_dbg = {0};
        assert(QJS_GetTurboInfo(rt_dbg, &before_dbg) == 0);

        QJSDebugCallbacks cbs;
        memset(&cbs, 0, sizeof(cbs));
        cbs.struct_size = sizeof(cbs);
        assert(QJS_DebugAttach(rt_dbg, ctx_dbg, &cbs, NULL) == 0);

        QJSTurboOptions dbg_opts;
        QJS_TurboOptionsInit(&dbg_opts);
        dbg_opts.flags = QJS_TURBO_OPT_JIT_DEFAULT;
        assert(JS_SetRuntimeTurboOptions(rt_dbg, &dbg_opts) == 0);
        QJS_DebugDetach(rt_dbg);

        QJSTurboInfo after_dbg = {0};
        assert(QJS_GetTurboInfo(rt_dbg, &after_dbg) == 0);
        assert(after_dbg.jit_enabled == before_dbg.jit_enabled);
        JS_FreeContext(ctx_dbg);
        JS_FreeRuntime(rt_dbg);
    }
#endif

    JS_FreeRuntime(rt_on);
    JS_FreeRuntime(rt_off);

    /* 6. Restore process default JIT policy cleanly. */
    QJS_TurboOptionsInit(&opts);
    opts.flags = QJS_TURBO_OPT_JIT_DEFAULT;
    assert(QJS_SetTurboDefaults(&opts) == 0);
    QJS_GetTurboDefaults(&got);
    assert((got.flags & QJS_TURBO_OPT_JIT_MASK) == 0u);
}

int main(int argc, char **argv)
{
    const char *case_filter = NULL;
    int list_only = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--list") == 0) {
            list_only = 1;
        } else if (strncmp(argv[i], "--case=", 7) == 0) {
            case_filter = argv[i] + 7;
        } else if (strcmp(argv[i], "--case") == 0 && i + 1 < argc) {
            case_filter = argv[++i];
        }
    }

#ifdef QJS_DEBUGGER
    assert(QJS_DebugIsSupported() == 1);
#else
    assert(QJS_DebugIsSupported() == 0);
#endif
    static const struct {
        const char *name;
        void (*fn)(void);
    } kCases[] = {
        {"process_info_and_defaults", test_process_info_and_defaults},
        {"pic_only_no_tail_mode", test_pic_only_no_tail_mode},
        {"warmup_and_purge", test_warmup_and_purge},
        {"per_runtime_isolation", test_per_runtime_isolation},
        {"date_value_api", test_date_value_api},
        {"array_buffer_alias_and_transfer", test_array_buffer_alias_and_transfer},
        {"array_buffer_memory_usage_and_oom", test_array_buffer_memory_usage_and_oom},
        {"hybrid_gc_root_free_immediate_finalization",
         test_hybrid_gc_root_free_immediate_finalization},
        {"wave_f1_fastpaths", test_wave_f1_fastpaths},
        {"wave_f2_literals_and_string_keys", test_wave_f2_literals_and_string_keys},
        {"wave_f3_private_getters_proxy_bound", test_wave_f3_private_getters_proxy_bound},
        {"wave_f4_json_concat_slice", test_wave_f4_json_concat_slice},
        {"wave_f4_json_dense_array_hit", test_wave_f4_json_dense_array_hit},
        {"wave_f4_pending_await", test_wave_f4_pending_await},
        {"wave_f5_uri_parseint_string_fastpaths", test_wave_f5_uri_parseint_string_fastpaths},
        {"wave_f6_keys_iter_ctor_tostring", test_wave_f6_keys_iter_ctor_tostring},
        {"wave_f7_date_json_template_reflect_bound_private",
         test_wave_f7_date_json_template_reflect_bound_private},
        {"wave_f8_strkey_and_builtins", test_wave_f8_strkey_and_builtins},
        {"wave_f9_ctor_forof_and_primitives", test_wave_f9_ctor_forof_and_primitives},
        {"wave_f10_primitive_get_field2", test_wave_f10_primitive_get_field2},
        {"wave_f11_asm_host_leaves", test_wave_f11_asm_host_leaves},
        {"wave_f7_f11_audit_regressions", test_wave_f7_f11_audit_regressions},
        {"hard_unwind_oom_and_diagnostics", test_hard_unwind_oom_and_diagnostics},
        {"hard_unwind_module_evaluation", test_hard_unwind_module_evaluation},
        {"audit_regressions", test_audit_regressions},
        {"length_cache_and_plain_indexed_get", test_length_cache_and_plain_indexed_get},
        {"ic_binding_list_and_proto_eviction", test_ic_binding_list_and_proto_eviction},
        {"borrowed_field_null_and_branch_fusion", test_borrowed_field_null_and_branch_fusion},
        {"array_find_interrupt_and_root_straightline",
         test_array_find_interrupt_and_root_straightline},
        {"purge_reclaims_rt_fast_cache_slots", test_purge_reclaims_rt_fast_cache_slots},
        {"lazy_bytecode_roundtrip_and_execution", test_lazy_bytecode_roundtrip_and_execution},
        {"pr41_audit_regressions", test_pr41_audit_regressions},
        {"lazy_globals", test_lazy_globals},
        {"lazy_modules", test_lazy_modules},
        {"capsid_density_absorption", test_capsid_density_absorption},
        {"lazy_bytecode_bounded_atom_prealloc", test_lazy_bytecode_bounded_atom_prealloc},
        {"lazy_bytecode_multi_entry_and_error_stack",
         test_lazy_bytecode_multi_entry_and_error_stack},
        {"pr45_audit_regressions", test_pr45_audit_regressions},
        {"pr46_deep_audit_regressions", test_pr46_deep_audit_regressions},
        {"custom_alloc_fast_value_pools", test_custom_alloc_fast_value_pools},
        {"audit_2026_12_17_regressions", test_audit_2026_12_17_regressions},
        {"nonreentrant_external_array_buffer", test_nonreentrant_external_array_buffer},
        {"audit_2026_12_22_regressions", test_audit_2026_12_22_regressions},
        {"jit_toggle_api", test_jit_toggle_api},
    };
    const size_t case_count = sizeof(kCases) / sizeof(kCases[0]);
    if (list_only) {
        for (size_t i = 0; i < case_count; i++)
            puts(kCases[i].name);
        return 0;
    }
    size_t ran = 0;
    for (size_t i = 0; i < case_count; i++) {
        if (!case_filter || strstr(kCases[i].name, case_filter) != NULL) {
            kCases[i].fn();
            ran++;
        }
    }
    if (ran == 0) {
        fprintf(stderr, "No test_turbo_api case matched filter '%s'\n", case_filter);
        return 1;
    }
    puts("TURBO_API_PASS");
    return 0;
}
