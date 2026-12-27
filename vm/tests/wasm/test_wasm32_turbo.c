/* Verification suite for the WASM32_TURBO Hot-Core Split-Loop backend.
 *
 * Exercises:
 *   - QJS_GetTurboInfo() backend identity and runtime/compile-time downgrade
 *   - max_align_t-aligned custom allocator tracking (zero live allocations)
 *   - In-Loop Arena JS->JS calls, deep recursion, and JS_SetMaxStackSize()
 *     stack-overflow trapping + clean arena unwind and runtime recovery
 *   - OP_perm3 / OP_perm4 (postfix property/element increment), OP_push_this,
 *     null/undefined/object equality, OP_add_loc string/float/int paths,
 *     dense & sparse Array.length, TypedArray .length own/subclass getters,
 *     mutable and immutable TypedArray writes (Int32/Uint8/Float64),
 *     Property IC, and for..of
 */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "quickjs-turbo.h"
#include "quickjs.h"
#include <assert.h>
#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct AllocStats {
    int64_t live_allocs;
    size_t live_bytes;
} AllocStats;

typedef union TestAllocHeader {
    size_t size;
    max_align_t align;
} TestAllocHeader;

_Static_assert(sizeof(TestAllocHeader) >= alignof(max_align_t),
               "TestAllocHeader must preserve max_align_t alignment");
_Static_assert(sizeof(TestAllocHeader) % alignof(max_align_t) == 0,
               "TestAllocHeader size must be a multiple of max_align_t alignment");

static void *tracked_calloc(void *opaque, size_t count, size_t size)
{
    AllocStats *st = (AllocStats *)opaque;
    if (count != 0 && size > SIZE_MAX / count)
        return NULL;
    size_t total = count * size;
    if (total > SIZE_MAX - sizeof(TestAllocHeader))
        return NULL;
    TestAllocHeader *hdr = (TestAllocHeader *)calloc(1, sizeof(TestAllocHeader) + total);
    if (!hdr)
        return NULL;
    hdr->size = total;
    st->live_allocs++;
    st->live_bytes += total;
    void *ret = hdr + 1;
    assert(((uintptr_t)ret % alignof(max_align_t)) == 0);
    return ret;
}

static void *tracked_malloc(void *opaque, size_t size)
{
    AllocStats *st = (AllocStats *)opaque;
    if (size > SIZE_MAX - sizeof(TestAllocHeader))
        return NULL;
    TestAllocHeader *hdr = (TestAllocHeader *)malloc(sizeof(TestAllocHeader) + size);
    if (!hdr)
        return NULL;
    hdr->size = size;
    st->live_allocs++;
    st->live_bytes += size;
    void *ret = hdr + 1;
    assert(((uintptr_t)ret % alignof(max_align_t)) == 0);
    return ret;
}

static void tracked_free(void *opaque, void *ptr)
{
    if (!ptr)
        return;
    assert(((uintptr_t)ptr % alignof(max_align_t)) == 0);
    AllocStats *st = (AllocStats *)opaque;
    TestAllocHeader *hdr = ((TestAllocHeader *)ptr) - 1;
    st->live_allocs--;
    st->live_bytes -= hdr->size;
    free(hdr);
}

static void *tracked_realloc(void *opaque, void *ptr, size_t size)
{
    if (!ptr)
        return tracked_malloc(opaque, size);
    if (size == 0) {
        tracked_free(opaque, ptr);
        return NULL;
    }
    if (size > SIZE_MAX - sizeof(TestAllocHeader))
        return NULL;
    assert(((uintptr_t)ptr % alignof(max_align_t)) == 0);
    AllocStats *st = (AllocStats *)opaque;
    TestAllocHeader *old_hdr = ((TestAllocHeader *)ptr) - 1;
    size_t old_size = old_hdr->size;
    TestAllocHeader *new_hdr = (TestAllocHeader *)realloc(old_hdr, sizeof(TestAllocHeader) + size);
    if (!new_hdr)
        return NULL;
    new_hdr->size = size;
    st->live_bytes = st->live_bytes - old_size + size;
    void *ret = new_hdr + 1;
    assert(((uintptr_t)ret % alignof(max_align_t)) == 0);
    return ret;
}

static size_t tracked_usable_size(const void *ptr)
{
    if (!ptr)
        return 0;
    assert(((uintptr_t)ptr % alignof(max_align_t)) == 0);
    return (((const TestAllocHeader *)ptr) - 1)->size;
}

static int32_t eval_i32(JSContext *ctx, const char *src, const char *name)
{
    JSValue v = JS_Eval(ctx, src, strlen(src), name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        fprintf(stderr, "UNEXPECTED EXCEPTION in %s: %s\n", name, msg ? msg : "(null)");
        if (msg)
            JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);
        assert(0);
    }
    int32_t out = 0;
    assert(JS_ToInt32(ctx, &out, v) == 0);
    JS_FreeValue(ctx, v);
    return out;
}

int main(void)
{
    AllocStats stats = {0, 0};
    JSMallocFunctions mf = {
        tracked_calloc, tracked_malloc, tracked_free, tracked_realloc, tracked_usable_size,
    };

    JSRuntime *rt = JS_NewRuntime2(&mf, &stats);
    assert(rt != NULL);
    JS_SetMaxStackSize(rt, 65536);

    QJSTurboInfo info = {0};
    assert(QJS_GetTurboInfo(rt, &info) == 0);
#if defined(QJS_TURBO_BACKEND_ID) && (QJS_TURBO_BACKEND_ID == 7) &&                                \
    !((defined(QJS_WASM_FALLBACK_PORTABLE) && QJS_WASM_FALLBACK_PORTABLE) ||                       \
      (defined(QJS_WASM_TAILCALL) && !QJS_WASM_TAILCALL))
    const int expect_wasm_turbo = 1;
#else
    const int expect_wasm_turbo = 0;
#endif
    if (expect_wasm_turbo) {
        assert(info.backend == QJS_TURBO_BACKEND_WASM32_TURBO);
        assert(strcmp(info.backend_name, "WASM32_TURBO") == 0);
        assert(info.native_vm_compiled == 1);
        assert(info.native_vm_active == 1);
    } else {
        assert(info.backend == QJS_TURBO_BACKEND_C_FALLBACK);
        assert(strcmp(info.backend_name, "C_FALLBACK") == 0);
        assert(info.native_vm_compiled == 0);
        assert(info.native_vm_active == 0);
    }
    printf("WASM32_TURBO_INFO backend=%s id=%d compiled=%u active=%u pic=%u pregen=%u\n",
           info.backend_name, (int)info.backend, (unsigned)info.native_vm_compiled,
           (unsigned)info.native_vm_active, (unsigned)info.property_ic_enabled,
           (unsigned)info.pregenerated_asm);

    /* Verify runtime frame_backend toggle behaves consistently with compiled state. */
    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.frame_backend = QJS_TURBO_OFF;
    assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.native_vm_active == 0);
    opts.frame_backend = QJS_TURBO_ON;
    assert(JS_SetRuntimeTurboOptions(rt, &opts) == 0);
    assert(QJS_GetTurboInfo(rt, &info) == 0);
    assert(info.native_vm_active == (uint8_t)expect_wasm_turbo);

    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != NULL);

    /* 1. Arithmetic, OSR loop ticks (>20,000 backedges), strings, arrays, IC, for..of, perm3/4 */
    int32_t r1 = eval_i32(
        ctx,
        "(function() {"
        "  let sum = 0;"
        "  for (let i = 0; i < 25000; i++) sum = (sum + i) | 0;"
        "  let o = { x: true, a: 1, b: 2 };"
        "  let r = o.x++;"
        "  if (r !== 1 || o.x !== 2) throw new Error('perm3');"
        "  let arr = [true, 10, 20];"
        "  let r2 = arr[0]++;"
        "  if (r2 !== 1 || arr[0] !== 2) throw new Error('perm4');"
        "  let sparse = []; sparse.length = 10;"
        "  if (sparse.length !== 10) throw new Error('sparse-len');"
        "  let dense = [1, 2, 3, 4]; dense.length = 2;"
        "  if (dense.length !== 2 || dense[1] !== 2) throw new Error('dense-len');"
        "  let fsum = 0.0;"
        "  for (let i = 0; i < 100; i++) fsum += i * 0.5;"
        "  let s = ''; for (let i = 0; i < 64; i++) s += 'x';"
        "  if (s.length !== 64) throw new Error('str-build');"
        "  let c = 'x'.concat('a','b','c','d','e','f','g','h');"
        "  if (c.length !== 9) throw new Error('str-concat');"
        "  let fof = 0; for (let v of [1, 2, 3, 4, 5]) fof += v;"
        "  let ta = new Int32Array(8); ta[3] = 77;"
        "  function Box(v) { this.v = v; }"
        "  Box.prototype.get = function() { return this.v === null ? -1 : this.v; };"
        "  let b = new Box(12);"
        "  if (b == null || b === undefined || null != undefined) throw new Error('eq');"
        "  return (fof === 15 && ta[3] === 77 && b.get() === 12 && Math.round(fsum) === 2475) ? 42 : 0;"
        "})();",
        "hot_ops.js");
    assert(r1 == 42);

    /* 2. TypedArray .length own/subclass getters and mutable/immutable element writes */
    int32_t r_ta = eval_i32(
        ctx,
        "(function() {"
        "  const ta = new Int32Array(8);"
        "  if (ta.length !== 8) throw new Error('ta-len-default');"
        "  Object.defineProperty(ta, 'length', { get() { return 91; }, configurable: true });"
        "  if (ta.length !== 91) throw new Error('ta-len-own-getter:' + ta.length);"
        "  class SubI32 extends Int32Array { get length() { return 37; } }"
        "  const sub = new SubI32(8);"
        "  if (sub.length !== 37) throw new Error('ta-len-sub-getter:' + sub.length);"
        "  function checkView(Ctor, initVal, mutVal, immVal) {"
        "    const ab = new ArrayBuffer(16);"
        "    const m = new Ctor(ab);"
        "    m[0] = initVal; m[1] = mutVal;"
        "    if (m[0] !== initVal || m[1] !== mutVal) throw new Error('mut-' + Ctor.name);"
        "    const immAb = ab.transferToImmutable();"
        "    const iv = new Ctor(immAb);"
        "    if (iv[0] !== initVal || iv[1] !== mutVal) throw new Error('imm-init-' + Ctor.name);"
        "    (function sloppy(a) { a[0] = immVal; a[1] = immVal; })(iv);"
        "    if (iv[0] !== initVal || iv[1] !== mutVal) throw new Error('imm-sloppy-' + Ctor.name);"
        "    (function strict(a) { 'use strict'; a[0] = immVal; a[1] = immVal; })(iv);"
        "    if (iv[0] !== initVal || iv[1] !== mutVal) throw new Error('imm-strict-' + Ctor.name);"
        "    if (Reflect.set(iv, 0, immVal) !== false) throw new Error('imm-reflect-' + Ctor.name);"
        "    if (iv[0] !== initVal || iv[1] !== mutVal) throw new Error('imm-after-' + Ctor.name);"
        "  }"
        "  checkView(Int32Array, 11, 22, 999);"
        "  checkView(Uint8Array, 7, 200, 123);"
        "  checkView(Float64Array, 1.5, 3.25, 9.75);"
        "  return 42;"
        "})();",
        "typed_array_semantics.js");
    assert(r_ta == 42);

    /* 3. Arena stack overflow trapping + clean unwind + runtime recovery */
    int32_t r2 =
        eval_i32(ctx,
                 "(function() {"
                 "  let caught = false;"
                 "  function boom(a, b, c, d) { return boom(a + 1, b, c, d); }"
                 "  try { boom(1, 2, 3, 4); } catch (e) { caught = /stack/i.test(e.message); }"
                 "  return caught ? (20 + 22) : 0;"
                 "})();",
                 "stack_overflow.js");
    assert(r2 == 42);

    /* 4. Nested exception unwind across multiple arena frames */
    int32_t r3 =
        eval_i32(ctx,
                 "(function() {"
                 "  function leaf(x) { if (x === 0) throw new Error('boom'); return leaf(x - 1); }"
                 "  try { leaf(40); } catch (e) { return e.message === 'boom' ? 42 : 0; }"
                 "  return 0;"
                 "})();",
                 "arena_unwind.js");
    assert(r3 == 42);

    /* 5. Wide-frame getter/setter fallback beyond 256 KiB fast arena while honoring rt->stack_size */
    JS_SetMaxStackSize(rt, 512 * 1024);
    int32_t r4 = eval_i32(
        ctx,
        "(function() {"
        "  const n = 2200;"
        "  const locals = 'var ' + Array.from({length: n}, (_, i) => 'v' + i).join(',') + ';';"
        "  const holder = { seed: 40 };"
        "  const acc = Function(locals + 'return this.seed + 2;');"
        "  const set = Function('v', locals + 'this.seed = v - 2;');"
        "  const badGet = Function(locals + 'throw new TypeError(\"wide-get-err\");');"
        "  const badSet = Function('v', locals + 'throw new TypeError(\"wide-set-err:\" + v);');"
        "  Object.defineProperty(holder, 'value', { get: acc, set: set });"
        "  Object.defineProperty(holder, 'boom', { get: badGet, set: badSet });"
        "  function read(o) { return o.value; }"
        "  function write(o) { o.seed = 0; o.value = 42; return o.seed + 2; }"
        "  function ordinary(o) { return acc.call(o); }"
        "  function readBoom(o) { return o.boom; }"
        "  function writeBoom(o) { o.boom = 7; return 0; }"
        "  const descend = Function('d', 'cb', 'o', locals +"
        "    'if (d === 0) return cb(o); return 0 + __qjs_descend(d - 1, cb, o);');"
        "  globalThis.__qjs_descend = descend;"
        "  for (const fn of [read, write, ordinary]) {"
        "    for (let i = 0; i < 80; i++) fn(holder);"
        "    for (const depth of [0, 12, 13, 14, 15, 16]) {"
        "      const got = descend(depth, fn, holder);"
        "      if (got !== 42) throw new Error('accessor-depth:' + depth + ':' + got);"
        "    }"
        "  }"
        "  for (let i = 0; i < 8; i++) {"
        "    try { readBoom(holder); } catch (e) {}"
        "    try { writeBoom(holder); } catch (e) {}"
        "  }"
        "  let gErr = '', sErr = '';"
        "  try { descend(15, readBoom, holder); } catch (e) { gErr = e.message; }"
        "  try { descend(15, writeBoom, holder); } catch (e) { sErr = e.message; }"
        "  if (gErr !== 'wide-get-err' || sErr !== 'wide-set-err:7')"
        "    throw new Error('accessor-exc:' + gErr + '|' + sErr);"
        "  let overflowed = false;"
        "  const deepRec = Function('o', locals + 'return o.self;');"
        "  const loopObj = {};"
        "  Object.defineProperty(loopObj, 'self', { get: function() { return deepRec(this); } });"
        "  try { loopObj.self; } catch (e) { overflowed = e instanceof RangeError; }"
        "  delete globalThis.__qjs_descend;"
        "  return overflowed ? 42 : 0;"
        "})();",
        "arena_accessor_fallback.js");
    assert(r4 == 42);

    JS_SetMaxStackSize(rt, 128 * 1024);
    int32_t r5 = eval_i32(
        ctx,
        "(function() {"
        "  const n = 2200;"
        "  const locals = 'var ' + Array.from({length: n}, (_, i) => 'v' + i).join(',') + ';';"
        "  const holder = { seed: 40 };"
        "  const acc = Function(locals + 'return this.seed + 2;');"
        "  Object.defineProperty(holder, 'value', { get: acc });"
        "  function read(o) { return o.value; }"
        "  for (let i = 0; i < 8; i++) read(holder);"
        "  const descend = Function('d', 'cb', 'o', locals +"
        "    'if (d === 0) return cb(o); return 0 + __qjs_descend128(d - 1, cb, o);');"
        "  globalThis.__qjs_descend128 = descend;"
        "  let caught = false;"
        "  try { descend(8, read, holder); } catch (e) { caught = e instanceof RangeError; }"
        "  delete globalThis.__qjs_descend128;"
        "  return caught ? 42 : 0;"
        "})();",
        "arena_accessor_small_limit.js");
    assert(r5 == 42);
    JS_SetMaxStackSize(rt, 256 * 1024);

    /* Regression: generator / async / async-generator frames must resolve
     * OP_SPECIAL_OBJECT_HOME_OBJECT from sf->cur_func (not JSAsyncFunctionState*). */
    int32_t r6 = eval_i32(
        ctx,
        "(function() {"
        "  const proto = { base: 10, get val() { return 12; } };"
        "  const obj = {"
        "    __proto__: proto,"
        "    *gen() { yield super.base + super.val; },"
        "    async *agen(x = super.base) { yield x + super.val; },"
        "    async *agenThrow(x = super.base, y = (() => { throw new Error('boom'); })()) {"
        "      yield x + y;"
        "    },"
        "    async afn() { return super.base + super.val; },"
        "  };"
        "  const g = obj.gen();"
        "  const r1 = g.next().value;"
        "  let caught = 0;"
        "  try { obj.agenThrow(); } catch (e) { if (e.message === 'boom') caught = 1; }"
        "  let asyncOut = 0;"
        "  obj.afn().then(v => { asyncOut += v; });"
        "  obj.agen().next().then(r => { asyncOut += r.value; });"
        "  globalThis.__qjs_super_async_get = () => asyncOut;"
        "  return (r1 === 22 && caught === 1) ? 42 : 0;"
        "})();",
        "generator_home_object_super.js");
    assert(r6 == 42);
    {
        JSContext *job_ctx = NULL;
        int jrc;
        while ((jrc = JS_ExecutePendingJob(rt, &job_ctx)) > 0) {}
        assert(jrc == 0);
    }
    int32_t r6_async = eval_i32(
        ctx,
        "(function(){ const v = globalThis.__qjs_super_async_get(); delete globalThis.__qjs_super_async_get; return v; })();",
        "generator_home_object_super_check.js");
    assert(r6_async == 44);

    /* Regression (B-WASM-1): dynamic new RegExp(pat, flags) cache hits & >16-slot eviction. */
    int32_t r7 =
        eval_i32(ctx,
                 "(function() {"
                 "  let hits = 0;"
                 "  for (let round = 0; round < 3; round++) {"
                 "    for (let i = 0; i < 24; i++) {"
                 "      const p = 'tok_' + i + '_([0-9]+)';"
                 "      const re1 = new RegExp(p, 'i');"
                 "      const re2 = new RegExp(p, 'i');"
                 "      const m1 = re1.exec('TOK_' + i + '_987');"
                 "      const m2 = re2.exec('tok_' + i + '_123');"
                 "      if (m1 && m1[1] === '987' && m2 && m2[1] === '123') hits++;"
                 "      const re3 = new RegExp(p, 'g');"
                 "      if (re3.test('tok_' + i + '_45') && !re3.test('TOK_' + i + '_45')) hits++;"
                 "    }"
                 "  }"
                 "  return hits;"
                 "})();",
                 "wasi_lre_compile_cache.js");
    assert(r7 == 144);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    assert(stats.live_allocs == 0 && stats.live_bytes == 0);
    printf("WASM32_TURBO_TEST_PASS live_allocs=0 live_bytes=0\n");
    return 0;
}
