/* QuickJS-Turbo TJIT Unit Tests: Part 3 (U61..U80) */
static int test_u61_v018_array_proto_homo_mega_and_push_pop_parity(void)
{
    const char *src =
        "(function() {\n"
        "  /* 1. Multi-growth Array.prototype.push / pop fast lanes + prototype/writable-length/sparse deopt */\n"
        "  function benchPushPop(rounds) {\n"
        "    let acc = 0;\n"
        "    for (let r = 0; r < rounds; r++) {\n"
        "      const tab = [];\n"
        "      for (let i = 0; i < 300; i++) {\n"
        "        tab.push(i);\n"
        "        tab.push(i + 1, i + 2);\n"
        "      }\n"
        "      acc = (acc + tab.length) | 0;\n"
        "      while (tab.length > 0) {\n"
        "        acc = (acc + tab.pop()) | 0;\n"
        "      }\n"
        "      const emptyPop = tab.pop();\n"
        "      if (emptyPop !== undefined) throw new Error('empty pop mismatch');\n"
        "    }\n"
        "    return acc;\n"
        "  }\n"
        "  const ppRes = benchPushPop(24);\n"
        "\n"
        "  /* Non-writable array length & custom Array.prototype.push/pop override deopt checks */\n"
        "  function pushOne(a, v) { return a.push(v); }\n"
        "  function popOne(a) { return a.pop(); }\n"
        "  for (let i = 0; i < 120; i++) { const t = [1]; pushOne(t, i); popOne(t); }\n"
        "  const ro = [10, 20];\n"
        "  Object.defineProperty(ro, 'length', { writable: false });\n"
        "  let roPushThrew = 0, roPopThrew = 0;\n"
        "  try { pushOne(ro, 30); } catch (e) { roPushThrew = (e instanceof TypeError) ? 1 : 0; }\n"
        "  try { popOne(ro); } catch (e) { roPopThrew = (e instanceof TypeError) ? 1 : 0; }\n"
        "  if (!roPushThrew || !roPopThrew || ro.length !== 2) throw new Error('readonly length deopt failed');\n"
        "\n"
        "  const origPush = Array.prototype.push;\n"
        "  let customCalls = 0;\n"
        "  Array.prototype.push = function(x) { customCalls++; return origPush.call(this, x + 100); };\n"
        "  const ca = [];\n"
        "  pushOne(ca, 7);\n"
        "  Array.prototype.push = origPush;\n"
        "  if (customCalls !== 1 || ca[0] !== 107) throw new Error('Array.prototype.push override deopt failed');\n"
        "\n"
        "  /* 2. Hashed & unhashed Array.prototype methods (slice, map, join, indexOf) without slow C miss */\n"
        "  function arrayProtoOps(n) {\n"
        "    const a = [3, 1, 4, 1, 5, 9];\n"
        "    let s = 0;\n"
        "    for (let i = 0; i < n; i++) {\n"
        "      const b = a.slice(1, 5);\n"
        "      s = (s + b.indexOf(5) + b.join(',').length + a.length) | 0;\n"
        "    }\n"
        "    return s;\n"
        "  }\n"
        "  const apRes = arrayProtoOps(150);\n"
        "\n"
        "  /* 3. 28-shape megamorphic AST & unhashed dictionary homomorphic own-slot load + slot-shift self-poisoning */\n"
        "  const astNodes = [];\n"
        "  for (let k = 0; k < 28; k++) {\n"
        "    const n = { kind: (k * 3 + 1) | 0, val: k };\n"
        "    n['extra_' + k] = k + 10;\n"
        "    astNodes.push(n);\n"
        "  }\n"
        "  const dictNodes = [];\n"
        "  for (let k = 0; k < 8; k++) {\n"
        "    const d = { kind: (k + 50) | 0, dropMe: 1 };\n"
        "    d['u_' + k] = k;\n"
        "    delete d.dropMe;\n"
        "    dictNodes.push(d);\n"
        "  }\n"
        "  function readKind(node) { return node.kind; }\n"
        "  function writeVal(node, v) { node.val = v; }\n"
        "  let megaSum = 0;\n"
        "  for (let r = 0; r < 160; r++) {\n"
        "    for (let i = 0; i < astNodes.length; i++) {\n"
        "      writeVal(astNodes[i], (r + i) | 0);\n"
        "      megaSum = (megaSum + readKind(astNodes[i]) + astNodes[i].val) | 0;\n"
        "    }\n"
        "    for (let j = 0; j < dictNodes.length; j++) {\n"
        "      megaSum = (megaSum + readKind(dictNodes[j])) | 0;\n"
        "    }\n"
        "  }\n"
        "  /* Feed shifted-slot object & getter object into already-Tier2 readKind to verify poisoning & getter deopt */\n"
        "  const shifted = { pad0: 1, pad1: 2, kind: 777 };\n"
        "  const withGetter = Object.defineProperty({}, 'kind', { get() { return 888; } });\n"
        "  for (let i = 0; i < 32; i++) {\n"
        "    megaSum = (megaSum + readKind(shifted) + readKind(withGetter) + readKind(astNodes[i & 15])) | 0;\n"
        "  }\n"
        "  return ((ppRes ^ apRes) + megaSum) | 0;\n"
        "})();\n";

    int32_t ref_val = 0, jit_val = 0;
    if (eval_i32_once("u61_interp", src, 1, &ref_val) != 0)
        return 1;
    if (eval_i32_once("u61_tjit", src, 0, &jit_val) != 0)
        return 1;
    CHECK(
        ref_val == jit_val && jit_val != 0,
        "u61 Tier-0 vs TJIT exact parity across Array push/pop grow, Array.prototype mega IC & homomorphic mega IC");
    return 0;
}

extern int qjs_tjit_debug_wx_arena_mode(void);

static int test_u62_lean_c1_c8_fallback_parity(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    if (jit_env && jit_env[0] == '1') {
        CHECK(qjs_tjit_debug_wx_arena_mode() >= 1, "u62 W^X arena mode active");
    }
    const char *src =
        "(() => {\n"
        "  let acc = 0;\n"
        "  class Box { #v = 0; constructor(v, opt) { this.#v = v; this.tag = extTag; if (opt && opt.extra) this.ex = 1; } get() { return this.#v; } add(d) { this.#v += d; return this.#v; } static has(o) { return #v in o; } }\n"
        "  var extTag = 7;\n"
        "  const m = new Map([['a', 10], ['b', 20], ['c', 30]]);\n"
        "  const s = new Set([1, 2, 3, 4]);\n"
        "  const dv = new DataView(new ArrayBuffer(16));\n"
        "  function addBias(x, y) { return (this.base + x + y) | 0; }\n"
        "  const SYM_A = Symbol('A'); globalThis.G_SYM = SYM_A;\n"
        "  function step(i) {\n"
        "    const b = new Box(i, { extra: false });\n"
        "    acc += b.add(2) + b.tag + (Box.has(b) ? 1 : 0);\n"
        "    const u = '【αβ_' + i + '】'.replace(/(\\d+)/g, '[$1]').split('_');\n"
        "    const gm = ('a1 b22 c333').match(/\\d+/g);\n"
        "    acc += u.length + gm.length + ('hello world').indexOf('world') + (('abc').includes('b') ? 1 : 0);\n"
        "    const d = new Date(1700000000000 + i * 60000);\n"
        "    acc += (d.getUTCFullYear() - 2000) + d.getUTCMinutes();\n"
        "    dv.setInt32(0, i * 17, true); dv.setFloat64(8, i + 0.5, false);\n"
        "    acc += dv.getInt32(0, true) + (dv.getFloat64(8, false) | 0);\n"
        "    m.set('k' + (i & 3), i);\n"
        "    for (const v of m.values()) acc += v;\n"
        "    for (const v of s) acc += v;\n"
        "    acc += addBias.call({ base: 5 }, i, 3);\n"
        "    const tv = (i & 1) ? 'str' : i;\n"
        "    if ('string' === typeof tv) acc += tv.charCodeAt(0);\n"
        "    const sv = (i & 1) ? SYM_A : null;\n"
        "    switch (sv) { case G_SYM: acc += 9; break; default: acc += 1; break; }\n"
        "    acc += [1, 2, 3, 4].slice(1, 3).filter(Boolean).length;\n"
        "  }\n"
        "  for (let i = 0; i < 96; i++) step(i);\n"
        "  return acc | 0;\n"
        "})();\n";
    int32_t ref_val = 0, jit_val = 0;
    if (eval_i32_once("u62_interp", src, 1, &ref_val) != 0)
        return 1;
    if (eval_i32_once("u62_tjit", src, 0, &jit_val) != 0)
        return 1;
    CHECK(ref_val == jit_val && jit_val != 0,
          "u62 C1-C8 lean fallback exact Tier-0 vs TJIT parity");
    return 0;
}

static int test_u63_proto_holder_pic_and_dict_int_parity(void)
{
    const char *src =
        "(() => {\n"
        "  function BI(kind) {\n"
        "    this.array = new Array();\n"
        "    if (kind === 1) { this.t = 8; this.s = 0; }\n"
        "    else if (kind === 2) { this.s = 0; this.t = 8; this.extra = 1; }\n"
        "    else { this.tag = 'c'; this.t = 8; this.s = 0; }\n"
        "  }\n"
        "  BI.prototype.am = function am3(i, x, w, j, c, n) {\n"
        "    const ta = this.array, wa = w.array;\n"
        "    const xl = x & 0x3fff, xh = x >> 14;\n"
        "    while (--n >= 0) {\n"
        "      let l = ta[i] & 0x3fff;\n"
        "      const h = ta[i++] >> 14;\n"
        "      const m = xh * l + h * xl;\n"
        "      l = xl * l + ((m & 0x3fff) << 14) + wa[j] + c;\n"
        "      c = (l >> 28) + (m >> 14) + xh * h;\n"
        "      wa[j++] = l & 0xfffffff;\n"
        "    }\n"
        "    return c;\n"
        "  };\n"
        "  function runOne(k) {\n"
        "    const a = new BI((k % 3) + 1), w = new BI(((k + 1) % 3) + 1);\n"
        "    let i = 8;\n"
        "    while (--i >= 0) { a.array[i] = (i * 173 + k) & 0xfffffff; w.array[i] = 0; w.array[i + 8] = 0; }\n"
        "    const c = a.am(0, 0x12345 + k, w, 0, 0, 8);\n"
        "    return (c ^ w.array[0] ^ w.array[7] ^ (w.array[99] === undefined ? 7 : 0)) | 0;\n"
        "  }\n"
        "  let acc = 0;\n"
        "  for (let k = 0; k < 120; k++) acc = (acc + runOne(k)) | 0;\n"
        "  BI.prototype.am = function(i, x, w, j, c, n) { return (x + n) | 0; };\n"
        "  for (let k = 0; k < 16; k++) acc = (acc + runOne(k)) | 0;\n"
        "  const d = {}; d[12] = 40; d[3] = 2;\n"
        "  Object.defineProperty(d, 5, { value: 99, writable: false, configurable: true });\n"
        "  for (let k = 0; k < 48; k++) { d[12] = (d[12] + d[3]) | 0; try { 'use strict'; d[5] = 1; } catch (_) {} }\n"
        "  return (acc ^ d[12] ^ d[5]) | 0;\n"
        "})();\n";
    int32_t ref_val = 0, jit_val = 0;
    if (eval_i32_once("u63_interp", src, 1, &ref_val) != 0)
        return 1;
    if (eval_i32_once("u63_tjit", src, 0, &jit_val) != 0)
        return 1;
    CHECK(ref_val == jit_val && jit_val != 0, "u63 3-way proto-holder PIC + dict int slot parity");
    return 0;
}

static int test_u64_r1_r3_regexp_4way_replace_split_parity(void)
{
    const char *src =
        "(() => {\n"
        "  const rxs = Array.from({length: 24}, (_, i) => new RegExp('t' + i + '_[0-9]+|[a-z]+', 'y'));\n"
        "  const dobj = { 0: 11, 7: 29 };\n"
        "  function runOne(k) {\n"
        "    const s = ('  a;b ; c;;d ' + k + '  ').substring(0);\n"
        "    const clean = s.replace(/^\\s*(\\S*(\\s+\\S+)*)\\s*$/, '$1').replace(/\\s+/g, '');\n"
        "    const parts = s.replace(/^\\s+|\\s+$/g, '').split(/\\s?;\\s?/);\n"
        "    const emp = 'aba'.split(/a*/).join('|') + ':' + ''.split(/a*/).length + ':' + ''.split(/x/).length + ':' + 'ab'.split(/$/).length;\n"
        "    const rx = rxs[k % 24]; rx.lastIndex = 0;\n"
        "    const m = rx.exec('t' + (k % 24) + '_42');\n"
        "    dobj[0] = (dobj[0] + (k & 3)) | 0;\n"
        "    return (clean.length + parts.length * 17 + emp.length + dobj[0] + dobj[7] + (m ? m[0].length : 0)) | 0;\n"
        "  }\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 80; i++) acc = (acc + runOne(i)) | 0;\n"
        "  const dSrc = Object.getOwnPropertyDescriptor(RegExp.prototype, 'source');\n"
        "  let srcHits = 0;\n"
        "  Object.defineProperty(RegExp.prototype, 'source', { get() { srcHits++; return ','; }, configurable: true });\n"
        "  acc = (acc + 'a,b,c'.split(/;/).length * 31 + srcHits * 13) | 0;\n"
        "  Object.defineProperty(RegExp.prototype, 'source', dSrc);\n"
        "  return acc | 0;\n"
        "})();\n";
    int32_t ref_val = 0, jit_val = 0;
    if (eval_i32_once("u64_interp", src, 1, &ref_val) != 0 ||
        eval_i32_once("u64_tjit", src, 0, &jit_val) != 0)
        return 1;
    CHECK(ref_val == jit_val && jit_val != 0, "u64 R1-R3 4-way cache + RJIT replace/split parity");
    return 0;
}

static int test_u65_g1_g2_ctor_full_shape_and_ext_const_parity(void)
{
    const char *src =
        "let EC = class {}; EC.Cruise = 4; globalThis.Shad = { K: 5 }; class T { constructor() { this.s = 0; } }\n"
        "const NC = { m() {} }.m; class BadSub { constructor(x) { this.a = x; this.b = 1; this.c = new NC(); if (x < 0) this.d = 2; } }\n"
        "let obsK = 0; class SubObs { constructor(p) { this.z = 1; obsK += Object.keys(p).length; } }\n"
        "class Loc8P { constructor(x) { let a=1,b=2,c=3,d=4,e=5,f=6; this.x = x; this.y = a+b+c+d+e+f; this.ch = new SubObs(this); this.w = () => x; } }\n"
        "class Leg { constructor(f) { this.p = undefined; this.n = undefined; this.f = f; this.a = 0; this.b = 0; this.c = 0; this.d = 0; this.e = 0; this.g = 0; this.h = 0; this.i = 0; this.j = false; this.k = false; this.ec = EC.Cruise; this.ff = 0; this.dr = 0; this.et = undefined; this.er = 0; this.ef = 0; } setP(x) { this.p = x; } }\n"
        "class L1 extends Leg {} class L2 extends Leg {} class L3 extends Leg {} class L4 extends L1 { constructor(f) { super(f); this.t = 1; } }\n"
        "class FP { constructor(n) { this.n = n; this.m = { k: 1 }; this.a = [n, 0]; this.fl = !n; this.t1 = new T(); this.t2 = new T(); this.ec = EC.Cruise; } }\n"
        "class UseShad { constructor() { this.a = 1; this.k = Shad.K; this.b = 2; } } let tdzErr = 0; try { new UseShad(); } catch (_) { tdzErr = 71; } let Shad = { K: 13 };\n"
        "(() => { const Cfg = { V: 7 }; let gh = 0, ncErr = 0; function Box(x) { this.x = x; this.v = Cfg.V; this.y = 2; }\n"
        "  for (let k = 0; k < 40; k++) { try { new BadSub(k); } catch (_) { ncErr++; } }\n"
        "  const cls = [Leg, L1, L2, L3, L4]; let s = tdzErr + ncErr, prev = null;\n"
        "  for (let i = 0; i < 220; i++) { if (i === 150) EC.Cruise = 9; const o = new cls[i % 5](i); o.setP(prev); prev = o; const fp = new FP(i); const bx = new Box(i); const lp = new Loc8P(i); const us = new UseShad(); s = (s + o.ec + fp.a[0] + fp.t2.s + bx.v + lp.y + us.k + (o.p ? o.p.f : 0)) | 0; }\n"
        "  Object.defineProperty(EC, 'Cruise', { get() { gh++; return 55; }, configurable: true }); Object.defineProperty(Cfg, 'V', { get() { gh++; return 33; }, configurable: true });\n"
        "  for (let i = 0; i < 8; i++) { const o = new L2(i); const bx = new Box(i); s = (s + o.ec + bx.v + Object.keys(o).length + gh) | 0; }\n"
        "  EC = new Proxy({ Cruise: 88 }, { get(t, p) { gh++; return t[p]; } }); for (let i = 0; i < 6; i++) s = (s + new L1(i).ec + gh) | 0;\n"
        "  s = (s + obsK + /;/[Symbol.split]('a;b;c', 2).length * 19 + /;/g[Symbol.replace]('a;b', ':').length * 11) | 0; return s | 0; })();\n";
    int32_t r = 0, j = 0, xr = 0;
    if (eval_i32_once("u65_i", src, 1, &r) != 0 || eval_i32_once("u65_j", src, 0, &j) != 0)
        return 1;
    const char *sB =
        "class EC {} EC.Cruise = 77; class F { constructor() { this.a = 1; this.ec = EC.Cruise; this.b = 2; } } F;";
    const char *sA =
        "class EC {} EC.Cruise = 11; function run() { let s = 0; for (let i = 0; i < 40; i++) s += new F().ec; return s; } run();";
    JSRuntime *rt = JS_NewRuntime();
    JSContext *cA = JS_NewContext(rt), *cB = JS_NewContext(rt);
    JSValue fB = JS_Eval(cB, sB, strlen(sB), "rb", JS_EVAL_TYPE_GLOBAL);
    JSValue gA = JS_GetGlobalObject(cA);
    JS_SetPropertyStr(cA, gA, "F", fB);
    JS_FreeValue(cA, gA);
    JSValue vA = JS_Eval(cA, sA, strlen(sA), "ra", JS_EVAL_TYPE_GLOBAL);
    (void)JS_ToInt32(cA, &xr, vA);
    JS_FreeValue(cA, vA);
    JS_FreeContext(cA);
    JS_FreeContext(cB);
    JS_FreeRuntime(rt);
    CHECK(r == j && j != 0 && xr == 3080, "u65 G1a+G1b+G2a + cross-realm + TDZ + put_loc8 parity");
    return 0;
}

typedef struct TJitAbufReentState {
    JSContext *ctx;
    JSValue raw_ab;
    int free_count;
    int realloc_count;
    int cb_observed_detached_and_zeroed;
    int reent_resize_threw_typeerror;
} TJitAbufReentState;

static void *tjit_test_reent_realloc(JSRuntime *rt, void *opaque, void *ptr, size_t size)
{
    TJitAbufReentState *st = (TJitAbufReentState *)opaque;
    (void)rt;
    if (size == 0) {
        st->free_count++;
        if (st->ctx && JS_IsObject(st->raw_ab)) {
            /* Re-enter Tier-1/Tier-2 JIT TypedArray reader and re-attempt detach inside free_func! */
            JS_DetachArrayBuffer(st->ctx, st->raw_ab);
            JSValue r =
                JS_Eval(st->ctx,
                        "(globalThis.__tjitAb.detached ? 10 : 0) +"
                        " (globalThis.__tjitReadTa(globalThis.__tjitU8) === undefined ? 5 : 0)",
                        103, "<tjit_ab_reent>", JS_EVAL_TYPE_GLOBAL);
            if (!JS_IsException(r)) {
                int32_t v = 0;
                JS_ToInt32(st->ctx, &v, r);
                if (v == 15)
                    st->cb_observed_detached_and_zeroed = 1;
            }
            JS_FreeValue(st->ctx, r);
        }
        free(ptr);
        return NULL;
    }
    st->realloc_count++;
    if (st->ctx && JS_IsObject(st->raw_ab)) {
        /* Re-entering resize or detach inside realloc_func must be blocked cleanly. */
        JS_DetachArrayBuffer(st->ctx, st->raw_ab);
        JSValue r2 = JS_Eval(
            st->ctx,
            "try { globalThis.__tjitRab.resize(8); 0; } catch (e) { e instanceof TypeError ? 1 : 0; }",
            88, "<tjit_rab_reent>", JS_EVAL_TYPE_GLOBAL);
        if (!JS_IsException(r2)) {
            int32_t threw = 0;
            JS_ToInt32(st->ctx, &threw, r2);
            if (threw == 1)
                st->reent_resize_threw_typeerror = 1;
        }
        JS_FreeValue(st->ctx, r2);
    }
    return realloc(ptr, size);
}

static int test_u65b_nonreentrant_external_array_buffer_jit_parity(void)
{
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "u65b JS_NewRuntime");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "u65b JS_NewContext");
    JSValue g = JS_GetGlobalObject(ctx);

    const char *warm_src = "globalThis.__tjitReadTa = function(ta) { return ta[0]; }; "
                           "const _w = new Uint8Array(8); _w[0] = 42; "
                           "for (let i = 0; i < 200; i++) globalThis.__tjitReadTa(_w);";
    JSValue wr = JS_Eval(ctx, warm_src, strlen(warm_src), "<u65b_warm>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(wr), "u65b warmup Tier-2 TypedArray reader");
    JS_FreeValue(ctx, wr);

    /* A. Raw JS_NewArrayBuffer pre-invalidates TypedArray views before invoking realloc_func. */
    TJitAbufReentState st;
    memset(&st, 0, sizeof(st));
    st.ctx = ctx;
    uint8_t *raw = (uint8_t *)malloc(16);
    CHECK(raw != NULL, "u65b malloc raw");
    memset(raw, 7, 16);
    JSValue ab = JS_NewArrayBuffer(ctx, raw, 16, 0, tjit_test_reent_realloc, &st, false);
    CHECK(!JS_IsException(ab), "u65b JS_NewArrayBuffer");
    st.raw_ab = ab;
    JS_SetPropertyStr(ctx, g, "__tjitAb", JS_DupValue(ctx, ab));
    JSValue mkv =
        JS_Eval(ctx, "globalThis.__tjitU8 = new Uint8Array(__tjitAb); __tjitReadTa(__tjitU8);", 71,
                "<u65b_v>", JS_EVAL_TYPE_GLOBAL);
    int32_t v0 = 0;
    JS_ToInt32(ctx, &v0, mkv);
    JS_FreeValue(ctx, mkv);
    CHECK(v0 == 7, "u65b initial Tier-2 TypedArray read");

    JS_DetachArrayBuffer(ctx, ab);
    CHECK(st.free_count == 1 && st.cb_observed_detached_and_zeroed == 1,
          "u65b raw JS_DetachArrayBuffer pre-zeroes views and blocks reentrant double-free");
    st.raw_ab = JS_UNDEFINED;
    JS_SetPropertyStr(ctx, g, "__tjitAb", JS_UNDEFINED);
    JS_SetPropertyStr(ctx, g, "__tjitU8", JS_UNDEFINED);
    JS_FreeValue(ctx, ab);

    /* B. Resizable external ArrayBuffer blocks re-entrant resize() and JS_DetachArrayBuffer(). */
    TJitAbufReentState st2;
    memset(&st2, 0, sizeof(st2));
    st2.ctx = ctx;
    uint8_t *raw2 = (uint8_t *)malloc(16);
    CHECK(raw2 != NULL, "u65b malloc raw2");
    memset(raw2, 5, 16);
    JSValue rab = JS_NewArrayBuffer(ctx, raw2, 16, 64, tjit_test_reent_realloc, &st2, false);
    CHECK(!JS_IsException(rab), "u65b JS_NewArrayBuffer resizable");
    st2.raw_ab = rab;
    JS_SetPropertyStr(ctx, g, "__tjitRab", JS_DupValue(ctx, rab));
    JSValue rsz = JS_Eval(ctx, "__tjitRab.resize(32); __tjitRab.byteLength;", 43, "<u65b_rab>",
                          JS_EVAL_TYPE_GLOBAL);
    int32_t blen = 0;
    CHECK(!JS_IsException(rsz) && JS_ToInt32(ctx, &blen, rsz) == 0 && blen == 32,
          "u65b resizable external ArrayBuffer resize");
    JS_FreeValue(ctx, rsz);
    CHECK(st2.realloc_count == 1 && st2.reent_resize_threw_typeerror == 1 && st2.free_count == 0,
          "u65b resizable realloc_func blocks reentrant resize/detach");
    st2.raw_ab = JS_UNDEFINED;
    JS_SetPropertyStr(ctx, g, "__tjitRab", JS_UNDEFINED);
    JS_FreeValue(ctx, rab);
    JS_SetPropertyStr(ctx, g, "__tjitReadTa", JS_UNDEFINED);
    JS_FreeValue(ctx, g);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

static int test_u80_mid_alloc_gc_cache_reentrancy(void)
{
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    /* Lower GC threshold so >600 KiB JSON.parse, s.slice, RegExp wide-to-narrow
     * captures, and dynamic o[k]=v all cross malloc_gc_threshold -> JS_RunGC ->
     * tjit_flush_pools mid-allocation. */
    JS_SetGCThreshold(rt, 65536);

    /* 1. Warm TJitRuntime + exercise JS-frame JSON.parse, s.slice, RegExp capture, and sk_cache */
    static const char src[] =
        "(() => {\n"
        "  const parts = [];\n"
        "  for (let i = 0; i < 45000; i++) parts.push('\"tok_' + i + '_abcdef\"');\n"
        "  const jsonStr = '[' + parts.join(',') + ']';\n"
        "  const parsed = JSON.parse(jsonStr);\n"
        "  if (parsed.length !== 45000 || parsed[0] !== 'tok_0_abcdef' || parsed[44999] !== 'tok_44999_abcdef')\n"
        "    throw new Error('json js mismatch');\n"
        "  const base = 'xx_key0_key1_key2_key3_key4_key5_key6_key7_key8_key9_yy';\n"
        "  function sliceAndPut(n) {\n"
        "    let acc = 0;\n"
        "    const keep = [];\n"
        "    for (let i = 0; i < n; i++) {\n"
        "      const o = {};\n"
        "      for (let j = 0; j < 10; j++) {\n"
        "        const k = base.slice(3 + j * 5, 7 + j * 5) + '_' + (i & 31);\n"
        "        const s = k.slice(0, 6);\n"
        "        o[s] = i + j;\n"
        "        acc += o[s];\n"
        "      }\n"
        "      if ((i & 7) === 0) keep.push(o);\n"
        "    }\n"
        "    return acc + keep.length;\n"
        "  }\n"
        "  const r1 = sliceAndPut(2000);\n"
        "  if (r1 <= 0) throw new Error('sliceAndPut bad');\n"
        "  const wide = '\\u03b1' + 'abcd_01 efgh_02 ijkl_03 mnop_04 '.repeat(400);\n"
        "  const m = wide.match(/[a-z]{4}_[0-9]{2}/g);\n"
        "  if (!m || m.length !== 1600) throw new Error('wide match bad');\n"
        "  return jsonStr;\n"
        "})()";
    JSValue jstr = JS_Eval(ctx, src, strlen(src), "<u80>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(jstr) || !JS_IsString(jstr)) {
        JS_FreeValue(ctx, jstr);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }

    /* 2. Top-level C JS_Call to JSON.parse (rt->current_stack_frame == NULL!):
     * triggers tjit_flush_pools -> free(substr_cache) mid-parse inside tjit_jp_make_unescaped_str. */
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue json_obj = JS_GetPropertyStr(ctx, global, "JSON");
    JSValue parse_fn = JS_GetPropertyStr(ctx, json_obj, "parse");
    int bad = 0;
    for (int round = 0; round < 3 && !bad; round++) {
        JSValue parsed = JS_Call(ctx, parse_fn, json_obj, 1, &jstr);
        if (JS_IsException(parsed)) {
            bad = 1;
        } else {
            int64_t len = 0;
            if (JS_GetLength(ctx, parsed, &len) != 0 || len != 45000)
                bad = 1;
            JS_FreeValue(ctx, parsed);
        }
    }
    JS_FreeValue(ctx, parse_fn);
    JS_FreeValue(ctx, json_obj);
    JS_FreeValue(ctx, global);
    JS_FreeValue(ctx, jstr);
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    JS_FreeRuntime(rt);
    /* 2 hard-unwind resident sentinel Error JSObjects (with 4 resident strings) stay on JSRuntime
     * until JS_FreeRuntime(rt); any cached substr_cache/sk_cache leak exceeds this baseline. */
    if (bad || mu.obj_count != 2 || mu.str_count > 4) {
        fprintf(stderr, "U80 failed: bad=%d str_count=%lld obj_count=%lld\n", bad,
                (long long)mu.str_count, (long long)mu.obj_count);
        return 1;
    }
    return 0;
}

static int test_inlined_zero_slot_throw_catch_args(void)
{
    const char *script =
        "var gErr = new TypeError('init');\n"
        "function checkThrows(ExpectedCtor, fn, msg) {\n"
        "  var caught = false;\n"
        "  try {\n"
        "    fn();\n"
        "  } catch (thrown) {\n"
        "    caught = true;\n"
        "    if (thrown.constructor !== ExpectedCtor) return 'bad_ctor:' + msg;\n"
        "  }\n"
        "  if (!caught) return 'missed:' + msg;\n"
        "  return ExpectedCtor.name + ':' + msg;\n"
        "}\n"
        "var acc = '';\n"
        "for (var i = 0; i < 40; i++) {\n"
        "  gErr = new RangeError('m' + i);\n"
        "  var r1 = checkThrows(TypeError, function () { gErr.stack = null; }, 'null_' + i);\n"
        "  var r2 = checkThrows(TypeError, function () { gErr.stack = 0; }, 'num_' + i);\n"
        "  var r3 = checkThrows(TypeError, function () { gErr.stack = undefined; }, 'undef_' + i);\n"
        "  if (r1 !== 'TypeError:null_' + i || r2 !== 'TypeError:num_' + i || r3 !== 'TypeError:undef_' + i) {\n"
        "    throw new Error('mismatch at ' + i + ': ' + r1 + ',' + r2 + ',' + r3);\n"
        "  }\n"
        "  acc = r2;\n"
        "}\n"
        "acc;\n";
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "inlined_zero_slot_throw_catch_args runtime");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "inlined_zero_slot_throw_catch_args context");
    JSValue val =
        JS_Eval(ctx, script, strlen(script), "<test_inl_zero_slot_catch>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "test_inlined_zero_slot_throw_catch_args exception: %s\n",
                s ? s : "(null)");
        if (s)
            JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    const char *res = JS_ToCString(ctx, val);
    int ok = (res != NULL && strcmp(res, "TypeError:num_39") == 0);
    if (res)
        JS_FreeCString(ctx, res);
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    CHECK(ok, "inlined_zero_slot_throw_catch_args result == TypeError:num_39");
    return 0;
}

static int test_u66_typed_array_own_prop_and_proto_mega_parity(void)
{
    const char *src =
        "(function () {\n"
        "  const ctors = [Uint8Array, Int16Array, Uint32Array, Float64Array];\n"
        "  function readOwnFoo(Ctor, tag) {\n"
        "    const sample = new Ctor([1, 2, 3]);\n"
        "    sample.foo = { tag };\n"
        "    return sample.foo.tag;\n"
        "  }\n"
        "  function readSpeciesFilter(Ctor, idx) {\n"
        "    const sample = new Ctor([40, 41, 42]);\n"
        "    let calls = 0;\n"
        "    sample.constructor = {};\n"
        "    sample.constructor[Symbol.species] = function (len) {\n"
        "      calls++;\n"
        "      return new Ctor(len);\n"
        "    };\n"
        "    const out = sample.filter(() => true);\n"
        "    return (calls === 1 && out.length === 3 && out[0] === 40) ? (idx + 1) : -1;\n"
        "  }\n"
        "  let sum = 0;\n"
        "  for (let i = 0; i < 40; i++) {\n"
        "    const C = ctors[i % ctors.length];\n"
        "    const t = readOwnFoo(C, i + 10);\n"
        "    if (t !== i + 10) return 'foo_mismatch:' + i + ':' + t;\n"
        "    const s = readSpeciesFilter(C, i);\n"
        "    if (s !== i + 1) return 'species_mismatch:' + i + ':' + s;\n"
        "    sum += t + s;\n"
        "  }\n"
        "  Object.prototype['-0'] = 42;\n"
        "  try {\n"
        "    function readNegZero(o) { return o['-0']; }\n"
        "    const plain = Object.create(Uint8Array.prototype);\n"
        "    const ta = new Uint8Array(1);\n"
        "    for (let i = 0; i < 40; i++) {\n"
        "      if (readNegZero(plain) !== 42) return 'plain_neg0:' + i;\n"
        "      if (readNegZero(ta) !== undefined) return 'ta_neg0:' + i;\n"
        "    }\n"
        "  } finally {\n"
        "    delete Object.prototype['-0'];\n"
        "  }\n"
        "  return 'ok:' + sum;\n"
        "})();";
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "u66 rt");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "u66 ctx");
    JSValue val = JS_Eval(ctx, src, strlen(src), "<u66_ta_own_prop>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(val), "u66 eval no exception");
    const char *s = JS_ToCString(ctx, val);
    CHECK(s != NULL && strcmp(s, "ok:2000") == 0, "u66 typed array own prop & mega proto parity");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

static int test_u67_sparse_dict_int_tail_inline_f64_loop_parity(void)
{
    const char *src =
        "var U67_FLAG = 4;\n"
        "(function () {\n"
        "  /* 1. Sparse JS_CLASS_ARRAY dict-int GET/PUT + self-ref + 6-arg loop */\n"
        "  var spA = [];\n"
        "  spA[100000] = 1;\n"
        "  for (var k = 0; k < 16; k++) spA[k] = (k * 17 + 3) & 0x3fff;\n"
        "  var spW = [];\n"
        "  spW[100000] = 1;\n"
        "  for (var k = 0; k < 20; k++) spW[k] = k + 1;\n"
        "  function amLike(i, x, w, j, c, n) {\n"
        "    while (--n >= 0) {\n"
        "      var l = spA[i++] & 0xff;\n"
        "      l = (l * x + w[j] + c) & 0xffff;\n"
        "      c = l >> 8;\n"
        "      w[j++] = l & 0xff;\n"
        "    }\n"
        "    return c;\n"
        "  }\n"
        "  var csum = 0;\n"
        "  for (var r = 0; r < 60; r++) csum += amLike(0, 3, spW, 0, 1, 12);\n"
        "  /* 2. OP_tail_call_method + OP_get_var inlining across property_ic_epoch bump & getter */\n"
        "  function Box(v) { this.s = v; }\n"
        "  Box.prototype.mark = function () { this.s = this.s | U67_FLAG; return this.s; };\n"
        "  function Wrap(b) { this.b = b; }\n"
        "  Wrap.prototype.go = function () { return this.b.mark(); };\n"
        "  var bx = new Box(1), wr = new Wrap(bx), gsum = 0;\n"
        "  for (var i = 0; i < 80; i++) {\n"
        "    bx.s = i & 3;\n"
        "    gsum += wr.go();\n"
        "    if (i === 35) globalThis.__u67EpochBump = 1;\n"
        "    if (i === 55) U67_FLAG = 8;\n"
        "  }\n"
        "  delete globalThis.__u67EpochBump;\n"
        "  /* 3. pure_f64_arr OP_insert3 + OP_put_array_el + OP_get_array_el + OP_inc/set_loc */\n"
        "  function f64Stencil(x, x0, a, invC) {\n"
        "    var cur = 1, last = 0, next = 2, lx = x[0];\n"
        "    for (var i = 1; i <= 12; i++) {\n"
        "      lx = x[cur] = (x0[cur] + a * (lx + x[++cur] + x[++last] + x[++next])) * invC;\n"
        "    }\n"
        "    return lx;\n"
        "  }\n"
        "  var xa = new Array(20), x0a = new Array(20);\n"
        "  for (var i = 0; i < 20; i++) { xa[i] = i * 0.25; x0a[i] = 1.5; }\n"
        "  var fsum = 0;\n"
        "  for (var t = 0; t < 40; t++) fsum += f64Stencil(xa, x0a, 0.5, 0.25);\n"
        "  /* 4. Class.create multi-field + small-bucket ctor pool borrow */\n"
        "  function mkCls(init) {\n"
        "    var C = function () { this.initialize.apply(this, arguments); };\n"
        "    C.prototype.initialize = init;\n"
        "    return C;\n"
        "  }\n"
        "  var Pair = mkCls(function (a, b) { this.a = a; this.b = b; });\n"
        "  var Wide = mkCls(function (v) { this.p1 = v; this.p2 = v + 1; this.p3 = v + 2; this.p4 = v + 3; this.p5 = v + 4; this.p6 = v + 5; });\n"
        "  var psum = 0;\n"
        "  for (var i = 0; i < 80; i++) {\n"
        "    var w = new Wide(i);\n"
        "    var p = new Pair(w.p1, w.p6);\n"
        "    psum += p.a + p.b;\n"
        "  }\n"
        "  if (!(fsum > 0 && Number.isFinite(fsum))) return 'bad_fsum:' + fsum;\n"
        "  return 'ok:' + csum + ':' + gsum + ':' + psum;\n"
        "})();";
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "u67 rt");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "u67 ctx");
    JSValue val = JS_Eval(ctx, src, strlen(src), "<u67_arm64_opt>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(val), "u67 eval no exception");
    const char *s = JS_ToCString(ctx, val);
    /* Verify exact parity against interpreter-only expected sum:
     * gsum: 56 iters with flag=4 (sum(i&3 | 4) for i=0..55 = 14*(4+5+6+7) = 308)
     *     + 24 iters with flag=8 (sum(i&3 | 8) for i=56..79 = 6*(8+9+10+11) = 228) = 536
     * psum: sum(i + i + 5) for i=0..79 = 2*3160 + 400 = 6720 */
    CHECK(s != NULL && strncmp(s, "ok:", 3) == 0 && strstr(s, ":536:6720") != NULL,
          "u67 sparse dict-int / tail-inline get_var / f64 insert3 / ctor pool parity");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

static int test_u68_wave4_poly_inline_fwd_tail_f64_bitops_pure_i32_arr(void)
{
    static const char src[] =
        "(function () {\n"
        "  /* 1. Polymorphic OP_get_field (primary + secondary[0..3]) & 1-level forwarding\n"
        "   *    OP_get_field2 + OP_tail_call_method inlining (DeltaBlue Plan/BinaryConstraint) */\n"
        "  function Ord(n) { this.elms = []; for (var i = 0; i < n; i++) this.elms.push(i + 1); }\n"
        "  Ord.prototype.size = function () { return this.elms.length; };\n"
        "  Ord.prototype.at = function (i) { return this.elms[i]; };\n"
        "  function Plan(n) { this.v = new Ord(n); }\n"
        "  Plan.prototype.size = function () { return this.v.size(); };\n"
        "  Plan.prototype.at = function (i) { return this.v.at(i); };\n"
        "  function readDir(o) { return (o.dir === 1) ? o.v1 : o.v2; }\n"
        "  var s1 = { dir: 1, v1: 11, v2: 22 };\n"
        "  var s2 = { a: 0, dir: 2, v1: 13, v2: 24 };\n"
        "  var s3 = { a: 0, b: 1, dir: 1, v1: 15, v2: 26 };\n"
        "  var s4 = { a: 0, b: 1, c: 2, dir: 2, v1: 17, v2: 28 };\n"
        "  var shapes = [s1, s2, s3, s4];\n"
        "  var pl = new Plan(6), acc = 0;\n"
        "  for (var r = 0; r < 120; r++) {\n"
        "    acc += readDir(shapes[r & 3]);\n"
        "    var sz = pl.size();\n"
        "    for (var k = 0; k < sz; k++) acc += pl.at(k);\n"
        "    if (r === 80) {\n"
        "      /* Mutate forwarded method mid-run to verify IC/target guard invalidation */\n"
        "      Ord.prototype.at = function (i) { return this.elms[i] * 2; };\n"
        "    }\n"
        "  }\n"
        "  /* 2. Float64-to-Int32 bitwise ToInt32 fast paths & edge cases */\n"
        "  function f64BitMix(arr) {\n"
        "    var s = 0;\n"
        "    for (var i = 0; i < arr.length; i++) {\n"
        "      var x = arr[i];\n"
        "      var a = x | 0;\n"
        "      var b = (x + 0.5) & 0xff;\n"
        "      var c = (x * 1.25) ^ 7;\n"
        "      var d = (x + 1.5) << 1;\n"
        "      var e = (x - 1.5) >> 1;\n"
        "      s = (s + a + b + c + d + e) | 0;\n"
        "    }\n"
        "    return s;\n"
        "  }\n"
        "  var fvals = [0.0, -0.0, 1.9, -1.9, 128.75, -128.75, 2147483647.4, -2147483648.4,\n"
        "               2147483648.0, -2147483649.0, 4294967297.5, NaN, Infinity, -Infinity];\n"
        "  var bsum = 0;\n"
        "  for (var r = 0; r < 60; r++) bsum = (bsum + f64BitMix(fvals)) | 0;\n"
        "  /* 3. pure_i32_arr sparse dict-int & fast-array this[i++] / w[j++] loop + deopt */\n"
        "  function am3Core(i, x, w, j, c, n) {\n"
        "    var xl = x & 0x3fff, xh = x >> 14;\n"
        "    while (--n >= 0) {\n"
        "      var l = this[i] & 0x3fff;\n"
        "      var h = this[i++] >> 14;\n"
        "      var m = xh * l + h * xl;\n"
        "      l = xl * l + ((m & 0x3fff) << 14) + w[j] + c;\n"
        "      c = (l >> 28) + (m >> 14) + xh * h;\n"
        "      w[j++] = l & 0xfffffff;\n"
        "    }\n"
        "    return c;\n"
        "  }\n"
        "  var spThis = []; spThis[1000] = 1; delete spThis[1000];\n"
        "  var spW = []; spW[1000] = 1; delete spW[1000];\n"
        "  var fastThis = new Array(16), fastW = new Array(16);\n"
        "  for (var k = 0; k < 16; k++) {\n"
        "    spThis[k] = (k * 1234567 + 91) & 0xfffffff;\n"
        "    spW[k] = (k * 7654321 + 17) & 0xfffffff;\n"
        "    fastThis[k] = spThis[k];\n"
        "    fastW[k] = spW[k];\n"
        "  }\n"
        "  var csum = 0;\n"
        "  for (var r = 0; r < 60; r++) {\n"
        "    csum = (csum + am3Core.call(spThis, 0, 0x123456, spW, 0, 3, 12)) | 0;\n"
        "    csum = (csum + am3Core.call(fastThis, 0, 0x123456, fastW, 0, 3, 12)) | 0;\n"
        "  }\n"
        "  /* Trigger clean deopt on non-int element inside pure_i32_arr loop */\n"
        "  spW[5] = '7';\n"
        "  csum = (csum + am3Core.call(spThis, 0, 5, spW, 0, 1, 8)) | 0;\n"
        "  return (acc ^ bsum ^ csum ^ spW[4] ^ fastW[4]) | 0;\n"
        "})();";
    return run_js_expect_i32("U68_wave4_poly_fwd_f64bit_i32arr", src, 0);
}

static int run_stripped_bc_i32_once(const char *label, const uint8_t *bc_buf, size_t bc_len,
                                    int force_interp, int32_t *out_val)
{
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    char saved_jit[16] = {0};
    int had_prev = (prev_jit != NULL);
    if (had_prev)
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
    if (force_interp)
        setenv("QJS_BASELINE_JIT", "0", 1);

    JSRuntime *rt = JS_NewRuntime();
    if (force_interp) {
        if (had_prev)
            setenv("QJS_BASELINE_JIT", saved_jit, 1);
        else
            unsetenv("QJS_BASELINE_JIT");
    }
    CHECK(rt != NULL, label);
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, label);

    JSValue fn = JS_ReadObject(ctx, bc_buf, bc_len, JS_READ_OBJ_BYTECODE);
    CHECK(!JS_IsException(fn), "U69 JS_ReadObject stripped bytecode failed");
    JSValue val = JS_EvalFunction(ctx, fn);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "[%s] (interp=%d) JS exception: %s\n", label, force_interp,
                s ? s : "<exc>");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    CHECK(JS_ToInt32(ctx, out_val, val) == 0, "U69 non-int32 result");
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

static int test_u69_stripped_bytecode_captured_arg_and_tdz(void)
{
    static const char src[] =
        "(function () {\n"
        "  function sink(cb, a, b) {\n"
        "    cb();\n"
        "    return a.v + b.length;\n"
        "  }\n"
        "  function outerArg(argObj, n) {\n"
        "    let locStr = 's_' + n;\n"
        "    function mut() {\n"
        "      argObj = { v: n + 100 };\n"
        "      locStr = 'm_' + (n * 3);\n"
        "    }\n"
        "    const r = sink(mut, argObj, locStr);\n"
        "    return r + argObj.v + locStr.length;\n"
        "  }\n"
        "  function outerClass(argObj, k) {\n"
        "    class Holder {\n"
        "      swap() {\n"
        "        argObj = { v: k + 7 };\n"
        "        return argObj.v;\n"
        "      }\n"
        "    }\n"
        "    const h = new Holder();\n"
        "    const before = argObj.v;\n"
        "    const after = h.swap();\n"
        "    return before + after + argObj.v;\n"
        "  }\n"
        "  function outerTdz(flag, k) {\n"
        "    const readLate = () => late;\n"
        "    if (flag) {\n"
        "      try { readLate(); return -1000; } catch (e) { if (!(e instanceof ReferenceError)) return -2000; }\n"
        "    }\n"
        "    let late = k + 11;\n"
        "    const bump = () => { late += 5; return late; };\n"
        "    return readLate() + bump() + late;\n"
        "  }\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    const orig = { v: i };\n"
        "    acc = (acc + outerArg(orig, i) + orig.v) | 0;\n"
        "    const orig2 = { v: i + 1 };\n"
        "    acc = (acc + outerClass(orig2, i) + orig2.v) | 0;\n"
        "    acc = (acc + outerTdz((i & 7) === 0, i)) | 0;\n"
        "  }\n"
        "  return acc;\n"
        "})();";

    JSRuntime *crt = JS_NewRuntime();
    CHECK(crt != NULL, "U69 compile rt");
    JSContext *cctx = JS_NewContext(crt);
    CHECK(cctx != NULL, "U69 compile ctx");
    JSValue comp = JS_Eval(cctx, src, strlen(src), "<u69-stripped>",
                           JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    CHECK(!JS_IsException(comp), "U69 compile failed");
    size_t bc_len = 0;
    uint8_t *bc_buf = JS_WriteObject(cctx, &bc_len, comp,
                                     JS_WRITE_OBJ_BYTECODE | JS_WRITE_OBJ_STRIP_SOURCE |
                                         JS_WRITE_OBJ_STRIP_DEBUG);
    JS_FreeValue(cctx, comp);
    CHECK(bc_buf != NULL && bc_len > 0, "U69 JS_WriteObject stripped failed");

    int32_t jit_res = 0, ref_res = 0;
    int rc0 = run_stripped_bc_i32_once("U69_stripped_jit", bc_buf, bc_len, 0, &jit_res);
    int rc1 = run_stripped_bc_i32_once("U69_stripped_ref", bc_buf, bc_len, 1, &ref_res);
    js_free(cctx, bc_buf);
    JS_FreeContext(cctx);
    JS_FreeRuntime(crt);
    CHECK(rc0 == 0 && rc1 == 0, "U69 eval failed");
    if (jit_res != ref_res) {
        fprintf(stderr, "U69 mismatch: jit=%" PRId32 " ref=%" PRId32 "\n", jit_res, ref_res);
        return 1;
    }
    return 0;
}

static int test_u70_fast_fmod_and_date_ieee754_parity(void)
{
    static const char src[] =
        "(function () {\n"
        "  function modFn(a, b) { return a % b; }\n"
        "  var acc = 0;\n"
        "  for (var i = 0; i < 600; i++) {\n"
        "    if (!Object.is(modFn(-4, 2), -0)) return 1;\n"
        "    if (!Object.is(modFn(-4, -2), -0)) return 2;\n"
        "    if (modFn(-7, 3) !== -1) return 3;\n"
        "    if (modFn(7, -3) !== 1) return 4;\n"
        "    if (modFn(-7, -3) !== -1) return 5;\n"
        "    if (!Object.is(modFn(-2147483648, -1), -0)) return 6;\n"
        "    if (modFn(1734700000123, 1000) !== 123) return 7;\n"
        "    if (modFn(1734700000123, -1000) !== 123) return 8;\n"
        "    if (modFn(5.5, 1) !== 0.5) return 9;\n"
        "    if (modFn(-5.5, 1) !== -0.5) return 10;\n"
        "    if (!Object.is(modFn(-5.0, 1.0), -0)) return 11;\n"
        "    if (modFn(0.25, 1) !== 0.25) return 12;\n"
        "    if (modFn(-0.25, 2) !== -0.25) return 13;\n"
        "    if (modFn(5.5, 2) !== 1.5) return 14;\n"
        "    if (!Number.isNaN(modFn(10, 0))) return 15;\n"
        "    if (!Number.isNaN(modFn(Infinity, 2))) return 16;\n"
        "    if (modFn(3.5, Infinity) !== 3.5) return 17;\n"
        "    if (!Object.is(modFn(-0, 1), -0)) return 18;\n"
        "    acc += (modFn(1734700000000 + i, 97) | 0);\n"
        "  }\n"
        "  var d = new Date(Date.UTC(2026, -13, 15, 12, 30, 45));\n"
        "  if (d.getUTCFullYear() !== 2024 || d.getUTCMonth() !== 11 || d.getUTCDate() !== 15) return 19;\n"
        "  return (acc & 0x7fffffff) ^ 0x1234;\n"
        "})();";
    return run_js_expect_i32("U70_fast_fmod_date_ieee754", src, 0);
}

static int run_u71_on_runtime(int force_interp, char *out_buf, size_t out_cap)
{
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    char saved_jit[64];
    int had_prev = 0;
    if (prev_jit) {
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
        had_prev = 1;
    }
    if (force_interp)
        setenv("QJS_BASELINE_JIT", "0", 1);
    JSRuntime *rt = JS_NewRuntime();
    if (force_interp) {
        if (had_prev)
            setenv("QJS_BASELINE_JIT", saved_jit, 1);
        else
            unsetenv("QJS_BASELINE_JIT");
    }
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    const char *src =
        "(function() {\n"
        "  /* 1. OP_array_from(0..4) + inlined empty array + recycling */\n"
        "  function mkEmpty() { return []; }\n"
        "  function packArrays(i) {\n"
        "    const a0 = [];\n"
        "    const a1 = [i];\n"
        "    const a2 = [i, 's' + (i & 3)];\n"
        "    const a3 = [i, i + 1, i + 2];\n"
        "    const a4 = [i, i + 1, { v: i }, mkEmpty()];\n"
        "    return a0.length + a1[0] + a2[1].length + a3[2] + a4[2].v + a4[3].length;\n"
        "  }\n"
        "  /* 2. Pre-sized OP_object {} (Zod generateFastpass + z.record + early return) */\n"
        "  function buildFastObj(inp, early) {\n"
        "    const res = {};\n"
        "    if (early) return res;\n"
        "    res.a = inp.a;\n"
        "    res.b = inp.b;\n"
        "    res.c = inp.c;\n"
        "    res.d = inp.d;\n"
        "    res.e = inp.e;\n"
        "    res.f = inp.f;\n"
        "    return res;\n"
        "  }\n"
        "  function buildRecord(keys, vals) {\n"
        "    const payload = { value: null, issues: [] };\n"
        "    payload.value = {};\n"
        "    for (let i = 0; i < keys.length; i++) {\n"
        "      payload.value[keys[i]] = vals[i];\n"
        "    }\n"
        "    return payload;\n"
        "  }\n"
        "  /* 3. OP_in fast stub: own hit, unset miss, proto hit, late proto mutation, delete, numeric, Proxy */\n"
        "  function checkIn(o) {\n"
        "    let bits = 0;\n"
        "    if ('a' in o) bits |= 1;\n"
        "    if ('missing_u71' in o) bits |= 2;\n"
        "    if ('toString' in o) bits |= 4;\n"
        "    if ('late_u71' in o) bits |= 8;\n"
        "    if ('0' in o) bits |= 16;\n"
        "    return bits;\n"
        "  }\n"
        "  /* 4. OP_close_loc fast skip: mixed uncaptured & captured loop lexical let */\n"
        "  function closeLocMix(arr) {\n"
        "    const fns = [];\n"
        "    let sum = 0;\n"
        "    for (const v of arr) {\n"
        "      let x = v * 2 + 1;\n"
        "      if ((v & 7) === 0) {\n"
        "        fns.push(() => x);\n"
        "      }\n"
        "      sum += x;\n"
        "    }\n"
        "    for (let i = 0; i < fns.length; i++) sum += fns[i]();\n"
        "    return sum;\n"
        "  }\n"
        "  let acc = 0;\n"
        "  const recKeys = ['k_env', 'k_region', 'k_tier', 'k_owner', 'k_ver'];\n"
        "  const numArr = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 14, 16];\n"
        "  const sample = { a: 1, b: 2, c: 3, d: 4, e: 5, f: 6 };\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    acc = (acc + packArrays(i)) | 0;\n"
        "    const fo = buildFastObj(sample, (i & 15) === 0);\n"
        "    acc = (acc + (fo.f || 0)) | 0;\n"
        "    const rec = buildRecord(recKeys, [i, 'us', true, 'ops', i + 1]);\n"
        "    acc = (acc + rec.value.k_env + rec.issues.length) | 0;\n"
        "    acc = (acc + checkIn(sample)) | 0;\n"
        "    acc = (acc + closeLocMix(numArr)) | 0;\n"
        "  }\n"
        "  /* Late prototype mutation must invalidate TJIT_ISTR_SLOT_UNSET */\n"
        "  const beforeLate = checkIn(sample);\n"
        "  Object.prototype.late_u71 = 99;\n"
        "  const afterLate = checkIn(sample);\n"
        "  delete Object.prototype.late_u71;\n"
        "  const afterDelProto = checkIn(sample);\n"
        "  /* Own property delete + numeric key + Proxy has trap */\n"
        "  const mut = { a: 1, '0': 7 };\n"
        "  const bMut0 = checkIn(mut);\n"
        "  delete mut.a;\n"
        "  const bMut1 = checkIn(mut);\n"
        "  let proxyHits = 0;\n"
        "  const prx = new Proxy({ a: 1 }, { has(t, k) { proxyHits++; return k === 'missing_u71' || (k in t); } });\n"
        "  const bPrx = checkIn(prx);\n"
        "  return [acc, beforeLate, afterLate, afterDelProto, bMut0, bMut1, bPrx, proxyHits].join('|');\n"
        "})();";

    JSValue v = JS_Eval(ctx, src, strlen(src), "u71_zod_hono.js", JS_EVAL_TYPE_GLOBAL);
    int bad = 0;
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "U71 exception (interp=%d): %s\n", force_interp, es ? es : "?");
        if (es)
            JS_FreeCString(ctx, es);
        JS_FreeValue(ctx, exc);
        bad = 1;
    } else {
        const char *s = JS_ToCString(ctx, v);
        if (!s) {
            bad = 1;
        } else {
            snprintf(out_buf, out_cap, "%s", s);
            JS_FreeCString(ctx, s);
        }
    }
    JS_FreeValue(ctx, v);
    /* Second context on same runtime exercises arr_pool_ctx / arr_pool_ash switch */
    JSContext *ctx2 = JS_NewContext(rt);
    if (ctx2) {
        const char *src2 =
            "(function(){ let s=0; for(let i=0;i<60;i++){ const a=[i,i+1]; s+=a[1]; } return s; })()";
        JSValue v2 = JS_Eval(ctx2, src2, strlen(src2), "u71_ctx2.js", JS_EVAL_TYPE_GLOBAL);
        int32_t s2 = 0;
        if (JS_IsException(v2)) {
            JSValue e2 = JS_GetException(ctx2);
            JS_FreeValue(ctx2, e2);
            bad = 1;
        } else if (JS_ToInt32(ctx2, &s2, v2) != 0 || s2 != 1830) {
            bad = 1;
        }
        JS_FreeValue(ctx2, v2);
        JS_FreeContext(ctx2);
    }
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    if (mu.obj_count != 2) {
        fprintf(stderr,
                "U71 leak detected (interp=%d): obj_count=%lld, str_count=%lld, shape_count=%lld\n",
                force_interp, (long long)mu.obj_count, (long long)mu.str_count,
                (long long)mu.shape_count);
        bad = 1;
    }
    JS_FreeRuntime(rt);
    return bad ? 1 : 0;
}

static int test_u71_zod_hono_array_objlit_in_closeloc_parity(void)
{
    char jit_out[256], ref_out[256];
    jit_out[0] = '\0';
    ref_out[0] = '\0';
    CHECK(run_u71_on_runtime(0, jit_out, sizeof(jit_out)) == 0, "U71 JIT run failed");
    CHECK(run_u71_on_runtime(1, ref_out, sizeof(ref_out)) == 0, "U71 Tier-0 ref run failed");
    if (strcmp(jit_out, ref_out) != 0) {
        fprintf(stderr, "U71 mismatch: jit='%s' ref='%s'\n", jit_out, ref_out);
        return 1;
    }
    return 0;
}

static int test_u72_pic_get_field_xmm_reload_parity(void)
{
    static const char src[] =
        "(function () {\n"
        "  function clobberXmm(k) {\n"
        "    let x0 = k * 1.125, x1 = k * 2.25, x2 = k * 3.375, x3 = k * 4.5;\n"
        "    for (let j = 0; j < 20; j++) {\n"
        "      x0 += 0.5; x1 += 1.5; x2 += 2.5; x3 += 3.5;\n"
        "    }\n"
        "    return (x0 + x1 + x2 + x3) * 0.001;\n"
        "  }\n"
        "  for (let w = 0; w < 64; w++) clobberXmm(w);\n"
        "  const getterObj = { _k: 3 };\n"
        "  Object.defineProperty(getterObj, 'v', {\n"
        "    get() { return clobberXmm(this._k) + 1.5; }\n"
        "  });\n"
        "  const shapes = [\n"
        "    { v: 1.5 },\n"
        "    { a: 1, v: 2.5 },\n"
        "    { a: 1, b: 2, v: 3.5 },\n"
        "    { a: 1, b: 2, c: 3, v: 4.5 },\n"
        "    { a: 1, b: 2, c: 3, d: 4, v: 5.5 },\n"
        "    { a: 1, b: 2, c: 3, d: 4, e: 5, v: 6.5 },\n"
        "    getterObj,\n"
        "  ];\n"
        "  function runPoly(arr) {\n"
        "    let a = 1.25, b = 2.5, c = 3.75, d = 4.5;\n"
        "    for (let i = 0; i < arr.length; i++) {\n"
        "      const x = arr[i].v;\n"
        "      a += x * 0.5;\n"
        "      b += a * 0.25;\n"
        "      c += b * 0.125;\n"
        "      d += c * 0.0625;\n"
        "    }\n"
        "    return Math.round((a + b + c + d) * 1000) | 0;\n"
        "  }\n"
        "  function runPeep(arr) {\n"
        "    let a = 5.5, b = 6.25, c = 7.75, d = 8.125;\n"
        "    let acc = 0.0;\n"
        "    for (let i = 0; i < arr.length; i++) {\n"
        "      const o = arr[i];\n"
        "      if (o.v > 0.0) acc += o.v;\n"
        "      a += 0.25; b += 0.5; c += 0.75; d += 1.0;\n"
        "    }\n"
        "    return Math.round((a + b + c + d + acc) * 100) | 0;\n"
        "  }\n"
        "  const protoBase = { v: 7.5 };\n"
        "  const protoChild = Object.create(protoBase);\n"
        "  protoChild.k = 1;\n"
        "  function runBracket(arr) {\n"
        "    let a = 2.25, b = 3.5, c = 4.75, d = 5.125;\n"
        "    for (let i = 0; i < arr.length; i++) {\n"
        "      const o = arr[i];\n"
        "      const x = o['v'];\n"
        "      a += x * 0.5; b += a * 0.25; c += b * 0.125; d += c * 0.0625;\n"
        "    }\n"
        "    return Math.round((a + b + c + d) * 1000) | 0;\n"
        "  }\n"
        "  const warmPoly = [];\n"
        "  for (let i = 0; i < 40; i++) warmPoly.push(shapes[i % 4]);\n"
        "  const mixPoly = [];\n"
        "  for (let i = 0; i < 70; i++) mixPoly.push(i % 9 === 0 ? protoChild : shapes[i % shapes.length]);\n"
        "  let out = 0;\n"
        "  for (let r = 0; r < 60; r++) {\n"
        "    out = (out + runPoly(r < 25 ? warmPoly : mixPoly)) | 0;\n"
        "    out = (out + runPeep(r < 25 ? warmPoly : mixPoly)) | 0;\n"
        "    out = (out + runBracket(r < 25 ? warmPoly : mixPoly)) | 0;\n"
        "  }\n"
        "  return out;\n"
        "})();";
    return run_js_expect_i32("U72_pic_get_field_xmm_reload", src, 0);
}

typedef struct U73MigrState {
    JSRuntime *rt;
    JSContext *ctx;
    int32_t res_t1;
    int32_t res_t2;
    int32_t res_t3;
    int err;
} U73MigrState;

static int u73_eval_i32(JSContext *ctx, const char *code, const char *fname, int32_t *out)
{
    JSValue v = JS_Eval(ctx, code, strlen(code), fname, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, exc);
        fprintf(stderr, "U73 exception in %s: %s\n", fname, s ? s : "<exc>");
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, exc);
        return -1;
    }
    int rc = JS_ToInt32(ctx, out, v);
    JS_FreeValue(ctx, v);
    return rc;
}

static void *u73_thread1_init_and_warm(void *arg)
{
    U73MigrState *st = (U73MigrState *)arg;
    st->rt = JS_NewRuntime();
    if (!st->rt) {
        st->err = 1;
        return NULL;
    }
    st->ctx = JS_NewContext(st->rt);
    if (!st->ctx) {
        st->err = 2;
        return NULL;
    }
    static const char setup_src[] =
        "globalThis.__u73_zbt = /([a-z]+)=([0-9]+)/;\n"
        "globalThis.__u73_bt  = /(a+)+b/;\n"
        "globalThis.__u73_alt = /(foo|bar)+([0-9]+)/;\n"
        "globalThis.__u73_run = function (iters) {\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < iters; i++) {\n"
        "    const m1 = globalThis.__u73_zbt.exec('xx foo=' + (100 + i) + ' yy');\n"
        "    if (m1) acc += m1[1].length + (m1[2] | 0);\n"
        "    const m2 = globalThis.__u73_bt.exec('aaaaab');\n"
        "    if (m2) acc += m2[0].length;\n"
        "    const m3 = globalThis.__u73_alt.exec('zz foobar' + (i & 7));\n"
        "    if (m3) acc += m3[0].length + (m3[2] | 0);\n"
        "  }\n"
        "  return acc | 0;\n"
        "};\n"
        "globalThis.__u73_run(80);\n";
    if (u73_eval_i32(st->ctx, setup_src, "<u73_t1>", &st->res_t1) != 0)
        st->err = 3;
    return NULL;
}

static void *u73_thread2_migrate_and_churn(void *arg)
{
    U73MigrState *st = (U73MigrState *)arg;
    JS_UpdateStackTop(st->rt);
    static const char step2_src[] =
        "(function () {\n"
        "  const a = globalThis.__u73_run(80);\n"
        "  let b = 0;\n"
        "  for (let i = 0; i < 40; i++) {\n"
        "    const tmp = new RegExp('([a-z]+)_' + (i & 3) + '([0-9]+)');\n"
        "    const m = tmp.exec('zz key_' + (i & 3) + '42');\n"
        "    if (m) b += m[1].length + (m[2] | 0);\n"
        "  }\n"
        "  return (a + b) | 0;\n"
        "})();";
    if (u73_eval_i32(st->ctx, step2_src, "<u73_t2>", &st->res_t2) != 0)
        st->err = 4;
    JS_RunGC(st->rt);
    return NULL;
}

static void *u73_thread3_verify_and_free(void *arg)
{
    U73MigrState *st = (U73MigrState *)arg;
    JS_UpdateStackTop(st->rt);
    static const char step3_src[] = "globalThis.__u73_run(80);";
    if (u73_eval_i32(st->ctx, step3_src, "<u73_t3>", &st->res_t3) != 0)
        st->err = 5;
    JS_FreeContext(st->ctx);
    JS_FreeRuntime(st->rt);
    st->ctx = NULL;
    st->rt = NULL;
    return NULL;
}

static void *u73_thread_free_roundtrip(void *arg)
{
    U73MigrState *st = (U73MigrState *)arg;
    JS_UpdateStackTop(st->rt);
    static const char drop_src[] =
        "globalThis.__u73_rt_re = null;\n"
        "for (let i = 0; i < 32; i++) new RegExp('evict_long_padding_bucket_regex_' + i);\n"
        "1;";
    int32_t dummy = 0;
    if (u73_eval_i32(st->ctx, drop_src, "<u73_rt_drop>", &dummy) != 0)
        st->err = 6;
    JS_RunGC(st->rt);
    static const char realloc_src[] =
        "globalThis.__u73_cands = [];\n"
        "for (let i = 0; i < 64; i++) globalThis.__u73_cands.push(new RegExp('^(?:foo_bbbb_2222_zzzz)$'));\n"
        "1;";
    if (u73_eval_i32(st->ctx, realloc_src, "<u73_rt_realloc>", &dummy) != 0)
        st->err = 7;
    return NULL;
}

static int test_u73_rjit_cross_thread_runtime_migration(void)
{
    U73MigrState st;
    memset(&st, 0, sizeof(st));
    pthread_t th1, th2, th3;
    CHECK(pthread_create(&th1, NULL, u73_thread1_init_and_warm, &st) == 0, "U73 spawn T1");
    CHECK(pthread_join(th1, NULL) == 0, "U73 join T1");
    CHECK(st.err == 0 && st.rt != NULL && st.ctx != NULL, "U73 T1 init/warm ok");

    CHECK(pthread_create(&th2, NULL, u73_thread2_migrate_and_churn, &st) == 0, "U73 spawn T2");
    CHECK(pthread_join(th2, NULL) == 0, "U73 join T2");
    CHECK(st.err == 0, "U73 T2 migrated exec ok");

    CHECK(pthread_create(&th3, NULL, u73_thread3_verify_and_free, &st) == 0, "U73 spawn T3");
    CHECK(pthread_join(th3, NULL) == 0, "U73 join T3");
    CHECK(st.err == 0, "U73 T3 migrated exec/free ok");
    CHECK(st.res_t1 == st.res_t3, "U73 T1 and T3 deterministic RegExp results match");
    CHECK(st.res_t2 > st.res_t1, "U73 T2 churn result positive");

    /* Round-trip A -> B (free + GC) -> A (allocate disjoint sticky_bm RegExp at reused addr) */
    U73MigrState rt_st;
    memset(&rt_st, 0, sizeof(rt_st));
    rt_st.rt = JS_NewRuntime();
    CHECK(rt_st.rt != NULL, "U73 roundtrip rt");
    rt_st.ctx = JS_NewContext(rt_st.rt);
    CHECK(rt_st.ctx != NULL, "U73 roundtrip ctx");
    static const char rt_a1[] = "globalThis.__u73_rt_re = new RegExp('^(?:foo_aaaa_1111_zzzz)$');\n"
                                "(function () {\n"
                                "  let s = 0;\n"
                                "  for (let i = 0; i < 64; i++) {\n"
                                "    if (globalThis.__u73_rt_re.exec('foo_aaaa_1111_zzzz')) s++;\n"
                                "  }\n"
                                "  return s | 0;\n"
                                "})();";
    CHECK(u73_eval_i32(rt_st.ctx, rt_a1, "<u73_rt_a1>", &rt_st.res_t1) == 0 && rt_st.res_t1 == 64,
          "U73 roundtrip A1 warm");
    pthread_t th_b;
    CHECK(pthread_create(&th_b, NULL, u73_thread_free_roundtrip, &rt_st) == 0, "U73 spawn B");
    CHECK(pthread_join(th_b, NULL) == 0, "U73 join B");
    CHECK(rt_st.err == 0, "U73 roundtrip B free/GC/realloc ok");
    JS_UpdateStackTop(rt_st.rt);
    static const char rt_a2[] =
        "(function () {\n"
        "  for (let k = 0; k < globalThis.__u73_cands.length; k++) {\n"
        "    if (globalThis.__u73_cands[k].exec('foo_bbbb_2222_zzzz') === null) return -1000 - k;\n"
        "  }\n"
        "  let s = 0;\n"
        "  for (let k = 0; k < 16; k++) {\n"
        "    const r = new RegExp('^omega([0-9]+)');\n"
        "    for (let i = 0; i < 16; i++) {\n"
        "      const m = r.exec('omega' + (20 + i));\n"
        "      if (m) s += (m[1] | 0);\n"
        "    }\n"
        "  }\n"
        "  return s | 0;\n"
        "})();";
    CHECK(u73_eval_i32(rt_st.ctx, rt_a2, "<u73_rt_a2>", &rt_st.res_t2) == 0 &&
              rt_st.res_t2 == 16 * (16 * 20 + 120),
          "U73 roundtrip A2 top8 stale-code & sticky_bm match exact");
    JS_FreeContext(rt_st.ctx);
    JS_FreeRuntime(rt_st.rt);
    return 0;
}

static int run_u74_on_runtime(int force_interp, char *out_buf, size_t out_cap)
{
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
    QJSTurboOptions opts;
    QJS_TurboOptionsInit(&opts);
    opts.frame_backend = force_interp ? QJS_TURBO_OFF : QJS_TURBO_ON;
    JS_SetRuntimeTurboOptions(rt, &opts);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    const char *src =
        "(() => {\n"
        "  /* A-02: Tier-2 detach_slot multiple vstack aliases */\n"
        "  function detachAlias(a, b) {\n"
        "    let x = 10;\n"
        "    return (1 + (x + (x + (x = 20)))) + a + b;\n"
        "  }\n"
        "  let a02_cold = detachAlias(1, 2);\n"
        "  let a02_warm = 0;\n"
        "  for (let i = 0; i < 80; i++) a02_warm = detachAlias(1, 2);\n"
        "  if (a02_cold !== 44 || a02_warm !== 44) throw new Error('A02:' + a02_cold + ':' + a02_warm);\n"
        "  /* A-09.1 + QW #2: sticky REOP_dot alternation + Gear-1 64B + Gear-4 hull */\n"
        "  function dotAlt(s) { return /\\n|./y.exec(s) !== null; }\n"
        "  let a09_cold = dotAlt('\\n');\n"
        "  let a09_warm = false;\n"
        "  for (let i = 0; i < 80; i++) a09_warm = dotAlt('\\n');\n"
        "  if (!a09_cold || !a09_warm) throw new Error('A09.1:' + a09_cold + ':' + a09_warm);\n"
        "  const hay = 'abcdef0123456789_'.repeat(30) + 'target_token_42!';\n"
        "  const re1 = /target_token_[0-9]+!/;\n"
        "  const re4 = /[0-9!@#]+/;\n"
        "  let re_hits = 0;\n"
        "  for (let i = 0; i < 60; i++) { if (re1.test(hay)) re_hits++; if (re4.test('zzz!!!')) re_hits++; }\n"
        "  /* A-01: norm_sh_cache invalidation on getter transition */\n"
        "  function makeNorm(v) { const o = {}; o.x = v; o.y = v + 1; return o; }\n"
        "  let a01_sum = 0;\n"
        "  for (let i = 0; i < 60; i++) {\n"
        "    let o = makeNorm(i);\n"
        "    if (i === 30) Object.defineProperty(o, 'x', { get() { return 999; }, configurable: true });\n"
        "    a01_sum += o.x;\n"
        "  }\n"
        "  /* A-06: BigInt bitops in leaf + Pattern 5b strict_eq + loop pinned XMM + TDZ */\n"
        "  function biOps(a, b) { return ((~a) ^ (a & b) | (a << 1n) | (a >> 1n)); }\n"
        "  let bi_acc = 0n;\n"
        "  for (let i = 0; i < 60; i++) bi_acc += biOps(BigInt(i + 1), BigInt(i + 3));\n"
        "  function pinCmp(n) {\n"
        "    let s = 0, a = 1, b = 2;\n"
        "    for (let i = 0; i < n; i++) {\n"
        "      if (a === b) s += 100;\n"
        "      if (a !== b) s += 1;\n"
        "      if (i === 10) s += 5;\n"
        "      a = (a + 1) | 0; b = (b + 1) | 0;\n"
        "    }\n"
        "    return s;\n"
        "  }\n"
        "  let p5b = 0;\n"
        "  for (let i = 0; i < 60; i++) p5b += pinCmp(20);\n"
        "  function tdzCheck(flag) {\n"
        "    try { if (flag) return y; let y = 7; return y; } catch (e) { return -1; }\n"
        "  }\n"
        "  let tdz_sum = 0;\n"
        "  for (let i = 0; i < 60; i++) tdz_sum += tdzCheck((i & 1) === 0);\n"
        "  /* A-07: Array.prototype.sort / map via Function.prototype.apply */\n"
        "  function sortApply(a) { return Array.prototype.sort.apply(a, [(x, y) => x - y]); }\n"
        "  function mapApply(a) { return Array.prototype.map.apply(a, [(x) => x * 2]); }\n"
        "  let a07_sum = 0;\n"
        "  for (let i = 0; i < 60; i++) {\n"
        "    let s = sortApply([5, 1, 4, 2, 3]);\n"
        "    let m = mapApply(s);\n"
        "    a07_sum += m[0] + m[4];\n"
        "  }\n"
        "  /* A-08: instanceof shape churn */\n"
        "  function CtorA() {} CtorA.prototype = { tag: 1 };\n"
        "  function chkInst(o, C) { return o instanceof C; }\n"
        "  let a08_cnt = 0;\n"
        "  let instA = new CtorA();\n"
        "  for (let i = 0; i < 60; i++) if (chkInst(instA, CtorA)) a08_cnt++;\n"
        "  /* QW #1: elide_rest (...args => fn(...args) & obj.m(...args)) */\n"
        "  function leafAdd(a, b, c) { return (a | 0) + (b | 0) + (c | 0); }\n"
        "  function wrapSpread(...args) { return leafAdd(...args); }\n"
        "  const holder = { k: 10, add(a, b) { return this.k + a + b; } };\n"
        "  function wrapMethod(o, ...args) { return o.add(...args); }\n"
        "  let qw1_sum = 0;\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    qw1_sum += wrapSpread(i, i + 1, i + 2) + wrapMethod(holder, i, 1);\n"
        "  }\n"
        "  /* QW #4: Math.sqrt + f64->i32 bitops + empty {} pre-sizing */\n"
        "  function qw4(n) {\n"
        "    let s = 0;\n"
        "    for (let i = 1; i <= n; i++) {\n"
        "      let r = Math.sqrt(i * 4.0);\n"
        "      let o = {}; o.a = (r | 0); o.b = ((r + 0.5) & 255); o.c = ((r * 2.0) >>> 0);\n"
        "      s += o.a + o.b + o.c;\n"
        "    }\n"
        "    return s;\n"
        "  }\n"
        "  let qw4_sum = 0;\n"
        "  for (let i = 0; i < 60; i++) qw4_sum += qw4(10);\n"
        "  return [a02_warm, re_hits, a01_sum, bi_acc.toString(), p5b, tdz_sum, a07_sum, a08_cnt, qw1_sum, qw4_sum].join('|');\n"
        "})();\n";
    JSValue val = JS_Eval(ctx, src, strlen(src), "u72.js", JS_EVAL_TYPE_GLOBAL);
    int bad = 0;
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "U74 exception (interp=%d): %s\n", force_interp, es ? es : "<null>");
        JS_FreeCString(ctx, es);
        JS_FreeValue(ctx, exc);
        bad = 1;
    } else {
        const char *s = JS_ToCString(ctx, val);
        if (!s) {
            bad = 1;
        } else {
            snprintf(out_buf, out_cap, "%s", s);
            JS_FreeCString(ctx, s);
        }
        JS_FreeValue(ctx, val);
    }
    /* A-08.3: Multi-context async/await safety (create 2nd context, await pending promise, free cleanly) */
    if (!bad) {
        JSContext *ctx2 = JS_NewContext(rt);
        if (!ctx2) {
            bad = 1;
        } else {
            const char *asrc = "let resolveP; const p = new Promise(r => { resolveP = r; });\n"
                               "let doneVal = 0;\n"
                               "(async () => { doneVal = (await p) + 1; })();\n"
                               "resolveP(41);";
            JSValue av = JS_Eval(ctx2, asrc, strlen(asrc), "u72_ctx2.js", JS_EVAL_TYPE_GLOBAL);
            if (JS_IsException(av)) {
                bad = 1;
            } else {
                JS_FreeValue(ctx2, av);
                JSContext *jctx = NULL;
                while (JS_ExecutePendingJob(rt, &jctx) > 0) {}
                JSValue dv = JS_Eval(ctx2, "doneVal", 7, "u72_ctx2_chk.js", JS_EVAL_TYPE_GLOBAL);
                int32_t dvi = 0;
                if (JS_IsException(dv) || JS_ToInt32(ctx2, &dvi, dv) != 0 || dvi != 42)
                    bad = 1;
                JS_FreeValue(ctx2, dv);
            }
            JS_FreeContext(ctx2);
        }
    }
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    if (mu.obj_count != 2) {
        fprintf(stderr,
                "U74 leak detected (interp=%d): obj_count=%lld, str_count=%lld, shape_count=%lld\n",
                force_interp, (long long)mu.obj_count, (long long)mu.str_count,
                (long long)mu.shape_count);
        bad = 1;
    }
    JS_FreeRuntime(rt);
    return bad ? 1 : 0;
}

static int test_u74_audit_pr64_correctness_and_qw_parity(void)
{
    char jit_out[256], ref_out[256];
    jit_out[0] = '\0';
    ref_out[0] = '\0';
    CHECK(run_u74_on_runtime(0, jit_out, sizeof(jit_out)) == 0, "U74 JIT run failed");
    CHECK(run_u74_on_runtime(1, ref_out, sizeof(ref_out)) == 0, "U74 Tier-0 ref run failed");
    if (strcmp(jit_out, ref_out) != 0) {
        fprintf(stderr, "U74 mismatch: jit='%s' ref='%s'\n", jit_out, ref_out);
        return 1;
    }
    /* A-09.2: Verify runtime frame_backend=OFF prevents RJIT compilations on fresh runtime */
    {
        uint32_t before = lre_rjit_debug_compiled_count(-1);
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "U72 A09.2 rt");
        QJSTurboOptions opts;
        QJS_TurboOptionsInit(&opts);
        opts.frame_backend = QJS_TURBO_OFF;
        JS_SetRuntimeTurboOptions(rt, &opts);
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "U72 A09.2 ctx");
        const char *rsrc =
            "(() => { const re = /a09_2_unique_rjit_gate_[0-9]+!/; let c = 0; "
            "for (let i = 0; i < 40; i++) if (re.test('xxx a09_2_unique_rjit_gate_99!')) c++; return c; })()";
        JSValue rv = JS_Eval(ctx, rsrc, strlen(rsrc), "u72_a09_2.js", JS_EVAL_TYPE_GLOBAL);
        int32_t cnt = 0;
        CHECK(!JS_IsException(rv) && JS_ToInt32(ctx, &cnt, rv) == 0 && cnt == 40, "U72 A09.2 eval");
        JS_FreeValue(ctx, rv);
        uint32_t after = lre_rjit_debug_compiled_count(-1);
        CHECK(after == before, "U72 A09.2 RJIT must not compile when frame_backend=OFF");
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JS_FreeRuntime(rt);
    }
    return 0;
}

static int test_u75_elide_rest_bailout_and_loop_parity(void)
{
    static const char src[] =
        "(function () {\n"
        "  function target(...xs) {\n"
        "    let sum = xs.length * 1000;\n"
        "    for (let i = 0; i < xs.length; i++) sum += xs[i];\n"
        "    return sum;\n"
        "  }\n"
        "  function wrapperDel(...args) {\n"
        "    delete globalThis_nonexistent_u75_var;\n"
        "    return target(...args);\n"
        "  }\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 60; i++) acc = (acc + wrapperDel(42, 99)) | 0;\n"
        "  const origIter = Array.prototype[Symbol.iterator];\n"
        "  function wrapperLoop(...args) {\n"
        "    let s = 0;\n"
        "    for (let k = 0; k < 2; k++) s += target(...args);\n"
        "    return s;\n"
        "  }\n"
        "  try {\n"
        "    Array.prototype[Symbol.iterator] = function* () {\n"
        "      this.push(999);\n"
        "      for (let i = 0; i < this.length; i++) yield this[i];\n"
        "    };\n"
        "    for (let i = 0; i < 60; i++) acc = (acc + wrapperLoop(1)) | 0;\n"
        "  } finally {\n"
        "    Array.prototype[Symbol.iterator] = origIter;\n"
        "  }\n"
        "  return acc | 0;\n"
        "})();";
    return run_js_expect_i32("U75_elide_rest_bailout_and_loop", src, 0);
}

extern JSValue qjs_tjit_new_promise_capability_fast(JSContext *ctx, JSValue *resolving_funcs);

static int test_u76_waves_i_to_p_coro_args_promise_symbol_setter_hof_gc_parity(void)
{
    const char *sync_src =
        "(() => {\n"
        "  let acc = 0;\n"
        "  // 1. Pooled arguments, 0-param arguments, Z2-apply, Z2-call on CFunc, inline arguments[i]\n"
        "  function zeroParamArgs() {\n"
        "    let s = arguments.length;\n"
        "    for (let i = 0; i < arguments.length; i++) s += arguments[i];\n"
        "    return s;\n"
        "  }\n"
        "  function mappedArgs(a, b) {\n"
        "    arguments[0] = a + 3;\n"
        "    return a + b + (arguments[2] || 0);\n"
        "  }\n"
        "  const hasOwn = Object.prototype.hasOwnProperty;\n"
        "  const bag = { k0: 1, k1: 2, k2: 3 };\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    acc += zeroParamArgs(i, i + 1, i + 2);\n"
        "    acc += zeroParamArgs.apply(null, [i, 5]);\n"
        "    acc += mappedArgs(i, 2, 4);\n"
        "    if (hasOwn.call(bag, (i & 1) ? 'k1' : 'miss')) acc += 7;\n"
        "  }\n"
        "\n"
        "  // 2. Object.defineProperty/defineProperties (all 8 C/W/E combos), getOwnPropertyDescriptors, seal/freeze, assign\n"
        "  for (let i = 0; i < 40; i++) {\n"
        "    const o = {};\n"
        "    for (let mask = 0; mask < 8; mask++) {\n"
        "      Object.defineProperty(o, 'p' + mask, {\n"
        "        value: i + mask,\n"
        "        writable: !!(mask & 1),\n"
        "        enumerable: !!(mask & 2),\n"
        "        configurable: !!(mask & 4)\n"
        "      });\n"
        "    }\n"
        "    Object.defineProperties(o, {\n"
        "      extra: { value: 11, writable: true, enumerable: true, configurable: true }\n"
        "    });\n"
        "    const descs = Object.getOwnPropertyDescriptors(o);\n"
        "    acc += descs.p0.value + (descs.p0.writable ? 100 : 1) + (descs.p7.configurable ? 3 : 0) + descs.extra.value;\n"
        "    const sObj = { a: i, b: i + 1 };\n"
        "    Object.seal(sObj);\n"
        "    sObj.a = i + 5;\n"
        "    const fArr = Object.freeze([i, i + 2]);\n"
        "    acc += sObj.a + fArr[1] + (Object.isSealed(sObj) ? 1 : 0) + (Object.isFrozen(fArr) ? 2 : 0);\n"
        "    const dst = Object.assign({}, { x: i, y: 2 }, { z: 3 });\n"
        "    acc += dst.x + dst.y + dst.z;\n"
        "  }\n"
        "\n"
        "  // 3. Symbol & interned-string bracket get/put inside hot Tier-2 loops\n"
        "  const S1 = Symbol('s1'), S2 = Symbol('s2');\n"
        "  const symNodes = [];\n"
        "  for (let i = 0; i < 8; i++) {\n"
        "    const n = { id: i };\n"
        "    n[S1] = i * 2;\n"
        "    n[S2] = i + 10;\n"
        "    n['attr_val'] = i;\n"
        "    symNodes.push(n);\n"
        "  }\n"
        "  const kAttr = 'attr_' + 'val';\n"
        "  for (let r = 0; r < 80; r++) {\n"
        "    const n = symNodes[r & 7];\n"
        "    n[S1] = (n[S1] + 1) | 0;\n"
        "    n[kAttr] = (n[kAttr] + 2) | 0;\n"
        "    acc += n[S1] + n[S2] + n[kAttr];\n"
        "  }\n"
        "\n"
        "  // 4. Polymorphic & megamorphic prototype getter + setter direct calls\n"
        "  const protoBase = {\n"
        "    get val() { return this._v; },\n"
        "    set val(x) { this._v = (x + this._bias) | 0; }\n"
        "  };\n"
        "  const polyItems = [];\n"
        "  const megaItems = [];\n"
        "  for (let i = 0; i < 12; i++) {\n"
        "    const item = Object.create(protoBase);\n"
        "    item._v = i;\n"
        "    item._bias = (i & 3) + 1;\n"
        "    item['shape_' + i] = i;\n"
        "    if (i < 3) polyItems.push(item);\n"
        "    megaItems.push(item);\n"
        "  }\n"
        "  function bumpPoly(arr, loops) {\n"
        "    let s = 0;\n"
        "    for (let i = 0; i < loops; i++) {\n"
        "      const it = arr[i % arr.length];\n"
        "      it.val = it.val + 1;\n"
        "      s += it.val;\n"
        "    }\n"
        "    return s;\n"
        "  }\n"
        "  function bumpMega(arr, loops) {\n"
        "    let s = 0;\n"
        "    for (let i = 0; i < loops; i++) {\n"
        "      const it = arr[i % arr.length];\n"
        "      it.val = it.val + 2;\n"
        "      s += it.val;\n"
        "    }\n"
        "    return s;\n"
        "  }\n"
        "  acc += bumpPoly(polyItems, 90) + bumpMega(megaItems, 120);\n"
        "\n"
        "  // 5. Array subclass zero-frame HOFs + species preservation\n"
        "  class SubList extends Array {}\n"
        "  const sl = new SubList(1, 2, 3, 4, 5, 6);\n"
        "  for (let i = 0; i < 60; i++) {\n"
        "    let sum = 0;\n"
        "    sl.forEach((v, idx) => { sum += v + idx; });\n"
        "    const ev = sl.every(v => v > 0) ? 1 : 0;\n"
        "    const sm = sl.some(v => v === 5) ? 2 : 0;\n"
        "    const fd = sl.find(v => v > 3) || 0;\n"
        "    const fi = sl.findIndex(v => v === 4);\n"
        "    const mp = sl.map(v => v * 2);\n"
        "    const fl = mp.filter(v => v >= 6);\n"
        "    const rd = fl.reduce((a, b) => a + b, 0);\n"
        "    if (!(mp instanceof SubList) || !(fl instanceof SubList)) throw new Error('SubList species lost');\n"
        "    acc += sum + ev + sm + fd + fi + rd;\n"
        "  }\n"
        "\n"
        "  // 6. String.prototype.replace (subst8 / fn8 / UTF-16 miss16) + Error.prototype.stack preservation\n"
        "  let stackOk = 0;\n"
        "  function replaceCbNamed(m, g1) {\n"
        "    if (g1 === 'stack') {\n"
        "      const st = new Error('chk').stack || '';\n"
        "      if (st.indexOf('replaceCbNamed') >= 0) stackOk++;\n"
        "    }\n"
        "    return '[' + g1 + ']';\n"
        "  }\n"
        "  for (let i = 0; i < 50; i++) {\n"
        "    const s1 = 'a \"quote\" & \"more\"'.replace(/\"/g, '&quot;');\n"
        "    const s2 = 'tag={{stack}}&{{ok}}'.replace(/\\{\\{(\\w+)\\}\\}/g, replaceCbNamed);\n"
        "    const s3 = 'unicode-\\u2603-clean'.replace(/NOMATCH/g, 'x');\n"
        "    acc += s1.length + s2.length + s3.length;\n"
        "  }\n"
        "  if (stackOk !== 50) throw new Error('Error.stack missing replaceCbNamed: ' + stackOk);\n"
        "  return acc | 0;\n"
        "})();";

    if (run_js_expect_i32("U76_waves_i_to_p_sync_parity", sync_src, 0) != 0)
        return 1;

    /* Async coroutine + for-await + catch-unwind + fast Promise capability + GC parity */
    const char *async_src =
        "globalThis.__u76Out = -1;\n"
        "async function* genItems(n) {\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    const v = await Promise.resolve(i + 1);\n"
        "    yield v * 2;\n"
        "  }\n"
        "}\n"
        "async function mayReject(k) {\n"
        "  if ((k & 3) === 2) throw new Error('boom_' + k);\n"
        "  return k + 5;\n"
        "}\n"
        "async function runPipeline() {\n"
        "  let total = 0;\n"
        "  for (let round = 0; round < 20; round++) {\n"
        "    for await (const x of genItems(5)) total += x;\n"
        "    try {\n"
        "      total += await mayReject(round);\n"
        "    } catch (e) {\n"
        "      if ((e.stack || '').indexOf('mayReject') < 0) throw e;\n"
        "      total += 17;\n"
        "    }\n"
        "    total += await Promise.resolve(round).then(v => v + 1).catch(() => 0);\n"
        "  }\n"
        "  const ext = await globalThis.__extCapPromise;\n"
        "  globalThis.__u76Out = (total + ext) | 0;\n"
        "}\n"
        "0;\n";

    int32_t async_results[2] = {0, 0};
    for (int mode = 0; mode < 2; mode++) {
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u76 JS_NewRuntime");
        if (mode == 0) {
            QJSTurboOptions opts;
            QJS_TurboOptionsInit(&opts);
            opts.frame_backend = QJS_TURBO_OFF;
            CHECK(JS_SetRuntimeTurboOptions(rt, &opts) == 0, "u76 disable frame backend");
        }
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u76 JS_NewContext");

        JSValue resolving[2] = {JS_UNDEFINED, JS_UNDEFINED};
        JSValue prom = qjs_tjit_new_promise_capability_fast(ctx, resolving);
        CHECK(!JS_IsException(prom), "u76 fast promise capability");
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__extCapPromise", prom);

        JSValue ev = JS_Eval(ctx, async_src, strlen(async_src), "u76_async", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(ev), "u76 eval async_src");
        JS_FreeValue(ctx, ev);

        JSValue run_fn = JS_GetPropertyStr(ctx, g, "runPipeline");
        JSValue p_ret = JS_Call(ctx, run_fn, JS_UNDEFINED, 0, NULL);
        CHECK(!JS_IsException(p_ret), "u76 call runPipeline");
        JS_FreeValue(ctx, p_ret);
        JS_FreeValue(ctx, run_fn);

        /* Run GC mid-flight while coroutines and fast capability are suspended, then resolve */
        JS_RunGC(rt);
        JSValue arg = JS_NewInt32(ctx, 777);
        JSValue rret = JS_Call(ctx, resolving[0], JS_UNDEFINED, 1, &arg);
        CHECK(!JS_IsException(rret), "u76 resolve fast capability");
        JS_FreeValue(ctx, rret);
        JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, resolving[0]);
        JS_FreeValue(ctx, resolving[1]);

        for (int step = 0;; step++) {
            JSContext *ctx1 = NULL;
            int jrc = JS_ExecutePendingJob(rt, &ctx1);
            if (jrc == 0)
                break;
            CHECK(jrc > 0, "u76 pending job threw exception");
            if ((step & 15) == 7)
                JS_RunGC(rt);
        }

        JSValue out = JS_GetPropertyStr(ctx, g, "__u76Out");
        CHECK(JS_ToInt32(ctx, &async_results[mode], out) == 0 && async_results[mode] > 0,
              "u76 async result int32");
        JS_FreeValue(ctx, out);
        JS_FreeValue(ctx, g);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        CHECK(mu.obj_count == 2, "u76 zero leaked JSObjects after async coro + GC teardown");
        JS_FreeRuntime(rt);
    }
    CHECK(async_results[0] == async_results[1], "u76 async interp vs JIT exact parity");
    return 0;
}

static int g_u77_c_replace_calls = 0;

static JSValue u77_c_sym_replace(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    g_u77_c_replace_calls++;
    return JS_UNDEFINED;
}

static int run_u77_on_runtime(int force_interp, char *out_buf, size_t out_cap)
{
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    char saved_jit[32];
    int had_prev = (prev_jit != NULL);
    if (had_prev)
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
    if (force_interp)
        setenv("QJS_BASELINE_JIT", "0", 1);

    JSRuntime *rt = JS_NewRuntime();
    if (force_interp) {
        if (had_prev)
            setenv("QJS_BASELINE_JIT", saved_jit, 1);
        else
            unsetenv("QJS_BASELINE_JIT");
    }
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }

    g_u77_c_replace_calls = 0;
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__u77CRep", JS_NewCFunction(ctx, u77_c_sym_replace, "cRep", 2));
    JS_FreeValue(ctx, g);

    const char *src =
        "(() => {\n"
        "  /* Bug 1: >0 register_count nested quantifiers in split/replace8 */\n"
        "  const rxNest = /(?:(?:(?:a{1,2}){1,2}){1,2}),/;\n"
        "  const rxNestG = /(?:(?:(?:a{1,2}){1,2}){1,2}),/g;\n"
        "  let b1 = 0;\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    const sp = 'aaa,b'.split(rxNest);\n"
        "    const r1 = 'aaa,b'.replace(rxNestG, 'X');\n"
        "    const r2 = 'aaa,b'.replace(rxNestG, '$&!');\n"
        "    const r3 = 'aaa,b'.replace(rxNestG, (m) => '' + m.length);\n"
        "    if (sp.length === 2 && sp[1] === 'b' && r1 === 'Xb' && r2 === 'aaa,!b' && r3 === '4b') b1++;\n"
        "  }\n"
        "\n"
        "  /* Bug 3 & Bug 7A: non-writable lastIndex on warmed RegExp + custom exec */\n"
        "  function runRxTest(r, s) { return r.test(s); }\n"
        "  function runRxExec(r, s) { return r.exec(s); }\n"
        "  function runRxRep(r, s) { return s.replace(r, 'Z'); }\n"
        "  const rxWarm = /foo/g;\n"
        "  let b3 = 0;\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    rxWarm.lastIndex = 0;\n"
        "    if (runRxTest(rxWarm, 'foo')) b3++;\n"
        "    rxWarm.lastIndex = 0;\n"
        "    if (runRxExec(rxWarm, 'foo')) b3++;\n"
        "    if (runRxRep(rxWarm, 'foo') === 'Z') b3++;\n"
        "  }\n"
        "  const rxRo = /foo/g;\n"
        "  Object.defineProperty(rxRo, 'lastIndex', { value: 0, writable: false });\n"
        "  let b3Throws = 0;\n"
        "  try { runRxTest(rxRo, 'foo'); } catch (e) { if (e instanceof TypeError) b3Throws++; }\n"
        "  try { runRxExec(rxRo, 'foo'); } catch (e) { if (e instanceof TypeError) b3Throws++; }\n"
        "  try { runRxRep(rxRo, 'foo'); } catch (e) { if (e instanceof TypeError) b3Throws++; }\n"
        "  const rxCust = /foo/g;\n"
        "  let custExecCnt = 0;\n"
        "  rxCust.exec = function() { custExecCnt++; return ['foo']; };\n"
        "  for (let i = 0; i < 40; i++) runRxTest(rxCust, 'bar');\n"
        "\n"
        "  /* Bug 4 & Align-4: Symbol UNSET invalidation + Symbol istr_cache 1-probe get/put */\n"
        "  const symMiss = Symbol('u77_miss');\n"
        "  const symRW = Symbol('u77_rw');\n"
        "  const proto = { tag: 1 };\n"
        "  const obj = Object.create(proto);\n"
        "  obj.a = 1;\n"
        "  function readSym(o, k) { return o[k]; }\n"
        "  function writeSym(o, k, v) { o[k] = v; return o[k]; }\n"
        "  let b4Miss = 0, b4Hit = 0, symSum = 0;\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    if (readSym(obj, symMiss) === undefined) b4Miss++;\n"
        "    symSum += writeSym(obj, symRW, i & 7);\n"
        "  }\n"
        "  proto[symMiss] = 42;\n"
        "  for (let i = 0; i < 40; i++) {\n"
        "    if (readSym(obj, symMiss) === 42) b4Hit++;\n"
        "  }\n"
        "\n"
        "  /* Bug 5A: RegExp.prototype in-place [Symbol.replace]/[Symbol.split]/constructor mutation */\n"
        "  const origRep = RegExp.prototype[Symbol.replace];\n"
        "  const origSplit = RegExp.prototype[Symbol.split];\n"
        "  const origCtor = RegExp.prototype.constructor;\n"
        "  const rxMut = /ab/g;\n"
        "  function hotRep(s, r) { return s.replace(r, 'X'); }\n"
        "  function hotSpl(s, r) { return s.split(r); }\n"
        "  let b5a = 0;\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    if (hotRep('ab1ab', rxMut) === 'X1X') b5a++;\n"
        "    if (hotSpl('1ab2', rxMut).length === 2) b5a++;\n"
        "  }\n"
        "  RegExp.prototype[Symbol.replace] = () => 'MUT_REP';\n"
        "  RegExp.prototype[Symbol.split] = () => ['MUT_SPL'];\n"
        "  const mutRepOk = (hotRep('ab1ab', rxMut) === 'MUT_REP') ? 1 : 0;\n"
        "  const mutSplOk = (hotSpl('1ab2', rxMut)[0] === 'MUT_SPL') ? 1 : 0;\n"
        "  RegExp.prototype[Symbol.replace] = origRep;\n"
        "  RegExp.prototype[Symbol.split] = origSplit;\n"
        "  let ctorHit = 0;\n"
        "  RegExp.prototype.constructor = { [Symbol.species]: function(rx, fl) { ctorHit++; return new RegExp(rx, fl); } };\n"
        "  hotSpl('1ab2', rxMut);\n"
        "  RegExp.prototype.constructor = origCtor;\n"
        "  /* Gate C-1: replaceAll in-place RegExp.prototype[Symbol.match] = false mutation */\n"
        "  const origMatch = RegExp.prototype[Symbol.match];\n"
        "  function hotRepAll(s, r) { return s.replaceAll(r, 'X'); }\n"
        "  let c1Ok = 0;\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    if (hotRepAll('ab1ab', rxMut) === 'X1X') c1Ok++;\n"
        "  }\n"
        "  RegExp.prototype[Symbol.match] = false;\n"
        "  const c1Mut = (hotRepAll('ab1ab', /ab/) === 'X1ab' && hotRepAll('ab1ab', rxMut) === 'X1X') ? 1 : 0;\n"
        "  RegExp.prototype[Symbol.match] = origMatch;\n"
        "  /* Gate C-2: backtracking start-byte bitmap SIMD prefilter on long 8-bit input */\n"
        "  const rxBtBm = /([xyz])\\1/;\n"
        "  const longMiss = 'a'.repeat(120) + 'yy' + 'b'.repeat(40);\n"
        "  const c2Ok = (rxBtBm.exec(longMiss).index === 120) ? 1 : 0;\n"
        "  /* Latin-1 dynamic property key interning (incl. >=64B JS_STRING_KIND_SLICE parent leak check) */\n"
        "  const l1Bag = {};\n"
        "  const l1Pfx = 'caf\\u00e9\\u00ff_';\n"
        "  const l1Big = 'x'.repeat(20) + 'caf\\u00e9\\u00ff_'.repeat(10) + 'y'.repeat(20);\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    l1Bag[l1Pfx + i] = i;\n"
        "    l1Bag[l1Big.slice(i & 7, 80 + (i & 7))] = i;\n"
        "  }\n"
        "  const l1Keys = Object.keys(l1Bag);\n"
        "  const l1Ok = (l1Keys.length === 128 && l1Bag['caf\\u00e9\\u00ff_119'] === 119 && !l1Keys.some((k) => k.includes('\\ufffd'))) ? 1 : 0;\n"
        "\n"
        "  /* Bug 5B: custom 2-arg C [Symbol.replace] returning undefined runs exactly once */\n"
        "  const rxC = /a/;\n"
        "  rxC[Symbol.replace] = __u77CRep;\n"
        "  let b5bUndef = 0;\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    if ('abc'.replace(rxC, 'X') === undefined) b5bUndef++;\n"
        "  }\n"
        "\n"
        "  /* Align-4: arguments[i] inline read, var_ref + get_length, var_ref get_field2 String.prototype */\n"
        "  function sumArgs() { return (arguments[0] | 0) + (arguments[1] | 0); }\n"
        "  let capturedStr = 'hello_world';\n"
        "  function readCaptured() { return capturedStr.length + capturedStr.slice(0, 5).length; }\n"
        "  let a4 = 0;\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    a4 += sumArgs(i & 7, (i + 3) & 7) + readCaptured();\n"
        "  }\n"
        "  function delArgLen() { delete arguments.length; return arguments.length; }\n"
        "  const argDelOk = (delArgLen(1, 2, 3) === undefined) ? 1 : 0;\n"
        "\n"
        "  return `${b1}:${b3}:${b3Throws}:${custExecCnt}:${b4Miss}:${b4Hit}:${symSum}:${b5a}:${mutRepOk}:${mutSplOk}:${ctorHit}:${c1Ok}:${c1Mut}:${c2Ok}:${l1Ok}:${b5bUndef}:${a4}:${argDelOk}`;\n"
        "})()";

    JSValue rv = JS_Eval(ctx, src, strlen(src), "<u77>", JS_EVAL_TYPE_GLOBAL);
    int bad = 0;
    if (JS_IsException(rv)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "U77 exception (interp=%d): %s\n", force_interp, es ? es : "?");
        if (es)
            JS_FreeCString(ctx, es);
        JS_FreeValue(ctx, exc);
        bad = 1;
    } else {
        const char *cs = JS_ToCString(ctx, rv);
        if (!cs) {
            bad = 1;
        } else {
            snprintf(out_buf, out_cap, "%s:%d", cs, g_u77_c_replace_calls);
            JS_FreeCString(ctx, cs);
        }
    }
    JS_FreeValue(ctx, rv);

    /* Bug 8: QBC v2 LAZY_METHODS nested class factory reuse */
    if (!bad) {
        const char *qbc_src =
            "function makeCls(k) { class C { m(x) { return x + k; } } return new C().m(7); }\n"
            "let acc = 0; for (let i = 0; i < 120; i++) acc += makeCls(i & 7); acc;\n";
        JSValue fn = JS_Eval(ctx, qbc_src, strlen(qbc_src), "<u77_qbc>",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (JS_IsException(fn)) {
            bad = 1;
        } else {
            size_t bsz = 0;
            uint8_t *buf =
                JS_WriteObject(ctx, &bsz, fn, JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY);
            JS_FreeValue(ctx, fn);
            if (!buf || bsz == 0) {
                bad = 1;
            } else {
                JSValue rd = JS_ReadObject(ctx, buf, bsz, JS_READ_OBJ_BYTECODE);
                js_free(ctx, buf);
                if (JS_IsException(rd)) {
                    bad = 1;
                } else {
                    JSValue res = JS_EvalFunction(ctx, rd);
                    int32_t acc = 0;
                    if (JS_IsException(res) || JS_ToInt32(ctx, &acc, res) != 0 || acc != 1260)
                        bad = 1;
                    JS_FreeValue(ctx, res);
                }
            }
        }
    }

    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    if (mu.obj_count != 2) {
        fprintf(stderr, "U77 leak (interp=%d): obj_count=%lld\n", force_interp,
                (long long)mu.obj_count);
        bad = 1;
    }
    JS_FreeRuntime(rt);
    return bad ? 1 : 0;
}

static int test_u77_audit_4cd2fb5f_regressions(void)
{
    char jit_out[256] = {0};
    char ref_out[256] = {0};
    CHECK(run_u77_on_runtime(0, jit_out, sizeof(jit_out)) == 0, "u77 JIT run");
    CHECK(run_u77_on_runtime(1, ref_out, sizeof(ref_out)) == 0, "u77 Tier-0 reference run");
    CHECK(strcmp(jit_out, ref_out) == 0, "u77 JIT vs Tier-0 exact parity");
    /* Verify Bug 5B C-replace called exactly 120 times (not 240), Bug 3 threw 3/3, Bug 4 hit 40/40 */
    CHECK(strstr(jit_out, ":120") != NULL, "u77 custom C @@replace called once per replace");
    CHECK(strstr(jit_out, "120:480:3:40:160:40:") == jit_out,
          "u77 nested-quant/readonly-lastIndex/custom-exec/symbol-unset exact counts");
    return 0;
}

typedef struct {
    int tid;
    int wave;
    int ok;
} U78MtArg;

static void *u78_mt_regexp_test_worker(void *arg)
{
    U78MtArg *a = (U78MtArg *)arg;
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return NULL;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return NULL;
    }
    char src[1536];
    snprintf(
        src, sizeof(src),
        "(() => {\n"
        "  for (let p = 0; p < %d; p++) Object.defineProperty(RegExp.prototype, 'pad_' + p, { value: p, configurable: true });\n"
        "  const re = /foo\\d+/;\n"
        "  const reEmpty = /(?:)/g;\n"
        "  const reSym = /(\\d)/g;\n"
        "  const arr = [1, 2, 3, 4, 5];\n"
        "  const obj = { a: 1, b: 2, c: 3 };\n"
        "  function hot(n) {\n"
        "    let acc = 0;\n"
        "    for (let i = 0; i < n; i++) {\n"
        "      if (re.test('xxfoo' + i + 'yy')) acc += 1;\n"
        "      if (re.test('nomatch_here')) acc += 10000;\n"
        "      if ('ab'.replace(reEmpty, '_') === '_a_b_') acc += 2;\n"
        "      if ('x1y2'.replace(reSym, '[$1]') === 'x[1]y[2]') acc += 4;\n"
        "      const sl = arr.slice(1, 4);\n"
        "      if (sl.length === 3 && sl[0] === 2 && sl[2] === 4) acc += 8;\n"
        "      let isum = 0;\n"
        "      for (const v of sl) isum += v;\n"
        "      if (isum === 9) acc += 16;\n"
        "      let kcnt = 0;\n"
        "      for (const k in obj) kcnt += obj[k];\n"
        "      if (kcnt === 6) acc += 32;\n"
        "      const yr = new Date(1700000000000 + (i & 7) * 86400000).getUTCFullYear();\n"
        "      if (yr === 2023) acc += 64;\n"
        "    }\n"
        "    return acc;\n"
        "  }\n"
        "  return hot(160);\n"
        "})()",
        (a->tid + a->wave + 1) * 4);
    JSValue v = JS_Eval(ctx, src, strlen(src), "<u78_mt>", JS_EVAL_TYPE_GLOBAL);
    int32_t out = -1;
    if (!JS_IsException(v) && JS_ToInt32(ctx, &out, v) == 0 && out == 160 * 127)
        a->ok = 1;
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return NULL;
}

static int run_u78_on_runtime(int force_interp, char *out_buf, size_t out_cap)
{
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    char saved_jit[32] = {0};
    int had_prev = (prev_jit != NULL);
    if (had_prev)
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
    if (force_interp)
        setenv("QJS_BASELINE_JIT", "0", 1);

    JSRuntime *rt = JS_NewRuntime();
    if (force_interp) {
        if (had_prev)
            setenv("QJS_BASELINE_JIT", saved_jit, 1);
        else
            unsetenv("QJS_BASELINE_JIT");
    }
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    static const char src[] =
        "(() => {\n"
        "  /* P1-1: Array#find & findIndex fast HOF path (dense, empty, holes, refcounted, findLast) */\n"
        "  const objs = [];\n"
        "  for (let i = 0; i < 32; i++) objs.push({ id: i, tag: 'v' + i });\n"
        "  let fAcc = 0;\n"
        "  for (let r = 0; r < 120; r++) {\n"
        "    const hit = objs.find((o) => o.id === (r & 31));\n"
        "    const miss = objs.find((o) => o.id === 999);\n"
        "    const idx = objs.findIndex((o) => o.id === ((r + 7) & 31));\n"
        "    const midx = objs.findIndex((o) => o.id === 999);\n"
        "    const e1 = [].find(() => true);\n"
        "    const e2 = [].findIndex(() => true);\n"
        "    const fl = objs.findLast((o) => (o.id & 7) === 3);\n"
        "    fAcc += (hit ? hit.id : -100) + (miss === undefined ? 1 : 0) + idx + (midx === -1 ? 2 : 0) +\n"
        "            (e1 === undefined ? 1 : 0) + (e2 === -1 ? 1 : 0) + (fl ? fl.id : 0);\n"
        "  }\n"
        "  const sparse = [1, , 3];\n"
        "  let holeVisits = 0;\n"
        "  for (let r = 0; r < 60; r++) {\n"
        "    const hi = sparse.findIndex((v) => { if (v === undefined) { holeVisits++; return true; } return false; });\n"
        "    if (hi === 1) fAcc++;\n"
        "  }\n"
        "\n"
        "  /* P1-2: Zero-alloc elide_args (unmapped, strict, mapped, oob, neg, non-int, Object.prototype) */\n"
        "  function sumUnmapped() { let s = arguments.length; for (let i = 0; i < arguments.length; i++) s += arguments[i]; return s; }\n"
        "  function sumStrict(a, b, c) { 'use strict'; let s = 0; for (let i = 0; i < arguments.length; i++) s += arguments[i]; return s + a + b + c; }\n"
        "  function sumMapped(a, b, c) { let s = 0; for (let i = 0; i < arguments.length; i++) s += arguments[i]; return s + a; }\n"
        "  function argsEdge(i) { return (arguments[0] | 0) + (arguments[i] === undefined ? 10 : arguments[i]) + (arguments[-1] === undefined ? 1 : 0); }\n"
        "  function argsGetterLen() { Object.defineProperty(arguments, 'length', { get: () => 77 }); return arguments.length; }\n"
        "  function argsDeletedLen() { delete arguments.length; arguments.x = 7; return arguments.length === undefined ? 13 : -999; }\n"
        "  function argsGetterLenT1() { Object.defineProperty(arguments, 'length', { get: () => 77 }); return arguments.length; }\n"
        "  function argsDeletedLenT1() { delete arguments.length; arguments.x = 7; return arguments.length === undefined ? 13 : -999; }\n"
        "  function strictMutNoLoop(a) { 'use strict'; a = 99; return arguments[0]; }\n"
        "  function defaultParamNoLoop(a = 10) { return arguments[0] === undefined ? 1 : 99; }\n"
        "  function osrStrictMut2(a) { 'use strict'; a = 99; var s = 0; for (var i = 0; i < 4000; i++) s += arguments[0]; return s; }\n"
        "  let aAcc = 0;\n"
        "  for (let r = 0; r < 150; r++) {\n"
        "    aAcc += sumUnmapped(r & 7, 2, 3, 4);\n"
        "    aAcc += sumStrict(1, 2, 3, r & 3);\n"
        "    aAcc += sumMapped(r & 3, 5, 6, 7);\n"
        "    aAcc += argsEdge(r & 1 ? 0 : 9);\n"
        "    aAcc += argsGetterLen(1, 2) + argsDeletedLen(1, 2);\n"
        "    aAcc += strictMutNoLoop(1) + defaultParamNoLoop(undefined);\n"
        "  }\n"
        "  /* Keep argsGetterLenT1/argsDeletedLenT1 at <=4 calls so T=1 exercises Tier-1 OP_get_length directly! */\n"
        "  for (let t1 = 0; t1 < 4; t1++) aAcc += argsGetterLenT1(1, 2) + argsDeletedLenT1(1, 2);\n"
        "  aAcc += osrStrictMut2(1);\n"
        "  aAcc += strictMutNoLoop(1) + defaultParamNoLoop(undefined);\n"
        "  Object.prototype[5] = 42;\n"
        "  function argsProto5() { return arguments[5]; }\n"
        "  let ap5 = 0;\n"
        "  for (let r = 0; r < 80; r++) ap5 += argsProto5(1, 2);\n"
        "  delete Object.prototype[5];\n"
        "\n"
        "  /* P1-5: Symbol istr_cache on {}, Object.create(Object.prototype), Object.create(null), OP_get_array_el2, cold_tail, in */\n"
        "  const sMiss = Symbol('miss');\n"
        "  const sCall = Symbol('call');\n"
        "  const oEmpty = {};\n"
        "  const oCreate = Object.create(Object.prototype);\n"
        "  const oNullProto = Object.create(null);\n"
        "  const oWithFn = { [sCall]() { return 9; }, x: 1 };\n"
        "  function symProbe(o, k) { return (o[k] === undefined ? 1 : 0) + (k in o ? 10 : 0); }\n"
        "  function symCall(o, k) { return o[k](); }\n"
        "  let sAcc = 0;\n"
        "  for (let r = 0; r < 160; r++) {\n"
        "    sAcc += symProbe(oEmpty, sMiss) + symProbe(oCreate, sMiss) + symProbe(oNullProto, sMiss) + symProbe(oWithFn, sCall) + symCall(oWithFn, sCall);\n"
        "  }\n"
        "  Object.prototype[sMiss] = 55;\n"
        "  const symProtoInvalidated = (symProbe(oEmpty, sMiss) === 10 && symProbe(oCreate, sMiss) === 10) ? 1 : 0;\n"
        "  delete Object.prototype[sMiss];\n"
        "\n"
        "  /* P1-6: Latin-1 non_ascii=1 dual-table pshufb bm8 parity (0x00, 0x7F, 0x80, 0xFF, \\w+) */\n"
        "  const rxLat = /([xyz\\u0080\\u00ff])\\1/;\n"
        "  const rxWord = /^(\\w+)=(\\1)$/;\n"
        "  const l1 = '\\u00a0'.repeat(48) + '\\u0080\\u0080' + '\\u00fe'.repeat(24);\n"
        "  const l2 = '\\u00a0'.repeat(48) + '\\u00ff\\u00ff' + '\\u007f'.repeat(24);\n"
        "  const l3 = '\\u007f'.repeat(40) + 'zz' + '\\u0081'.repeat(20);\n"
        "  const l4 = 'a'.repeat(40) + '=' + 'a'.repeat(40);\n"
        "  let rAcc = 0;\n"
        "  for (let r = 0; r < 80; r++) {\n"
        "    rAcc += rxLat.exec(l1).index + rxLat.exec(l2).index + rxLat.exec(l3).index + (rxWord.test(l4) ? 1 : 0);\n"
        "  }\n"
        "  return `${fAcc}:${holeVisits}:${aAcc}:${ap5}:${sAcc}:${symProtoInvalidated}:${rAcc}`;\n"
        "})()";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "<u78>", JS_EVAL_TYPE_GLOBAL);
    int bad = 0;
    if (JS_IsException(rv)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "U78 exception (interp=%d): %s\n", force_interp, es ? es : "?");
        if (es)
            JS_FreeCString(ctx, es);
        JS_FreeValue(ctx, exc);
        bad = 1;
    } else {
        const char *cs = JS_ToCString(ctx, rv);
        if (!cs) {
            bad = 1;
        } else {
            snprintf(out_buf, out_cap, "%s", cs);
            JS_FreeCString(ctx, cs);
        }
    }
    JS_FreeValue(ctx, rv);
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JS_FreeRuntime(rt);
    return bad;
}

static int test_u78_macos_x86_audit_b9fd2aa0_parity(void)
{
    char jit_out[256] = {0};
    char ref_out[256] = {0};
    CHECK(run_u78_on_runtime(0, jit_out, sizeof(jit_out)) == 0, "u78 JIT run");
    CHECK(run_u78_on_runtime(1, ref_out, sizeof(ref_out)) == 0, "u78 Tier-0 reference run");
    CHECK(strcmp(jit_out, ref_out) == 0, "u78 JIT vs Tier-0 exact parity");
    /* P0-1 & P1-4: 2 waves x 8 concurrent threads saturate & overflow the 4-slot unified fast-TLS
     * %gs:0 unified TLS cache (slow-path fallback), then exit to trigger pthread_key destructor
     * (tsd = 2) and verify CAS slot reclamation across wave 2 while exercising RegExp, Array#slice,
     * Array iter, for..in, Date, and TJIT+RJIT caches concurrently. */
    for (int wave = 0; wave < 2; wave++) {
        U78MtArg args[8];
        pthread_t ths[8];
        memset(args, 0, sizeof(args));
        for (int i = 0; i < 8; i++) {
            args[i].tid = i;
            args[i].wave = wave;
            CHECK(pthread_create(&ths[i], NULL, u78_mt_regexp_test_worker, &args[i]) == 0,
                  "u78 spawn mt tls/regexp worker");
        }
        for (int i = 0; i < 8; i++) {
            CHECK(pthread_join(ths[i], NULL) == 0, "u78 join mt tls/regexp worker");
            CHECK(args[i].ok == 1, "u78 mt tls/regexp worker ok");
        }
    }
    return 0;
}

static int run_u79_on_runtime(int force_interp, char *out_buf, size_t out_cap)
{
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    char saved_jit[32] = {0};
    int had_prev = (prev_jit != NULL);
    if (had_prev)
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
    if (force_interp)
        setenv("QJS_BASELINE_JIT", "0", 1);
    JSRuntime *rt = JS_NewRuntime();
    if (force_interp) {
        if (had_prev)
            setenv("QJS_BASELINE_JIT", saved_jit, 1);
        else
            unsetenv("QJS_BASELINE_JIT");
    }
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    const char *src =
        "(function() {\n"
        "  /* B-5a: Math.sqrt pure-ASM edge cases (0-arg, extra-arg RC, -0.0, int, NaN, str, valueOf) */\n"
        "  function sqrtEdges(x, y, s, obj) {\n"
        "    const a0 = Number.isNaN(Math.sqrt()) ? 1 : 0;\n"
        "    const a1 = Math.sqrt(16, { a: x, b: s });\n"
        "    const negZero = (1 / Math.sqrt(-0.0) === -Infinity) ? 1 : 0;\n"
        "    const aInt = Math.sqrt(x);\n"
        "    const aNeg = Number.isNaN(Math.sqrt(y)) ? 1 : 0;\n"
        "    const aStr = Math.sqrt(s);\n"
        "    const aObj = Math.sqrt(obj);\n"
        "    return a0 + a1 + negZero + aInt + aNeg + aStr + aObj;\n"
        "  }\n"
        "  const vo = { valueOf() { return 49; } };\n"
        "  let mAcc = 0;\n"
        "  for (let i = 0; i < 150; i++) mAcc += sqrtEdges(9, -1, '25', vo);\n"
        "\n"
        "  /* B-5b: Consecutive JSON.stringify decline-recovery + space=2 fast path */\n"
        "  let jAcc = 0;\n"
        "  const declined = { a: 1, toJSON() { return { ok: 2 }; } };\n"
        "  const plain = { x: 10, y: 'hi', z: [1, 2, 3] };\n"
        "  for (let i = 0; i < 150; i++) {\n"
        "    const s1 = JSON.stringify(declined);\n"
        "    const s2 = JSON.stringify(plain);\n"
        "    const s3 = JSON.stringify(plain, null, 2);\n"
        "    jAcc += s1.length + s2.length + s3.length;\n"
        "  }\n"
        "  delete declined.toJSON;\n"
        "  const afterDel = JSON.stringify(declined);\n"
        "  return `${mAcc}:${jAcc}:${afterDel}`;\n"
        "})()";
    JSValue rv = JS_Eval(ctx, src, strlen(src), "<u79>", JS_EVAL_TYPE_GLOBAL);
    int bad = 0;
    if (JS_IsException(rv)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "U79 exception (interp=%d): %s\n", force_interp, es ? es : "?");
        if (es)
            JS_FreeCString(ctx, es);
        JS_FreeValue(ctx, exc);
        bad = 1;
    } else {
        const char *cs = JS_ToCString(ctx, rv);
        if (!cs) {
            bad = 1;
        } else {
            snprintf(out_buf, out_cap, "%s", cs);
            JS_FreeCString(ctx, cs);
        }
    }
    JS_FreeValue(ctx, rv);
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JS_FreeRuntime(rt);
    return bad;
}

#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
typedef struct TJitWinAbiCanaryArg {
    JSContext *ctx;
    int ok;
} TJitWinAbiCanaryArg;

static void u79_win_abi_canary_eval(void *opaque)
{
    TJitWinAbiCanaryArg *arg = (TJitWinAbiCanaryArg *)opaque;
    const char *script =
        "(function() {\n"
        "  const s = '____aaaaabbbbb1234567890_hello_foo_bar_baz_qux_DEADbeef0123456789_'.repeat(8);\n"
        "  const pats = [\n"
        "    /hello/, /x/, /^____/, /foo|bar|baz|qux/,\n"
        "    /[a-z0-9_]+/, /[a-fA-F0-9]+/, /[a-z]+[0-9]+/,\n"
        "    /([a-z]+)([0-9]+)_([a-z]+)/, /[a-z]+?[0-9]+?_/,\n"
        "    /[a-z]{3,8}[0-9]{2,6}/, /([a-z0-9]+)*X/, /(a+)+b/,\n"
        "    /[a-z0-9_]+(?:foo|bar|baz)[0-9a-f]+/g,\n"
        "    /(?:[a-z]{2,5}|[0-9]{2,5})+?hello/,\n"
        "  ];\n"
        "  let acc = 0;\n"
        "  for (let iter = 0; iter < 60; iter++) {\n"
        "    for (let i = 0; i < pats.length; i++) {\n"
        "      const m = pats[i].exec(s);\n"
        "      if (m) acc += m[0].length;\n"
        "      if (pats[i].test(s)) acc++;\n"
        "    }\n"
        "    let a = 1.5, b = 2.25, c = 3.75, d = 4.125;\n"
        "    for (let j = 0; j < 120; j++) {\n"
        "      a = Math.sqrt(a + 1.0) + b * 0.5;\n"
        "      b = b + c * 0.25 - d * 0.125;\n"
        "      c = c * 0.99 + a * 0.01;\n"
        "      d = d + (j & 7) * 0.5;\n"
        "    }\n"
        "    acc += ((a + b + c + d) | 0) + JSON.stringify({ k: iter, v: 'ok' }).length;\n"
        "  }\n"
        "  return acc;\n"
        "})();";
    JSValue v = JS_Eval(arg->ctx, script, strlen(script), "<u79_abi_canary>", JS_EVAL_TYPE_GLOBAL);
    if (!JS_IsException(v)) {
        int32_t res = 0;
        if (JS_ToInt32(arg->ctx, &res, v) == 0 && res != 0)
            arg->ok = 1;
    }
    JS_FreeValue(arg->ctx, v);
}

static int test_u79_windows_nonvolatile_gpr_xmm_canary(void)
{
    /* Strict W^X hardware C-ABI canary: loads distinct sentinels into all 8 non-volatile GPRs
     * (bits 0..7) and all 10 128-bit XMM6..XMM15 registers (bits 8..17), invokes fn(arg),
     * verifies 0 bits changed, and restores the caller's registers. */
    static const uint8_t kCanaryStub[824] = {
        0x53u, 0x55u, 0x57u, 0x56u, 0x41u, 0x54u, 0x41u, 0x55u, 0x41u, 0x56u, 0x41u, 0x57u, 0x48u,
        0x81u, 0xecu, 0xb8u, 0x01u, 0x00u, 0x00u, 0x48u, 0x89u, 0x8cu, 0x24u, 0xa0u, 0x01u, 0x00u,
        0x00u, 0x48u, 0x89u, 0x94u, 0x24u, 0xa8u, 0x01u, 0x00u, 0x00u, 0xf3u, 0x0fu, 0x7fu, 0x74u,
        0x24u, 0x20u, 0xf3u, 0x0fu, 0x7fu, 0x7cu, 0x24u, 0x30u, 0xf3u, 0x44u, 0x0fu, 0x7fu, 0x44u,
        0x24u, 0x40u, 0xf3u, 0x44u, 0x0fu, 0x7fu, 0x4cu, 0x24u, 0x50u, 0xf3u, 0x44u, 0x0fu, 0x7fu,
        0x54u, 0x24u, 0x60u, 0xf3u, 0x44u, 0x0fu, 0x7fu, 0x5cu, 0x24u, 0x70u, 0xf3u, 0x44u, 0x0fu,
        0x7fu, 0xa4u, 0x24u, 0x80u, 0x00u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu, 0x7fu, 0xacu, 0x24u,
        0x90u, 0x00u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu, 0x7fu, 0xb4u, 0x24u, 0xa0u, 0x00u, 0x00u,
        0x00u, 0xf3u, 0x44u, 0x0fu, 0x7fu, 0xbcu, 0x24u, 0xb0u, 0x00u, 0x00u, 0x00u, 0x33u, 0xc0u,
        0x67u, 0x8du, 0x50u, 0x55u, 0x88u, 0x94u, 0x04u, 0xc0u, 0x00u, 0x00u, 0x00u, 0xffu, 0xc0u,
        0x3du, 0xe0u, 0x00u, 0x00u, 0x00u, 0x72u, 0xecu, 0xf3u, 0x0fu, 0x6fu, 0xb4u, 0x24u, 0xc0u,
        0x00u, 0x00u, 0x00u, 0xf3u, 0x0fu, 0x6fu, 0xbcu, 0x24u, 0xd0u, 0x00u, 0x00u, 0x00u, 0xf3u,
        0x44u, 0x0fu, 0x6fu, 0x84u, 0x24u, 0xe0u, 0x00u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu, 0x6fu,
        0x8cu, 0x24u, 0xf0u, 0x00u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0x94u, 0x24u, 0x00u,
        0x01u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0x9cu, 0x24u, 0x10u, 0x01u, 0x00u, 0x00u,
        0xf3u, 0x44u, 0x0fu, 0x6fu, 0xa4u, 0x24u, 0x20u, 0x01u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu,
        0x6fu, 0xacu, 0x24u, 0x30u, 0x01u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0xb4u, 0x24u,
        0x40u, 0x01u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0xbcu, 0x24u, 0x50u, 0x01u, 0x00u,
        0x00u, 0x48u, 0x8bu, 0x9cu, 0x24u, 0x60u, 0x01u, 0x00u, 0x00u, 0x48u, 0x8bu, 0xacu, 0x24u,
        0x68u, 0x01u, 0x00u, 0x00u, 0x48u, 0x8bu, 0xbcu, 0x24u, 0x70u, 0x01u, 0x00u, 0x00u, 0x48u,
        0x8bu, 0xb4u, 0x24u, 0x78u, 0x01u, 0x00u, 0x00u, 0x4cu, 0x8bu, 0xa4u, 0x24u, 0x80u, 0x01u,
        0x00u, 0x00u, 0x4cu, 0x8bu, 0xacu, 0x24u, 0x88u, 0x01u, 0x00u, 0x00u, 0x4cu, 0x8bu, 0xb4u,
        0x24u, 0x90u, 0x01u, 0x00u, 0x00u, 0x4cu, 0x8bu, 0xbcu, 0x24u, 0x98u, 0x01u, 0x00u, 0x00u,
        0x48u, 0x8bu, 0x84u, 0x24u, 0xa0u, 0x01u, 0x00u, 0x00u, 0x48u, 0x8bu, 0x8cu, 0x24u, 0xa8u,
        0x01u, 0x00u, 0x00u, 0xffu, 0xd0u, 0x45u, 0x33u, 0xd2u, 0x48u, 0x3bu, 0x9cu, 0x24u, 0x60u,
        0x01u, 0x00u, 0x00u, 0x74u, 0x04u, 0x41u, 0x83u, 0xcau, 0x01u, 0x48u, 0x3bu, 0xacu, 0x24u,
        0x68u, 0x01u, 0x00u, 0x00u, 0x74u, 0x04u, 0x41u, 0x83u, 0xcau, 0x02u, 0x48u, 0x3bu, 0xbcu,
        0x24u, 0x70u, 0x01u, 0x00u, 0x00u, 0x74u, 0x04u, 0x41u, 0x83u, 0xcau, 0x04u, 0x48u, 0x3bu,
        0xb4u, 0x24u, 0x78u, 0x01u, 0x00u, 0x00u, 0x74u, 0x04u, 0x41u, 0x83u, 0xcau, 0x08u, 0x4cu,
        0x3bu, 0xa4u, 0x24u, 0x80u, 0x01u, 0x00u, 0x00u, 0x74u, 0x04u, 0x41u, 0x83u, 0xcau, 0x10u,
        0x4cu, 0x3bu, 0xacu, 0x24u, 0x88u, 0x01u, 0x00u, 0x00u, 0x74u, 0x04u, 0x41u, 0x83u, 0xcau,
        0x20u, 0x4cu, 0x3bu, 0xb4u, 0x24u, 0x90u, 0x01u, 0x00u, 0x00u, 0x74u, 0x04u, 0x41u, 0x83u,
        0xcau, 0x40u, 0x4cu, 0x3bu, 0xbcu, 0x24u, 0x98u, 0x01u, 0x00u, 0x00u, 0x74u, 0x07u, 0x41u,
        0x81u, 0xcau, 0x80u, 0x00u, 0x00u, 0x00u, 0x66u, 0x0fu, 0x74u, 0xb4u, 0x24u, 0xc0u, 0x00u,
        0x00u, 0x00u, 0x66u, 0x0fu, 0xd7u, 0xc6u, 0x3du, 0xffu, 0xffu, 0x00u, 0x00u, 0x74u, 0x07u,
        0x41u, 0x81u, 0xcau, 0x00u, 0x01u, 0x00u, 0x00u, 0x66u, 0x0fu, 0x74u, 0xbcu, 0x24u, 0xd0u,
        0x00u, 0x00u, 0x00u, 0x66u, 0x0fu, 0xd7u, 0xc7u, 0x3du, 0xffu, 0xffu, 0x00u, 0x00u, 0x74u,
        0x07u, 0x41u, 0x81u, 0xcau, 0x00u, 0x02u, 0x00u, 0x00u, 0x66u, 0x44u, 0x0fu, 0x74u, 0x84u,
        0x24u, 0xe0u, 0x00u, 0x00u, 0x00u, 0x66u, 0x41u, 0x0fu, 0xd7u, 0xc0u, 0x3du, 0xffu, 0xffu,
        0x00u, 0x00u, 0x74u, 0x07u, 0x41u, 0x81u, 0xcau, 0x00u, 0x04u, 0x00u, 0x00u, 0x66u, 0x44u,
        0x0fu, 0x74u, 0x8cu, 0x24u, 0xf0u, 0x00u, 0x00u, 0x00u, 0x66u, 0x41u, 0x0fu, 0xd7u, 0xc1u,
        0x3du, 0xffu, 0xffu, 0x00u, 0x00u, 0x74u, 0x07u, 0x41u, 0x81u, 0xcau, 0x00u, 0x08u, 0x00u,
        0x00u, 0x66u, 0x44u, 0x0fu, 0x74u, 0x94u, 0x24u, 0x00u, 0x01u, 0x00u, 0x00u, 0x66u, 0x41u,
        0x0fu, 0xd7u, 0xc2u, 0x3du, 0xffu, 0xffu, 0x00u, 0x00u, 0x74u, 0x07u, 0x41u, 0x81u, 0xcau,
        0x00u, 0x10u, 0x00u, 0x00u, 0x66u, 0x44u, 0x0fu, 0x74u, 0x9cu, 0x24u, 0x10u, 0x01u, 0x00u,
        0x00u, 0x66u, 0x41u, 0x0fu, 0xd7u, 0xc3u, 0x3du, 0xffu, 0xffu, 0x00u, 0x00u, 0x74u, 0x07u,
        0x41u, 0x81u, 0xcau, 0x00u, 0x20u, 0x00u, 0x00u, 0x66u, 0x44u, 0x0fu, 0x74u, 0xa4u, 0x24u,
        0x20u, 0x01u, 0x00u, 0x00u, 0x66u, 0x41u, 0x0fu, 0xd7u, 0xc4u, 0x3du, 0xffu, 0xffu, 0x00u,
        0x00u, 0x74u, 0x07u, 0x41u, 0x81u, 0xcau, 0x00u, 0x40u, 0x00u, 0x00u, 0x66u, 0x44u, 0x0fu,
        0x74u, 0xacu, 0x24u, 0x30u, 0x01u, 0x00u, 0x00u, 0x66u, 0x41u, 0x0fu, 0xd7u, 0xc5u, 0x3du,
        0xffu, 0xffu, 0x00u, 0x00u, 0x74u, 0x07u, 0x41u, 0x81u, 0xcau, 0x00u, 0x80u, 0x00u, 0x00u,
        0x66u, 0x44u, 0x0fu, 0x74u, 0xb4u, 0x24u, 0x40u, 0x01u, 0x00u, 0x00u, 0x66u, 0x41u, 0x0fu,
        0xd7u, 0xc6u, 0x3du, 0xffu, 0xffu, 0x00u, 0x00u, 0x74u, 0x07u, 0x41u, 0x81u, 0xcau, 0x00u,
        0x00u, 0x01u, 0x00u, 0x66u, 0x44u, 0x0fu, 0x74u, 0xbcu, 0x24u, 0x50u, 0x01u, 0x00u, 0x00u,
        0x66u, 0x41u, 0x0fu, 0xd7u, 0xc7u, 0x3du, 0xffu, 0xffu, 0x00u, 0x00u, 0x74u, 0x07u, 0x41u,
        0x81u, 0xcau, 0x00u, 0x00u, 0x02u, 0x00u, 0xf3u, 0x0fu, 0x6fu, 0x74u, 0x24u, 0x20u, 0xf3u,
        0x0fu, 0x6fu, 0x7cu, 0x24u, 0x30u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0x44u, 0x24u, 0x40u, 0xf3u,
        0x44u, 0x0fu, 0x6fu, 0x4cu, 0x24u, 0x50u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0x54u, 0x24u, 0x60u,
        0xf3u, 0x44u, 0x0fu, 0x6fu, 0x5cu, 0x24u, 0x70u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0xa4u, 0x24u,
        0x80u, 0x00u, 0x00u, 0x00u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0xacu, 0x24u, 0x90u, 0x00u, 0x00u,
        0x00u, 0xf3u, 0x44u, 0x0fu, 0x6fu, 0xb4u, 0x24u, 0xa0u, 0x00u, 0x00u, 0x00u, 0xf3u, 0x44u,
        0x0fu, 0x6fu, 0xbcu, 0x24u, 0xb0u, 0x00u, 0x00u, 0x00u, 0x41u, 0x8bu, 0xc2u, 0x48u, 0x81u,
        0xc4u, 0xb8u, 0x01u, 0x00u, 0x00u, 0x41u, 0x5fu, 0x41u, 0x5eu, 0x41u, 0x5du, 0x41u, 0x5cu,
        0x5eu, 0x5fu, 0x5du, 0x5bu, 0xc3u,
    };
    void *page = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    CHECK(page != NULL, "u79 VirtualAlloc canary page");
    memcpy(page, kCanaryStub, sizeof(kCanaryStub));
    DWORD old_prot = 0;
    BOOL rx_ok = VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old_prot);
    if (!rx_ok) {
        VirtualFree(page, 0, MEM_RELEASE);
        return 1;
    }
    typedef uint32_t (*CanaryCallFn)(void (*)(void *), void *);
    CanaryCallFn call_canary = (CanaryCallFn)(uintptr_t)page;
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    TJitWinAbiCanaryArg arg;
    arg.ctx = ctx;
    arg.ok = 0;
    uint32_t mask = ctx ? call_canary(u79_win_abi_canary_eval, &arg) : 0xffffffffu;
    if (ctx)
        JS_FreeContext(ctx);
    if (rt)
        JS_FreeRuntime(rt);
    VirtualFree(page, 0, MEM_RELEASE);
    CHECK(arg.ok == 1, "u79 Windows C-ABI canary script eval ok");
    CHECK(mask == 0u, "u79 Windows non-volatile GPR + XMM6..XMM15 0-bit clobber");
    return 0;
}
#endif

static int test_u79_math_sqrt_json_decline_and_abi_canary(void)
{
    char jit_out[256] = {0};
    char ref_out[256] = {0};
    CHECK(run_u79_on_runtime(0, jit_out, sizeof(jit_out)) == 0, "u79 JIT run");
    CHECK(run_u79_on_runtime(1, ref_out, sizeof(ref_out)) == 0, "u79 Tier-0 reference run");
    CHECK(strcmp(jit_out, ref_out) == 0, "u79 Math.sqrt + JSON decline parity");
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
    if (test_u79_windows_nonvolatile_gpr_xmm_canary() != 0)
        return 1;
#endif
    return 0;
}
