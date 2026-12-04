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
    assert(!JS_IsException(val));
    int32_t out = 0;
    assert(JS_ToInt32(ctx, &out, val) == 0);
    JS_FreeValue(ctx, val);
    return out;
}

static void test_process_info_and_defaults(void)
{
    QJSTurboInfo info;
    assert(QJS_GetTurboInfo(NULL, &info) == 0);
    assert(info.struct_size == sizeof(QJSTurboInfo));
    assert(info.backend_name != NULL && info.backend_name[0] != '\0');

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
    QJSTurboOptions got;
    QJS_GetTurboDefaults(&got);
    assert(got.struct_size == sizeof(QJSTurboOptions));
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

    QJSTurboInfo info;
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

    QJSTurboInfo info;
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

    QJSTurboInfo info_eager, info_lazy;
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

int main(void)
{
#ifdef QJS_DEBUGGER
    assert(QJS_DebugIsSupported() == 1);
#else
    assert(QJS_DebugIsSupported() == 0);
#endif
    test_process_info_and_defaults();
    test_pic_only_no_tail_mode();
    test_warmup_and_purge();
    test_per_runtime_isolation();
    test_date_value_api();
    test_array_buffer_alias_and_transfer();
    test_array_buffer_memory_usage_and_oom();
    test_hybrid_gc_root_free_immediate_finalization();
    puts("TURBO_API_PASS");
    return 0;
}
