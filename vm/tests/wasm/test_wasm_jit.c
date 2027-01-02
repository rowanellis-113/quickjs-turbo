/* Comprehensive regression, differential, OSR/Deopt, closure/IC, and zero-leak
 * test suite for QuickJS-Turbo WASM32_TURBO Adaptive Dual-Layer WASM-JIT.
 *
 * Runs both standalone under Wasmtime (verifying Layer 1 Zero-Call Register-IR
 * with 0 non-WASI imports) and under Node WASI via `test_wasi_jit_host.mjs`
 * (verifying Layer 2 dynamic `.wasm` compilation via `QJS_WasmJitBindHost`).
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"
#include "quickjs-turbo.h"
#include "src/wasm/wasi-jit-bridge.h"

typedef struct TrackAlloc {
    size_t live_allocs;
    size_t live_bytes;
    size_t peak_bytes;
} TrackAlloc;

typedef struct TrackHdr {
    size_t size;
    uint64_t magic;
} TrackHdr;

#define TRACK_MAGIC UINT64_C(0x574a495448445231)

static void *track_calloc(void *opaque, size_t count, size_t size)
{
    TrackAlloc *ta = (TrackAlloc *)opaque;
    if (size != 0 && count > (SIZE_MAX - sizeof(TrackHdr)) / size)
        return NULL;
    size_t bytes = count * size;
    TrackHdr *h = (TrackHdr *)calloc(1, sizeof(TrackHdr) + bytes);
    if (!h)
        return NULL;
    h->size = bytes;
    h->magic = TRACK_MAGIC;
    ta->live_allocs++;
    ta->live_bytes += bytes;
    if (ta->live_bytes > ta->peak_bytes)
        ta->peak_bytes = ta->live_bytes;
    return (void *)(h + 1);
}

static void *track_malloc(void *opaque, size_t size)
{
    TrackAlloc *ta = (TrackAlloc *)opaque;
    if (size > SIZE_MAX - sizeof(TrackHdr))
        return NULL;
    TrackHdr *h = (TrackHdr *)malloc(sizeof(TrackHdr) + size);
    if (!h)
        return NULL;
    h->size = size;
    h->magic = TRACK_MAGIC;
    ta->live_allocs++;
    ta->live_bytes += size;
    if (ta->live_bytes > ta->peak_bytes)
        ta->peak_bytes = ta->live_bytes;
    return (void *)(h + 1);
}

static void track_free(void *opaque, void *ptr)
{
    if (!ptr)
        return;
    TrackAlloc *ta = (TrackAlloc *)opaque;
    TrackHdr *h = ((TrackHdr *)ptr) - 1;
    assert(h->magic == TRACK_MAGIC);
    h->magic = 0;
    assert(ta->live_allocs > 0 && ta->live_bytes >= h->size);
    ta->live_allocs--;
    ta->live_bytes -= h->size;
    free(h);
}

static void *track_realloc(void *opaque, void *ptr, size_t size)
{
    if (!ptr)
        return track_malloc(opaque, size);
    if (size == 0) {
        track_free(opaque, ptr);
        return NULL;
    }
    TrackAlloc *ta = (TrackAlloc *)opaque;
    TrackHdr *old_h = ((TrackHdr *)ptr) - 1;
    assert(old_h->magic == TRACK_MAGIC);
    size_t old_sz = old_h->size;
    TrackHdr *nh = (TrackHdr *)realloc(old_h, sizeof(TrackHdr) + size);
    if (!nh)
        return NULL;
    nh->size = size;
    nh->magic = TRACK_MAGIC;
    ta->live_bytes = ta->live_bytes - old_sz + size;
    if (ta->live_bytes > ta->peak_bytes)
        ta->peak_bytes = ta->live_bytes;
    return (void *)(nh + 1);
}

static size_t track_usable_size(const void *ptr)
{
    if (!ptr)
        return 0;
    const TrackHdr *h = ((const TrackHdr *)ptr) - 1;
    assert(h->magic == TRACK_MAGIC);
    return h->size;
}

static const JSMallocFunctions track_mf = {
    track_calloc, track_malloc, track_free, track_realloc, track_usable_size,
};

static const char *DIFF_SUITE_JS =
    "(function() {\n"
    "  const out = [];\n"
    "  /* 1. Int32, wraparound (a+b)|0, (a*b)|0 2^53 edge, -0.0, >>> */\n"
    "  function arithKernel(n) {\n"
    "    let acc = 0;\n"
    "    for (let i = 1; i <= n; i++) {\n"
    "      acc = (acc + ((i * 2654435761) | 0)) | 0;\n"
    "      acc = (acc ^ (acc >>> 13)) | 0;\n"
    "      acc = (acc - (i << 3)) | 0;\n"
    "    }\n"
    "    return acc;\n"
    "  }\n"
    "  function mulBigEdge(a, b) { return (a * b) | 0; }\n"
    "  function negZeroCheck(a, b) { return 1 / (a * b); }\n"
    "  function divCheck(a, b) { return (a / b) + 0.25; }\n"
    "  for (let k = 0; k < 40; k++) {\n"
    "    out.push(arithKernel(35));\n"
    "    out.push(mulBigEdge(0x7fffffff, 0x7fffffff));\n"
    "    out.push(negZeroCheck(-1, 0) === -Infinity ? -999 : 999);\n"
    "    out.push(divCheck(6, 2), divCheck(7, 2));\n"
    "  }\n"
    "\n"
    "  /* 2. Float64 & NaN branch semantics */\n"
    "  function floatKernel(v, x) {\n"
    "    let s = 0.0;\n"
    "    for (let i = 0; i < 32; i++) {\n"
    "      s = s + v * 1.5 - (i * 0.125);\n"
    "    }\n"
    "    if (x < 5.0) return s + 10.0;\n"
    "    return s - 10.0;\n"
    "  }\n"
    "  for (let k = 0; k < 40; k++) {\n"
    "    out.push(Math.round(floatKernel(2.5, 3.0) * 100));\n"
    "    out.push(Math.round(floatKernel(2.5, NaN) * 100));\n"
    "  }\n"
    "\n"
    "  /* 3. Property IC (OWN, REPLACE, transition), Linked-list !== null, String concat */\n"
    "  function makeList(n) {\n"
    "    let head = null;\n"
    "    for (let i = 0; i < n; i++) head = { val: i + 1, tag: 'n', next: head };\n"
    "    return head;\n"
    "  }\n"
    "  function walkAndMutate(head) {\n"
    "    let sum = 0;\n"
    "    let s = '';\n"
    "    let cur = head;\n"
    "    while (cur !== null) {\n"
    "      sum += cur.val;\n"
    "      cur.val = cur.val + 1;\n"
    "      if ((sum & 3) === 0) s = s + cur.tag;\n"
    "      cur = cur.next;\n"
    "    }\n"
    "    return sum * 100 + s.length;\n"
    "  }\n"
    "  const lst = makeList(20);\n"
    "  for (let k = 0; k < 40; k++) out.push(walkAndMutate(lst));\n"
    "\n"
    "  /* 4. Dense Array & TypedArrays (Int32, Uint8, Uint8Clamped, Float64) */\n"
    "  const arr = [1, 2, 3, 4, 5, 6, 7, 8];\n"
    "  const i32a = new Int32Array(8);\n"
    "  const u8a = new Uint8Array(8);\n"
    "  const u8c = new Uint8ClampedArray([10, 200, 255, 4]);\n"
    "  const f64a = new Float64Array(8);\n"
    "  function arrayKernel(iter) {\n"
    "    let total = 0;\n"
    "    for (let i = 0; i < arr.length; i++) {\n"
    "      arr[i] = (arr[i] + iter + i) & 1023;\n"
    "      i32a[i] = arr[i] * -3;\n"
    "      u8a[i] = (arr[i] + 7) & 255;\n"
    "      f64a[i] = arr[i] * 0.5;\n"
    "      total += arr[i] + i32a[i] + u8a[i] + u8c[i & 3] + (f64a[i] * 2);\n"
    "    }\n"
    "    return total;\n"
    "  }\n"
    "  for (let k = 0; k < 40; k++) out.push(arrayKernel(k));\n"
    "\n"
    "  /* 5. Closures mutating captured outer locals across calls + TDZ check */\n"
    "  function closureOuter(seed) {\n"
    "    let x = seed;\n"
    "    const step = function(d) { x = x + d; return x * 2; };\n"
    "    let a = step(3);\n"
    "    x = x + 5;\n"
    "    let b = step(7);\n"
    "    return a + b + x;\n"
    "  }\n"
    "  for (let k = 0; k < 40; k++) out.push(closureOuter(k));\n"
    "  function tdzWrite(trigger) {\n"
    "    if (trigger) { x = { leakCheck: 123 }; }\n"
    "    let x = 42;\n"
    "    return x;\n"
    "  }\n"
    "  for (let k = 0; k < 35; k++) out.push(tdzWrite(false));\n"
    "  let tdzCaught = 0;\n"
    "  try { tdzWrite(true); } catch (e) { if (e instanceof ReferenceError) tdzCaught = 1; }\n"
    "  out.push(tdzCaught);\n"
    "\n"
    "  /* 6. Recursion, Cold Deopt Throw, and Top-Level Loop OSR */\n"
    "  function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }\n"
    "  out.push(fib(15));\n"
    "  function mayThrow(x) {\n"
    "    let y = x * 3 + 1;\n"
    "    if (x < 0) throw new RangeError('neg:' + x);\n"
    "    return y;\n"
    "  }\n"
    "  for (let k = 0; k < 40; k++) out.push(mayThrow(k));\n"
    "  let throwCaught = '';\n"
    "  try { mayThrow(-7); } catch (e) { throwCaught = e.message; }\n"
    "  out.push(throwCaught);\n"
    "\n"
    "  let osrSum = 0;\n"
    "  for (let i = 0; i < 500; i++) osrSum = (osrSum + i * 3) | 0;\n"
    "  out.push(osrSum);\n"
    "  function innerWork(n) { let s = 0; for (let i = 0; i < n; i++) s = (s + i) | 0; return s; }\n"
    "  function nestedTailDeopt(k, acc) {\n"
    "    let v = innerWork(20);\n"
    "    for (let j = 0; j < 8; j++) v = (v + j) | 0;\n"
    "    return k <= 0 ? (acc + v) : nestedTailDeopt(k - 1, acc + v);\n"
    "  }\n"
    "  for (let k = 0; k < 12; k++) out.push(nestedTailDeopt(4, k));\n"
    "\n"
    "  /* 7. Elided read-only arguments (strict & mapped), Function.prototype.call peeling,\n"
    "   *    sloppy primitive thisArg, ES6 class .call rejection, and Object.prototype getter coherence */\n"
    "  function sloppyEmit(type) {\n"
    "    const len = arguments.length;\n"
    "    const fn = this.handlers[type];\n"
    "    if (len === 1) return fn.call(this);\n"
    "    if (len === 2) return fn.call(this, arguments[1]);\n"
    "    if (len === 3) return fn.call(this, arguments[1], arguments[2]);\n"
    "    let acc = 0;\n"
    "    for (let i = 1; i < len; i++) acc += fn.call(this, arguments[i]);\n"
    "    return acc;\n"
    "  }\n"
    "  function strictEmit(type) {\n"
    "    'use strict';\n"
    "    const len = arguments.length;\n"
    "    const fn = this.handlers[type];\n"
    "    if (len === 2) return fn.call(this, arguments[1]);\n"
    "    if (len === 3) return fn.call(this, arguments[1], arguments[2]);\n"
    "    return fn.call(this, arguments[1], arguments[2], arguments[3]);\n"
    "  }\n"
    "  const emitter = {\n"
    "    base: 7,\n"
    "    handlers: {\n"
    "      a(x, y) { return this.base + (x | 0) + ((y || 0) * 2); },\n"
    "      b(x, y, z) { 'use strict'; return this.base + x + y + z; },\n"
    "      c(x) { if (x < 0) throw new RangeError('emit:' + x); return this.base + x; },\n"
    "    },\n"
    "    emit: sloppyEmit,\n"
    "    semit: strictEmit,\n"
    "  };\n"
    "  for (let k = 0; k < 40; k++) {\n"
    "    out.push(emitter.emit('a'));\n"
    "    out.push(emitter.emit('a', k));\n"
    "    out.push(emitter.emit('a', k, k + 1));\n"
    "    out.push(emitter.emit('a', 1, 2, 3));\n"
    "    out.push(emitter.semit('b', k, 2, 3));\n"
    "  }\n"
    "  let emitErr = '';\n"
    "  try { emitter.emit('c', -5); } catch (e) { emitErr = e.message; }\n"
    "  out.push(emitErr);\n"
    "\n"
    "  function sloppyThisType(a) { return typeof this + ':' + (this instanceof String ? this.valueOf() : '') + ':' + a; }\n"
    "  function strictThisType(a) { 'use strict'; return typeof this + ':' + String(this) + ':' + a; }\n"
    "  for (let k = 0; k < 35; k++) {\n"
    "    const dyn = 's' + k;\n"
    "    out.push(sloppyThisType.call(dyn, k));\n"
    "    out.push(sloppyThisType.call(null, k));\n"
    "    out.push(strictThisType.call(dyn, k));\n"
    "    out.push(strictThisType.call(undefined, k));\n"
    "  }\n"
    "  class BaseCtor {}\n"
    "  class SubCtor extends BaseCtor {}\n"
    "  let clsErr = 0;\n"
    "  for (let k = 0; k < 25; k++) {\n"
    "    try { BaseCtor.call({}); } catch (e) { if (e instanceof TypeError) clsErr++; }\n"
    "    try { SubCtor.call({}); } catch (e) { if (e instanceof TypeError) clsErr++; }\n"
    "  }\n"
    "  out.push(clsErr);\n"
    "\n"
    "  function mappedCalleeCheck(x, kCallee, kToStr) {\n"
    "    return arguments.length + ':' + arguments[0] + ':' + arguments[5] + ':' + (arguments[kCallee] === mappedCalleeCheck) + ':' + (arguments[kToStr] === Object.prototype.toString);\n"
    "  }\n"
    "  function strictCalleeCheck(x) {\n"
    "    'use strict';\n"
    "    return arguments[x];\n"
    "  }\n"
    "  for (let k = 0; k < 35; k++) {\n"
    "    out.push(mappedCalleeCheck(k, 'callee', 'toString'));\n"
    "    out.push(strictCalleeCheck(0));\n"
    "  }\n"
    "  let strictCalleeErr = 0;\n"
    "  try { strictCalleeCheck('callee'); } catch (e) { if (e instanceof TypeError) strictCalleeErr = 1; }\n"
    "  out.push(strictCalleeErr);\n"
    "\n"
    "  function protoSyncCheck(a, hk) {\n"
    "    const k1 = arguments[0];\n"
    "    const k2 = arguments[hk];\n"
    "    const k3 = arguments[0];\n"
    "    return a + ':' + k1 + ':' + k2 + ':' + k3 + ':' + arguments.length;\n"
    "  }\n"
    "  for (let k = 0; k < 35; k++) out.push(protoSyncCheck(10 + k, '__wjit_ev_hook__'));\n"
    "  Object.defineProperty(Object.prototype, '__wjit_ev_hook__', {\n"
    "    configurable: true,\n"
    "    get() { this[0] = 999; this.length = 77; return 42; },\n"
    "  });\n"
    "  try {\n"
    "    out.push(protoSyncCheck(10, '__wjit_ev_hook__'));\n"
    "    out.push(protoSyncCheck(20, '__wjit_ev_hook__'));\n"
    "  } finally {\n"
    "    delete Object.prototype.__wjit_ev_hook__;\n"
    "  }\n"
    "\n"
    "  function midFrameProtoMut(a, keyObj) {\n"
    "    const r = arguments[keyObj];\n"
    "    return a + ':' + r + ':' + arguments[0] + ':' + arguments.length;\n"
    "  }\n"
    "  for (let k = 0; k < 35; k++) out.push(midFrameProtoMut(10, 0));\n"
    "  const mutKey = {\n"
    "    toString() {\n"
    "      Object.defineProperty(Object.prototype, '__wjit_mid_hook__', {\n"
    "        configurable: true,\n"
    "        get() { this[0] = 888; this.length = 55; return 33; },\n"
    "      });\n"
    "      return '__wjit_mid_hook__';\n"
    "    },\n"
    "  };\n"
    "  try {\n"
    "    out.push(midFrameProtoMut(10, mutKey));\n"
    "  } finally {\n"
    "    delete Object.prototype.__wjit_mid_hook__;\n"
    "  }\n"
    "\n"
    "  /* 8. Arguments proto delete/throw unwind + escaped ctor arguments (incl. elided) + fn.call parity */\n"
    "  function wUnderArgDel(a, b) {\n"
    "    let s = 0;\n"
    "    for (let k = 0; k < 8; k++) s += (Number(arguments[1]) || 0) + (Number(a) || 0);\n"
    "    return s + ':' + a + ':' + String(arguments[0]) + ':' + (0 in arguments);\n"
    "  }\n"
    "  function wGetterThrow(a, b) {\n"
    "    let hit = 'none';\n"
    "    try { hit = String(arguments[1]); } catch (e) { hit = e.message; }\n"
    "    return hit + ':' + a + ':' + arguments[0];\n"
    "  }\n"
    "  function WSloppyCtor(x) { x = x + 5; return arguments; }\n"
    "  function WSloppyElidedCtor(x) { this.x = x; return arguments[1]; }\n"
    "  function wCallLeaf(u, v) { return (this ? (this.w | 0) : 0) + (u | 0) * 2 + (v | 0); }\n"
    "  for (let k = 0; k < 25; k++) {\n"
    "    wUnderArgDel(k);\n"
    "    wGetterThrow(k);\n"
    "    new WSloppyElidedCtor(k);\n"
    "    wCallLeaf.call({ w: k }, k, k + 1);\n"
    "  }\n"
    "  try {\n"
    "    Object.defineProperty(Object.prototype, '1', {\n"
    "      configurable: true, get() { delete this[0]; return 42; }\n"
    "    });\n"
    "    out.push('wdel=' + wUnderArgDel(9));\n"
    "  } finally { delete Object.prototype[1]; }\n"
    "  try {\n"
    "    Object.defineProperty(Object.prototype, '1', {\n"
    "      configurable: true, get() { this[0] = 333; throw new Error('wboom'); }\n"
    "    });\n"
    "    out.push('wth=' + wGetterThrow(8));\n"
    "  } finally { delete Object.prototype[1]; }\n"
    "  try {\n"
    "    Object.defineProperty(Object.prototype, '1', {\n"
    "      configurable: true, get() { this[0] = 444; return this; }\n"
    "    });\n"
    "    const wElCtor = new WSloppyElidedCtor(17);\n"
    "    out.push('welctor=' + wElCtor[0] + ':' + wElCtor.length);\n"
    "  } finally { delete Object.prototype[1]; }\n"
    "  const wEsc = [];\n"
    "  for (let k = 0; k < 20; k++) wEsc.push(new WSloppyCtor(k));\n"
    "  let wChurn = 0; for (let k = 0; k < 100; k++) wChurn += wCallLeaf.call({ w: 3 }, k, 1);\n"
    "  wEsc[10][0] += 50;\n"
    "  out.push('wesc=' + wEsc[0][0] + ',' + wEsc[10][0] + ',' + wEsc[19].length + ',' + wChurn);\n"
    "  return JSON.stringify(out);\n"
    "})();\n";

static uint8_t *read_file_bytes(const char *path, size_t *len_out)
{
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    assert(fseek(fp, 0, SEEK_END) == 0);
    long sz = ftell(fp);
    assert(sz > 32);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    assert(fread(buf, 1u, (size_t)sz, fp) == (size_t)sz);
    assert(fclose(fp) == 0);
    *len_out = (size_t)sz;
    return buf;
}

static char *append_tagged_str(char *base, const char *sep, const char *extra)
{
    size_t n1 = strlen(base), n2 = strlen(sep), n3 = strlen(extra);
    char *out = (char *)realloc(base, n1 + n2 + n3 + 1u);
    assert(out != NULL);
    memcpy(out + n1, sep, n2);
    memcpy(out + n1 + n2, extra, n3 + 1u);
    return out;
}

static char *run_suite_in_mode(const char *env_jit, const char *env_layer, TrackAlloc *ta_out,
                               bool test_purge_and_stack_overflow)
{
    if (env_jit)
        setenv("QJS_WASM_JIT", env_jit, 1);
    else
        unsetenv("QJS_WASM_JIT");
    if (env_layer)
        setenv("QJS_WASM_JIT_LAYER", env_layer, 1);
    else
        unsetenv("QJS_WASM_JIT_LAYER");

    const char *qbc_script_path = getenv("QJS_WJIT_QBC_SCRIPT");
    const char *qbc_module_path = getenv("QJS_WJIT_QBC_MODULE");
    uint8_t *qbc_script_buf = NULL, *qbc_module_buf = NULL;
    size_t qbc_script_len = 0, qbc_module_len = 0;
    if (qbc_script_path && qbc_script_path[0]) {
        qbc_script_buf = read_file_bytes(qbc_script_path, &qbc_script_len);
        assert(memcmp(qbc_script_buf, "QBC\0\2\0\0\0", 8) == 0 && (qbc_script_buf[9] & 1u) == 0u);
    }
    if (qbc_module_path && qbc_module_path[0]) {
        qbc_module_buf = read_file_bytes(qbc_module_path, &qbc_module_len);
        assert(memcmp(qbc_module_buf, "QBC\0\2\0\0\0", 8) == 0 && (qbc_module_buf[9] & 1u) == 1u);
    }

    TrackAlloc ta = {0};
    JSRuntime *rt = JS_NewRuntime2(&track_mf, &ta);
    assert(rt != NULL);
    JS_SetMaxStackSize(rt, 131072u);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    JSValue val =
        JS_Eval(ctx, DIFF_SUITE_JS, strlen(DIFF_SUITE_JS), "<wjit-diff>", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(val));
    const char *cstr = JS_ToCString(ctx, val);
    assert(cstr != NULL);
    char *copy = strdup(cstr);
    assert(copy != NULL);
    size_t base_len = strlen(copy);
    JS_FreeCString(ctx, cstr);
    JS_FreeValue(ctx, val);

    if (qbc_script_buf) {
        JSValue s_obj = JS_ReadObject(ctx, qbc_script_buf, qbc_script_len,
                                      JS_READ_OBJ_BYTECODE | QJS_READ_OBJ_STATIC_BUF);
        assert(!JS_IsException(s_obj));
        JSValue s_ev = JS_EvalFunction(ctx, s_obj);
        assert(!JS_IsException(s_ev));
        JS_FreeValue(ctx, s_ev);
        JSValue s_res =
            JS_Eval(ctx, "__qbcScriptRun(64)", 18, "<qbc-script-run>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(s_res));
        const char *s_txt = JS_ToCString(ctx, s_res);
        assert(s_txt != NULL);
        copy = append_tagged_str(copy, "|qbc_s=", s_txt);
        JS_FreeCString(ctx, s_txt);
        JS_FreeValue(ctx, s_res);
    }
    if (qbc_module_buf) {
        JSValue m_obj = JS_ReadObject(ctx, qbc_module_buf, qbc_module_len,
                                      JS_READ_OBJ_BYTECODE | QJS_READ_OBJ_STATIC_BUF);
        assert(!JS_IsException(m_obj) && JS_VALUE_GET_TAG(m_obj) == JS_TAG_MODULE);
        assert(JS_ResolveModule(ctx, m_obj) == 0);
        JSValue m_ev = JS_EvalFunction(ctx, JS_DupValue(ctx, m_obj));
        assert(!JS_IsException(m_ev));
        JS_FreeValue(ctx, m_ev);
        JSValue ns = JS_GetModuleNamespace(ctx, JS_VALUE_GET_PTR(m_obj));
        JSValue fn = JS_GetPropertyStr(ctx, ns, "runModule");
        assert(JS_IsFunction(ctx, fn));
        JSValue arg = JS_NewInt32(ctx, 64);
        JSValue m_res = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
        assert(!JS_IsException(m_res));
        const char *m_txt = JS_ToCString(ctx, m_res);
        assert(m_txt != NULL);
        copy = append_tagged_str(copy, "|qbc_m=", m_txt);
        JS_FreeCString(ctx, m_txt);
        JS_FreeValue(ctx, m_res);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, ns);
        JS_FreeValue(ctx, m_obj);
    }

    if (test_purge_and_stack_overflow) {
        /* Test JS_PurgePropertyIC mid-session + re-warmup + stack overflow recovery */
        JS_RunGC(rt);
        (void)JS_PurgePropertyIC(rt);
        JS_RunGC(rt);

        JSValue v2 = JS_Eval(ctx, DIFF_SUITE_JS, strlen(DIFF_SUITE_JS), "<wjit-after-purge>",
                             JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(v2));
        const char *s2 = JS_ToCString(ctx, v2);
        assert(s2 != NULL && strlen(s2) == base_len && memcmp(copy, s2, base_len) == 0);
        JS_FreeCString(ctx, s2);
        JS_FreeValue(ctx, v2);

        const char *so_js = "function inf(a) { return inf(a + 1) + 1; }\n"
                            "let caught = 0;\n"
                            "try { inf(1); } catch (e) { caught = 1; }\n"
                            "caught;\n";
        JSValue vso = JS_Eval(ctx, so_js, strlen(so_js), "<wjit-so>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(vso));
        int32_t c_so = 0;
        int r_so = JS_ToInt32(ctx, &c_so, vso);
        assert(r_so == 0 && c_so == 1);
        (void)r_so;
        (void)c_so;
        JS_FreeValue(ctx, vso);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    free(qbc_script_buf);
    free(qbc_module_buf);
    assert(ta.live_allocs == 0 && ta.live_bytes == 0);
    if (ta_out)
        *ta_out = ta;
    return copy;
}

int main(void)
{
    /* 1. Cold runtime startup/teardown must allocate and leak 0 bytes. */
    TrackAlloc cold_ta = {0};
    JSRuntime *cold_rt = JS_NewRuntime2(&track_mf, &cold_ta);
    assert(cold_rt != NULL);
    JS_FreeRuntime(cold_rt);
    assert(cold_ta.live_allocs == 0 && cold_ta.live_bytes == 0);

    const QJSWasmJitAbiTable *abi = QJS_WasmJitGetAbiTable();
    assert(abi != NULL);
    assert(abi->magic == QJS_WASM_JIT_ABI_MAGIC);
    assert(abi->version == QJS_WASM_JIT_ABI_VERSION);
    assert(abi->helper_count >= 10u);
    (void)abi;

    uint32_t stats_before[QJS_WJIT_STAT_COUNT] = {0};
    (void)QJS_WasmJitGetStats(stats_before);
    const char *env_jit = getenv("QJS_WASM_JIT");
    const char *env_layer = getenv("QJS_WASM_JIT_LAYER");

    /* 2. Run suite in active runtime configuration (Tier-0 when QJS_WASM_JIT=0,
     * Layer 1 on standalone WASI, or Layer 2 when QJS_WasmJitBindHost is bound). */
    TrackAlloc jit_ta = {0};
    unsetenv("QJS_WASM_JIT_ALL");
    char *res_active = run_suite_in_mode(env_jit, env_layer, &jit_ta, false);
    setenv("QJS_WASM_JIT_ALL", "1", 1);
    char *res_all = run_suite_in_mode(env_jit, env_layer, &jit_ta, true);
    unsetenv("QJS_WASM_JIT_ALL");
    assert(strcmp(res_active, res_all) == 0);
    free(res_all);

    uint32_t stats_after[QJS_WJIT_STAT_COUNT] = {0};
    uint32_t active_layer = QJS_WasmJitGetStats(stats_after);
    if (active_layer == 0u) {
        assert(stats_after[QJS_WJIT_STAT_L1_COMPILED] == stats_before[QJS_WJIT_STAT_L1_COMPILED]);
    } else {
        assert(stats_after[QJS_WJIT_STAT_L1_COMPILED] > stats_before[QJS_WJIT_STAT_L1_COMPILED]);
        if (active_layer == 2u) {
            assert(stats_after[QJS_WJIT_STAT_L2_COMPILED] >
                   stats_before[QJS_WJIT_STAT_L2_COMPILED]);
            assert(stats_after[QJS_WJIT_STAT_L2_ENTRIES] > stats_before[QJS_WJIT_STAT_L2_ENTRIES]);
        } else {
            assert(stats_after[QJS_WJIT_STAT_L1_ENTRIES] > stats_before[QJS_WJIT_STAT_L1_ENTRIES]);
        }
        assert(stats_after[QJS_WJIT_STAT_OSR_ENTRIES] > stats_before[QJS_WJIT_STAT_OSR_ENTRIES]);
    }

    uint64_t fnv = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)res_active; *p; p++) {
        fnv ^= (uint64_t)(*p);
        fnv *= UINT64_C(1099511628211);
    }

    QJSTurboInfo tinfo = {0};
    assert(QJS_GetTurboInfo(NULL, &tinfo) == 0);
    printf("WASM_JIT_TEST_PASS layer=%u l1_comp=%u l2_comp=%u l1_ent=%u l2_ent=%u osr=%u deopt=%u "
           "live_allocs=%zu live_bytes=%zu digest_len=%zu digest_fnv64=%016llx backend=%s\n",
           active_layer, stats_after[QJS_WJIT_STAT_L1_COMPILED],
           stats_after[QJS_WJIT_STAT_L2_COMPILED], stats_after[QJS_WJIT_STAT_L1_ENTRIES],
           stats_after[QJS_WJIT_STAT_L2_ENTRIES], stats_after[QJS_WJIT_STAT_OSR_ENTRIES],
           stats_after[QJS_WJIT_STAT_DEOPTS], jit_ta.live_allocs, jit_ta.live_bytes,
           strlen(res_active), (unsigned long long)fnv,
           tinfo.backend_name ? tinfo.backend_name : "unknown");
    free(res_active);

    /* 3. Verify oversized straight-line (> 16 KiB emitted .wasm) functions stay in Layer 1
     * without incurring synchronous host Layer 2 compilation when QJS_WASM_JIT_ALL is unset. */
    if (active_layer == 2u) {
        TrackAlloc cap_ta = {0};
        JSRuntime *cap_rt = JS_NewRuntime2(&track_mf, &cap_ta);
        assert(cap_rt != NULL);
        JSContext *cap_ctx = JS_NewContext(cap_rt);
        assert(cap_ctx != NULL);
        uint32_t sb[QJS_WJIT_STAT_COUNT] = {0}, sa[QJS_WJIT_STAT_COUNT] = {0};
        (void)QJS_WasmJitGetStats(sb);
        const char *gen_js =
            "const a = new Float64Array(64); for (let i = 0; i < 64; i++) a[i] = i + 0.5;\n"
            "let body = 'let s = 0.0; for (let r = 0; r < 2; r++) {';\n"
            "for (let i = 0; i < 48; i++) body += `a[${i}] = a[${(i+1)&63}] * 1.25 + ${i}; s += a[${i}];`;\n"
            "body += '} return s;';\n"
            "const bigFn = new Function('a', body);\n"
            "let acc = 0.0; for (let k = 0; k < 80; k++) acc += bigFn(a);\n"
            "Math.round(acc);\n";
        JSValue cv = JS_Eval(cap_ctx, gen_js, strlen(gen_js), "<wjit-l2-cap>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(cv));
        JS_FreeValue(cap_ctx, cv);
        (void)QJS_WasmJitGetStats(sa);
        assert(sa[QJS_WJIT_STAT_L1_COMPILED] == sb[QJS_WJIT_STAT_L1_COMPILED] + 1u);
        assert(sa[QJS_WJIT_STAT_L2_COMPILED] == sb[QJS_WJIT_STAT_L2_COMPILED]);
        assert(sa[QJS_WJIT_STAT_L1_ENTRIES] > sb[QJS_WJIT_STAT_L1_ENTRIES]);
        JS_FreeContext(cap_ctx);
        JS_FreeRuntime(cap_rt);
        assert(cap_ta.live_allocs == 0 && cap_ta.live_bytes == 0);
    }

    /* 4. Verify elided `arguments` functions recover cleanly to WJIT after Object.prototype
     *    JS_AutoInitProperty (both outside & inside active WJIT stack) AND invalidate across realms. */
    if (active_layer > 0u) {
        TrackAlloc ev_ta = {0};
        JSRuntime *ev_rt = JS_NewRuntime2(&track_mf, &ev_ta);
        assert(ev_rt != NULL);
        JSContext *ev_ctx = JS_NewContext(ev_rt);
        assert(ev_ctx != NULL);

        const char *ev_setup =
            "function evEmit(type) {\n"
            "  const fn = this.h[type];\n"
            "  const len = arguments.length;\n"
            "  if (len === 2) return fn.call(this, arguments[1]);\n"
            "  return fn.call(this, arguments[1], arguments[2]);\n"
            "}\n"
            "var __evObj = {\n"
            "  base: 5,\n"
            "  h: {\n"
            "    a(x, y) { return this.base + x + (y || 0); },\n"
            "    init(x) { ({}).hasOwnProperty('base'); ({}).valueOf(); return this.base + x; },\n"
            "  },\n"
            "  emit: evEmit,\n"
            "};\n"
            "function runEv(n, key) {\n"
            "  let s = 0;\n"
            "  for (let i = 0; i < n; i++) s += __evObj.emit(key, i & 7, 1);\n"
            "  return s;\n"
            "}\n";
        JSValue sv =
            JS_Eval(ev_ctx, ev_setup, strlen(ev_setup), "<wjit-ev-setup>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(sv));
        JS_FreeValue(ev_ctx, sv);

        /* Warm up evEmit into WJIT (L1/L2) */
        JSValue v1 = JS_Eval(ev_ctx, "runEv(50, 'a')", 14, "<wjit-ev-warm>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(v1));
        JS_FreeValue(ev_ctx, v1);

        /* Trigger Object.prototype JS_AutoInitProperty both externally (`toString`)
         * and while `evEmit` is active on the WJIT stack (`hasOwnProperty` + `valueOf`) */
        JSValue v2 = JS_Eval(ev_ctx, "({}).toString(); __evObj.emit('init', 3);", 41,
                             "<wjit-ev-autoinit>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(v2));
        JS_FreeValue(ev_ctx, v2);

        /* Subsequent calls MUST re-warm and re-enter WJIT (NOT permanently DECLINED!) */
        uint32_t eb[QJS_WJIT_STAT_COUNT] = {0}, ea[QJS_WJIT_STAT_COUNT] = {0};
        (void)QJS_WasmJitGetStats(eb);
        JSValue v3 = JS_Eval(ev_ctx, "runEv(80, 'a')", 14, "<wjit-ev-rewarm>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(v3));
        JS_FreeValue(ev_ctx, v3);
        (void)QJS_WasmJitGetStats(ea);
        uint32_t ent_idx =
            (active_layer == 2u) ? QJS_WJIT_STAT_L2_ENTRIES : QJS_WJIT_STAT_L1_ENTRIES;
        assert(ea[ent_idx] >= eb[ent_idx] + 20u);

        /* Cross-realm invalidation: realm B mutates realm A's Object.prototype */
        JSContext *ev_ctx2 = JS_NewContext(ev_rt);
        assert(ev_ctx2 != NULL);
        const char *xr_setup =
            "function xrCheck(a, hk) {\n"
            "  const k1 = arguments[0];\n"
            "  const k2 = arguments[hk];\n"
            "  const k3 = arguments[0];\n"
            "  return a + ':' + k1 + ':' + k2 + ':' + k3 + ':' + arguments.length;\n"
            "}\n"
            "for (let i = 0; i < 40; i++) xrCheck(10, '__xr_hook__');\n";
        JSValue xv1 =
            JS_Eval(ev_ctx, xr_setup, strlen(xr_setup), "<wjit-xr-a>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(xv1));
        JS_FreeValue(ev_ctx, xv1);

        JSValue a_oproto =
            JS_Eval(ev_ctx, "Object.prototype", 16, "<wjit-xr-op>", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsObject(a_oproto));
        JSValue g2 = JS_GetGlobalObject(ev_ctx2);
        assert(JS_SetPropertyStr(ev_ctx2, g2, "__otherProto", a_oproto) >= 0);
        JS_FreeValue(ev_ctx2, g2);

        const char *xr_mut = "Object.defineProperty(__otherProto, '__xr_hook__', {\n"
                             "  configurable: true,\n"
                             "  get() { this[0] = 999; this.length = 77; return 42; },\n"
                             "});\n";
        JSValue xm = JS_Eval(ev_ctx2, xr_mut, strlen(xr_mut), "<wjit-xr-b>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(xm));
        JS_FreeValue(ev_ctx2, xm);

        JSValue xr_res =
            JS_Eval(ev_ctx, "xrCheck(10, '__xr_hook__')", 26, "<wjit-xr-chk>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(xr_res));
        const char *xr_s = JS_ToCString(ev_ctx, xr_res);
        assert(xr_s != NULL && strcmp(xr_s, "999:10:42:999:77") == 0);
        JS_FreeCString(ev_ctx, xr_s);
        JS_FreeValue(ev_ctx, xr_res);

        JS_FreeContext(ev_ctx2);
        JS_FreeContext(ev_ctx);
        JS_FreeRuntime(ev_rt);
        assert(ev_ta.live_allocs == 0 && ev_ta.live_bytes == 0);
    }

    /* 5. Verify per-runtime QJS_TURBO_OPT_JIT_ON promotes to Layer 2 even when
     *    process default is QJS_TURBO_OPT_JIT_OFF (Gate A-3 qjs_wjit_mode_rt parity). */
    if (active_layer == 2u) {
        QJSTurboOptions def_off;
        QJS_TurboOptionsInit(&def_off);
        def_off.flags = QJS_TURBO_OPT_JIT_OFF;
        assert(QJS_SetTurboDefaults(&def_off) == 0);
        assert(QJS_WasmJitGetStats(NULL) == 0u);

        TrackAlloc rt_ta = {0};
        JSRuntime *rt_on = JS_NewRuntime2(&track_mf, &rt_ta);
        assert(rt_on != NULL);
        QJSTurboOptions rt_opts;
        QJS_TurboOptionsInit(&rt_opts);
        rt_opts.flags = QJS_TURBO_OPT_JIT_ON;
        assert(JS_SetRuntimeTurboOptions(rt_on, &rt_opts) == 0);

        JSContext *ctx_on = JS_NewContext(rt_on);
        assert(ctx_on != NULL);
        uint32_t lb[QJS_WJIT_STAT_COUNT] = {0}, la[QJS_WJIT_STAT_COUNT] = {0};
        (void)QJS_WasmJitGetStats(lb);
        const char *l2_js = "function rtOnLoop(n) {\n"
                            "  let s = 0;\n"
                            "  for (let i = 0; i < n; i++) s = (s + (i * 3)) | 0;\n"
                            "  return s;\n"
                            "}\n"
                            "let acc = 0;\n"
                            "for (let k = 0; k < 60; k++) acc = (acc + rtOnLoop(40)) | 0;\n"
                            "acc;\n";
        JSValue rv = JS_Eval(ctx_on, l2_js, strlen(l2_js), "<wjit-rt-on-l2>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(rv));
        int32_t rval = 0;
        assert(JS_ToInt32(ctx_on, &rval, rv) == 0 && rval == 140400);
        JS_FreeValue(ctx_on, rv);
        (void)QJS_WasmJitGetStats(la);
        assert(la[QJS_WJIT_STAT_L2_COMPILED] > lb[QJS_WJIT_STAT_L2_COMPILED]);
        assert(la[QJS_WJIT_STAT_L2_ENTRIES] > lb[QJS_WJIT_STAT_L2_ENTRIES]);

        JS_FreeContext(ctx_on);
        JS_FreeRuntime(rt_on);
        assert(rt_ta.live_allocs == 0 && rt_ta.live_bytes == 0);

        QJSTurboOptions def_rst;
        QJS_TurboOptionsInit(&def_rst);
        def_rst.flags = QJS_TURBO_OPT_JIT_DEFAULT;
        assert(QJS_SetTurboDefaults(&def_rst) == 0);
    }

    /* 6. Verify a hot function warmed under standalone AUTO / per-runtime JIT_OFF is NOT
     *    permanently declined and promotes to WJIT when dynamically switched to JIT_ON, then
     *    reflects jit_enabled == 0 cleanly when switched back to JIT_OFF. */
    {
        TrackAlloc dyn_ta = {0};
        JSRuntime *dyn_rt = JS_NewRuntime2(&track_mf, &dyn_ta);
        assert(dyn_rt != NULL);
        if (active_layer != 0u) {
            QJSTurboOptions off_o;
            QJS_TurboOptionsInit(&off_o);
            off_o.flags = QJS_TURBO_OPT_JIT_OFF;
            assert(JS_SetRuntimeTurboOptions(dyn_rt, &off_o) == 0);
        }
        QJSTurboInfo di = {0};
        assert(QJS_GetTurboInfo(dyn_rt, &di) == 0);
        assert(di.jit_enabled == 0u);

        JSContext *dyn_ctx = JS_NewContext(dyn_rt);
        assert(dyn_ctx != NULL);
        const char *def_fn = "function dynHot(n) {\n"
                             "  let s = 0;\n"
                             "  for (let i = 0; i < n; i++) s = (s + (i * 5)) | 0;\n"
                             "  return s;\n"
                             "}\n"
                             "globalThis.__dynRun = function(iters) {\n"
                             "  let a = 0;\n"
                             "  for (let k = 0; k < iters; k++) a = (a + dynHot(30)) | 0;\n"
                             "  return a;\n"
                             "};\n"
                             "__dynRun(40);\n";
        uint32_t s0[QJS_WJIT_STAT_COUNT] = {0}, s1[QJS_WJIT_STAT_COUNT] = {0},
                 s2[QJS_WJIT_STAT_COUNT] = {0};
        (void)QJS_WasmJitGetStats(s0);
        JSValue r_warm =
            JS_Eval(dyn_ctx, def_fn, strlen(def_fn), "<wjit-dyn-warm>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(r_warm));
        int32_t iv = 0;
        assert(JS_ToInt32(dyn_ctx, &iv, r_warm) == 0 && iv == 87000);
        JS_FreeValue(dyn_ctx, r_warm);
        (void)QJS_WasmJitGetStats(s1);
        assert(s1[QJS_WJIT_STAT_L1_COMPILED] == s0[QJS_WJIT_STAT_L1_COMPILED]);

        QJSTurboOptions on_o;
        QJS_TurboOptionsInit(&on_o);
        on_o.flags = QJS_TURBO_OPT_JIT_ON;
        assert(JS_SetRuntimeTurboOptions(dyn_rt, &on_o) == 0);
        assert(QJS_GetTurboInfo(dyn_rt, &di) == 0);
        assert(di.jit_enabled == 1u);

        const char *call40 = "__dynRun(40);";
        JSValue r_on =
            JS_Eval(dyn_ctx, call40, strlen(call40), "<wjit-dyn-on>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(r_on));
        assert(JS_ToInt32(dyn_ctx, &iv, r_on) == 0 && iv == 87000);
        JS_FreeValue(dyn_ctx, r_on);
        (void)QJS_WasmJitGetStats(s2);
        assert(s2[QJS_WJIT_STAT_L1_COMPILED] > s1[QJS_WJIT_STAT_L1_COMPILED]);
        if (active_layer == 2u)
            assert(s2[QJS_WJIT_STAT_L2_COMPILED] > s1[QJS_WJIT_STAT_L2_COMPILED]);

        QJSTurboOptions off2;
        QJS_TurboOptionsInit(&off2);
        off2.flags = QJS_TURBO_OPT_JIT_OFF;
        assert(JS_SetRuntimeTurboOptions(dyn_rt, &off2) == 0);
        assert(QJS_GetTurboInfo(dyn_rt, &di) == 0);
        assert(di.jit_enabled == 0u);
        const char *call10 = "__dynRun(10);";
        JSValue r_off2 =
            JS_Eval(dyn_ctx, call10, strlen(call10), "<wjit-dyn-off>", JS_EVAL_TYPE_GLOBAL);
        assert(!JS_IsException(r_off2));
        assert(JS_ToInt32(dyn_ctx, &iv, r_off2) == 0 && iv == 21750);
        JS_FreeValue(dyn_ctx, r_off2);

        JS_FreeContext(dyn_ctx);
        JS_FreeRuntime(dyn_rt);
        assert(dyn_ta.live_allocs == 0 && dyn_ta.live_bytes == 0);
    }
    return 0;
}
