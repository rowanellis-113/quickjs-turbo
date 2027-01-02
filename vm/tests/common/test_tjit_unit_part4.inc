/* QuickJS-Turbo TJIT Unit Tests: Part 4 (U81..U93) */
static int test_u81_f64_int_tag_invariant_and_typedarray_parity(void)
{
    static const char src[] =
        "(() => {\n"
        "  /* Gate A-1 Vector 1: OP_mod with Float64 operand returning exact JS_TAG_INT */\n"
        "  function f_mod(flag) {\n"
        "    var base = 6.5; base = base - 0.5;\n"
        "    var acc = 0.5; acc = base % 4;\n"
        "    if (flag) { flag = 2; }\n"
        "    return acc - 0.5;\n"
        "  }\n"
        "  /* Gate A-1 Vector 2: BOOL operands in OP_div / OP_sub / OP_mul and OP_pow exact int */\n"
        "  function f_bool_div(flag) {\n"
        "    var b = true, acc = 0.5;\n"
        "    acc = b / 1;\n"
        "    if (flag) { flag = 2; }\n"
        "    return acc - 0.5;\n"
        "  }\n"
        "  function f_bool_sub_mul_pow(flag) {\n"
        "    var b = true, x = 2.5 - 0.5;\n"
        "    var s = x - b;\n"
        "    var m = x * b;\n"
        "    var p = x ** 3;\n"
        "    if (flag) { flag = 2; }\n"
        "    return (s - 0.5) + (m - 0.5) + (p - 0.5);\n"
        "  }\n"
        "  /* Gate A-1 Vector 3A & 3B: Mid-loop OSR pinned (XMM8..11) and unpinned (5th+ local) */\n"
        "  function f_div_osr(n) {\n"
        "    let d = 1, acc = 4 / d;\n"
        "    for (let i = 0; i < n; i++) acc = acc / d;\n"
        "    return acc;\n"
        "  }\n"
        "  function f_div_unpinned(n) {\n"
        "    let d = 1, a = 0.5, b = 1.5, c = 2.5, g = 3.5, acc = 4 / d;\n"
        "    for (let i = 0; i < n; i++) { a -= 0.25; b -= 0.25; c -= 0.25; g -= 0.25; acc = acc / d; }\n"
        "    return acc + (a === 0.5 - n * 0.25 ? 1 : -1000);\n"
        "  }\n"
        "  /* Gate A-1 Vector 3C: OSR with arg slot holding JS_TAG_INT (borrowed argv protection) */\n"
        "  function f_div_arg_osr(acc, n) {\n"
        "    let d = 1;\n"
        "    for (let i = 0; i < n; i++) acc = acc / d;\n"
        "    return acc;\n"
        "  }\n"
        "  /* Gate B-1: All 9 numeric TypedArray types through local-slot OP_get_array_el */\n"
        "  function sumTA(arr, n) {\n"
        "    let s = 0;\n"
        "    for (let i = 0; i < n; i++) s += arr[i & 3];\n"
        "    return s;\n"
        "  }\n"
        "  let r_mod = 0, r_bdiv = 0, r_bsmp = 0;\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    r_mod = f_mod(i & 1);\n"
        "    r_bdiv = f_bool_div(i & 1);\n"
        "    r_bsmp = f_bool_sub_mul_pow(i & 1);\n"
        "  }\n"
        "  const r_osr_pin = f_div_osr(200000);\n"
        "  const r_osr_unpin = f_div_unpinned(200000);\n"
        "  const r_osr_arg = f_div_arg_osr(4, 200000);\n"
        "  const tas = [\n"
        "    new Int8Array([-128, -1, 0, 127]),\n"
        "    new Uint8Array([0, 1, 128, 255]),\n"
        "    new Uint8ClampedArray([0, 10, 200, 255]),\n"
        "    new Int16Array([-32768, -1, 0, 32767]),\n"
        "    new Uint16Array([0, 1, 32768, 65535]),\n"
        "    new Int32Array([-100000, -1, 0, 100000]),\n"
        "    new Uint32Array([0, 1, 0x7fffffff, 0x80000005]),\n"
        "    new Float32Array([-1.5, 0.25, 1.5, 2.75]),\n"
        "    new Float64Array([-1.25, 0.5, 2.5, 4.25]),\n"
        "  ];\n"
        "  const taSums = [];\n"
        "  for (let t = 0; t < tas.length; t++) {\n"
        "    let v = 0;\n"
        "    for (let k = 0; k < 24; k++) v = sumTA(tas[t], 16);\n"
        "    taSums.push(v);\n"
        "  }\n"
        "  return `${r_mod}|${r_bdiv}|${r_bsmp}|${r_osr_pin}|${r_osr_unpin}|${r_osr_arg}|${taSums.join(',')}`;\n"
        "})()";

    const char *expected = "1.5|0.5|9.5|4|5|4|-8,1536,1860,-8,393216,-4,17179869204,12,24";
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32] = {0};
        int had_prev = (prev_jit != NULL);
        if (had_prev)
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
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
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u81>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs || strcmp(cs, expected) != 0) {
                fprintf(stderr, "U81 mismatch (mode=%d): got '%s', expected '%s'\n", mode,
                        cs ? cs : "<null>", expected);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    return 0;
}

static int test_u82_typedarray_len_put_and_closure_cmp_parity(void)
{
    static const char src[] =
        "(() => {\n"
        "  /* 1. All 9 numeric TypedArrays through Tier-2 hoisted .length + put + get loops */\n"
        "  function fillAndSum(ta, base) {\n"
        "    for (let i = 0; i < ta.length; i++) ta[i] = base + i;\n"
        "    let s = 0;\n"
        "    for (let i = 0; i < ta.length; i++) s += ta[i];\n"
        "    return s;\n"
        "  }\n"
        "  const tas = [\n"
        "    new Int8Array(4), new Uint8Array(4), new Uint8ClampedArray(4),\n"
        "    new Int16Array(4), new Uint16Array(4), new Int32Array(4),\n"
        "    new Uint32Array(4), new Float32Array(4), new Float64Array(4),\n"
        "  ];\n"
        "  const bases = [-130, 254, 254, 32766, 65534, 1000, -2, 1.5, 1.25];\n"
        "  const taOut = [];\n"
        "  for (let t = 0; t < tas.length; t++) {\n"
        "    let r = 0;\n"
        "    for (let k = 0; k < 40; k++) r = fillAndSum(tas[t], bases[t]);\n"
        "    taOut.push(r);\n"
        "  }\n"
        "  /* Own .length shadow must invalidate TypedArray.prototype.length fast path */\n"
        "  const shadowed = new Uint16Array([10, 20, 30, 40]);\n"
        "  let shSum = 0;\n"
        "  for (let k = 0; k < 40; k++) shSum = fillAndSum(shadowed, 5);\n"
        "  Object.defineProperty(shadowed, 'length', { value: 2 });\n"
        "  const shAfter = fillAndSum(shadowed, 100);\n"
        "  /* 2. Closure-bound loop comparisons: Int32, Float64, and IEEE-754 NaN */\n"
        "  function makeClosureLoop(limit) {\n"
        "    return function run() {\n"
        "      let c = 0;\n"
        "      for (let i = 0; i < limit; i++) c += 1;\n"
        "      for (let i = 0; i <= limit; i++) c += 2;\n"
        "      return c;\n"
        "    };\n"
        "  }\n"
        "  const runI32 = makeClosureLoop(6);\n"
        "  const runF64 = makeClosureLoop(4.5);\n"
        "  const runNaN = makeClosureLoop(NaN);\n"
        "  let ci = 0, cf = 0, cn = 0;\n"
        "  for (let k = 0; k < 48; k++) { ci = runI32(); cf = runF64(); cn = runNaN(); }\n"
        "  /* 3. Pure Float64 stencil loop with multiple borrowed arrays and unpinned indices */\n"
        "  function stencilSim() {\n"
        "    const w = 16, row = 18;\n"
        "    function step(x, x0, y, y0, a, invC) {\n"
        "      let lastRow = 0, cur = row, nextRow = row * 2;\n"
        "      let lx = x[cur], ly = y[cur];\n"
        "      ++cur;\n"
        "      for (let i = 1; i <= w; i++) {\n"
        "        lx = x[cur] = (x0[cur] + a * (lx + x[cur] + x[lastRow] + x[nextRow])) * invC;\n"
        "        ly = y[cur] = (y0[cur] + a * (ly + y[++cur] + y[++lastRow] + y[++nextRow])) * invC;\n"
        "      }\n"
        "      return Math.round((lx + ly) * 1e6);\n"
        "    }\n"
        "    const x = new Array(row * 3).fill(0.5), x0 = new Array(row * 3).fill(0.25);\n"
        "    const y = new Array(row * 3).fill(0.75), y0 = new Array(row * 3).fill(0.125);\n"
        "    let out = 0;\n"
        "    for (let k = 0; k < 48; k++) out = step(x, x0, y, y0, 1, 0.2);\n"
        "    return out;\n"
        "  }\n"
        "  return `${taOut.join(',')}|${shSum}|${shAfter}|${ci}|${cf}|${cn}|${stencilSim()}`;\n"
        "})()";

    char ref_buf[256] = {0};
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32] = {0};
        int had_prev = (prev_jit != NULL);
        if (had_prev)
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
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
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u82>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U82 mismatch: jit='%s' != tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    return 0;
}

static JSValue u83_set_u8_class_proto(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv)
{
    (void)this_val;
    if (argc < 2)
        return JS_UNDEFINED;
    JSClassID cid = JS_GetClassID(argv[0]);
    JS_SetClassProto(ctx, cid, JS_DupValue(ctx, argv[1]));
    return JS_UNDEFINED;
}

static int test_u83_set_class_proto_ta_len_and_audit_parity(void)
{
    static const char src[] =
        "(() => {\n"
        "  /* 1. P1-1 + P3-3: JS_SetClassProto must invalidate TypedArray .length IC & null-proto guard */\n"
        "  function leafLen(a) { return a.length; }\n"
        "  function inlinedLen(a) { return leafLen(a); }\n"
        "  function loopLen(a) { let s = 0; for (let i = 0; i < 4; i++) s += a.length; return s; }\n"
        "  const baseTa = new Uint8Array(12);\n"
        "  let warm = 0;\n"
        "  for (let i = 0; i < 60; i++) warm += leafLen(baseTa) + inlinedLen(baseTa) + loopLen(baseTa);\n"
        "  const customProto = { length: 777 };\n"
        "  setU8ClassProto(baseTa, customProto);\n"
        "  const taCustom = new Uint8Array(12);\n"
        "  Object.setPrototypeOf(taCustom, customProto);\n"
        "  const rCustom = [leafLen(taCustom), inlinedLen(taCustom), loopLen(taCustom)].join(',');\n"
        "  setU8ClassProto(baseTa, null);\n"
        "  const taNull = new Uint8Array(12);\n"
        "  Object.setPrototypeOf(taNull, null);\n"
        "  const rNull = [String(leafLen(taNull)), String(inlinedLen(taNull)), String(loopLen(taNull))].join(',');\n"
        "  /* 2. P1-2: No-loop arguments functions past 16+ calls */\n"
        "  function noLoopArgs() { return arguments.length + (arguments[0] | 0) + (arguments[1] | 0); }\n"
        "  let aSum = 0;\n"
        "  for (let i = 0; i < 80; i++) aSum += noLoopArgs(i, i + 1, 9);\n"
        "  /* 3. P2-3: Latin-1 0x80..0xFF NEON dual-table RegExp + IMM_I32*IMM_I32 (-0 edge) */\n"
        "  const latin = 'aaaa\\u00e9\\u00f1\\u00fc\\u00dfbbbb\\u00c0\\u00ffcccc'.repeat(8);\n"
        "  const m1 = latin.match(/[\\u00e0-\\u00ff]+/g);\n"
        "  const m2 = latin.match(/[^a-z\\u00e0-\\u00ff]+/g);\n"
        "  function immMulCheck(n) {\n"
        "    let s = 0;\n"
        "    for (let i = 0; i < n; i++) s += (7 * 9) + (-3 * 4);\n"
        "    const negZero = 0 * -1;\n"
        "    return s + ':' + Object.is(negZero, -0) + ':' + Object.is(-1 * 0, -0);\n"
        "  }\n"
        "  return [warm, rCustom, rNull, aSum, m1 ? m1.length : -1, m2 ? m2.length : -1, immMulCheck(40)].join('|');\n"
        "})()";
    char ref_buf[256] = {0};
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32] = {0};
        int had_prev = (prev_jit != NULL);
        if (had_prev)
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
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
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "setU8ClassProto",
                          JS_NewCFunction(ctx, u83_set_u8_class_proto, "setU8ClassProto", 2));
        JS_FreeValue(ctx, g);
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u83>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
                if (!strstr(ref_buf, "|777,777,3108|undefined,undefined,NaN|")) {
                    fprintf(stderr, "U83 unexpected tier0 baseline: '%s'\n", ref_buf);
                    bad = 1;
                }
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U83 mismatch: jit='%s' != tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    return 0;
}

/* U84: Regression test for P2-1 (elide_args + elide_rest in Tier-1 & Tier-2 + mid-loop
 * spec-deopt materialization), P2-2 (pure-ASM OP_in fast stub with OWN/UNSET/Symbol/empty-{}/
 * epoch-invalidation/getter/Proxy), and P2-3a (>4096B Tier-2 function parity). */
static int test_u84_elide_args_rest_in_and_large_t2_parity(void)
{
    static const char *src =
        "(function () {\n"
        "  'use strict';\n"
        "  const out = [];\n"
        "  /* 1) P2-1a: elide_args loopless + looped + Tier-2 spec-deopt materialization */\n"
        "  function sumArgs() {\n"
        "    let s = 0;\n"
        "    for (let i = 0; i < arguments.length; i++) s += arguments[i];\n"
        "    return s;\n"
        "  }\n"
        "  function pickConst(a) {\n"
        "    return arguments.length * 100 + (arguments[0] | 0) + (arguments[2] | 0) +\n"
        "           (arguments[5] === undefined ? 7 : 0) + (arguments[-1] === undefined ? 3 : 0);\n"
        "  }\n"
        "  function pickDyn(idx) {\n"
        "    return arguments[idx];\n"
        "  }\n"
        "  function mappedCheck(x) {\n"
        "    return (function (a) { a = 99; return arguments[0]; })(x);\n"
        "  }\n"
        "  let s1 = 0, s2 = 0;\n"
        "  for (let k = 0; k < 200; k++) {\n"
        "    s1 += sumArgs(1, 2, 3, k & 7, 5);\n"
        "    s2 += pickConst(10, 20, 30, 40);\n"
        "    if (k === 180) s2 += pickConst(1);\n"
        "  }\n"
        "  /* Trigger Tier-2 speculative deopt mid-loop inside elide_args (int -> float -> string) */\n"
        "  const deoptF = sumArgs(1, 2, 3.5, 4);\n"
        "  const deoptS = sumArgs(1, 2, 'x', 4);\n"
        "  /* Trigger slow path in elide_args with non-int/OOB/property keys */\n"
        "  let dynAcc = '';\n"
        "  for (let k = 0; k < 100; k++) {\n"
        "    const r0 = pickDyn(1, 'A', 'B');\n"
        "    const r1 = pickDyn(9, 'A', 'B');\n"
        "    const r2 = pickDyn('length', 'A', 'B');\n"
        "    if (k === 99) dynAcc = r0 + ',' + r1 + ',' + r2;\n"
        "  }\n"
        "  out.push(s1 + ',' + s2 + ',' + deoptF + ',' + deoptS + ',' + dynAcc + ',' + mappedCheck(1));\n"
        "\n"
        "  /* 2) P2-1b: elide_rest function + method + leading arg + Tier-2 rkind==1 spec-deopt + custom iterator */\n"
        "  function add4(a, b, c, d) { return (a | 0) + (b | 0) * 2 + (c | 0) * 3 + (d | 0) * 4; }\n"
        "  function addObjs(x, y) { return x.v + y.v * 2; }\n"
        "  function fwdFn(...rest) { return add4(...rest); }\n"
        "  function fwdLead(x, ...rest) { return x * 10 + add4(...rest); }\n"
        "  function fwdDeopt(a, ...rest) { const t = a + 1; return t ? addObjs(...rest) : 0; }\n"
        "  function outerFwd(...rest) { return fwdDeopt(...rest); }\n"
        "  const rec = { base: 7, m(a, b, c) { return this.base + a + b * 2 + c * 3; } };\n"
        "  function fwdMeth(o, ...rest) { return o.m(...rest); }\n"
        "  let r1 = 0, r2 = 0, r3 = 0, rDeopt = 0;\n"
        "  for (let k = 0; k < 200; k++) {\n"
        "    r1 += fwdFn(1, 2, 3, k & 3);\n"
        "    r2 += fwdLead(k & 3, 4, 5, 6, 7);\n"
        "    r3 += fwdMeth(rec, 1, 2, k & 3);\n"
        "    rDeopt += outerFwd(k & 3, { v: 10 }, { v: 20 });\n"
        "  }\n"
        "  /* Trigger Tier-2 spec-deopt inside fwdDeopt(rkind==1) with refcounted args passed via outerFwd/apply */\n"
        "  const keep1 = { v: 11 }, keep2 = { v: 22 };\n"
        "  rDeopt += outerFwd('str', keep1, keep2);\n"
        "  rDeopt += fwdDeopt.apply(null, ['str2', keep1, keep2]);\n"
        "  rDeopt += keep1.v + keep2.v;\n"
        "  /* Exercise elide_args dynamic index after non-int (dirty upper-32b JSValue union) */\n"
        "  function pickAfterFloat() {\n"
        "    let idx = 1.5;\n"
        "    let acc = 0;\n"
        "    for (let k = 0; k < 40; k++) {\n"
        "      idx = (k & 1) ? (k & 3) : 0;\n"
        "      acc += (arguments[idx] | 0);\n"
        "    }\n"
        "    return acc;\n"
        "  }\n"
        "  let rDirty = 0;\n"
        "  for (let k = 0; k < 120; k++) rDirty += pickAfterFloat(5, 6, 7, 8);\n"
        "  /* Mutate Array.prototype[Symbol.iterator] to verify elide_rest bailout parity */\n"
        "  const origIter = Array.prototype[Symbol.iterator];\n"
        "  Array.prototype[Symbol.iterator] = function* () {\n"
        "    for (let i = 0; i < this.length; i++) yield this[i] + 100;\n"
        "  };\n"
        "  let rCustom = 0;\n"
        "  try {\n"
        "    rCustom = fwdFn(1, 2, 3, 4) + fwdMeth(rec, 1, 2, 3);\n"
        "  } finally {\n"
        "    Array.prototype[Symbol.iterator] = origIter;\n"
        "  }\n"
        "  out.push(r1 + ',' + r2 + ',' + r3 + ',' + rDeopt + ',' + rDirty + ',' + rCustom);\n"
        "\n"
        "  /* 3) P2-2: OP_in pure-ASM fast stub (OWN, UNSET, empty {}, Symbol, proto, delete, getter, Proxy) */\n"
        "  const symHit = Symbol('hit');\n"
        "  const symMiss = Symbol('miss');\n"
        "  let getterCalls = 0;\n"
        "  const o1 = { alpha: 1, beta: 2, [symHit]: 9 };\n"
        "  Object.defineProperty(o1, 'gprop', { get() { getterCalls++; return 42; }, configurable: true });\n"
        "  const emptyObj = {};\n"
        "  const protoObj = Object.create({ inherited: 123 });\n"
        "  let proxyTraps = 0;\n"
        "  const px = new Proxy({ k: 1 }, { has(t, p) { proxyTraps++; return p in t; } });\n"
        "  function checkIn(o, k1, k2, k3, k4) {\n"
        "    let c = 0;\n"
        "    for (let i = 0; i < 40; i++) {\n"
        "      if (k1 in o) c += 1;\n"
        "      if (k2 in o) c += 2;\n"
        "      if (k3 in o) c += 4;\n"
        "      if (k4 in o) c += 8;\n"
        "    }\n"
        "    return c;\n"
        "  }\n"
        "  /* Warm Symbol in istr_cache too */\n"
        "  let symWarm = 0;\n"
        "  for (let i = 0; i < 60; i++) symWarm += (o1[symHit] | 0) + (o1[symMiss] | 0);\n"
        "  let inA = 0, inE = 0, inP = 0, inS = 0, inPx = 0;\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    inA += checkIn(o1, 'alpha', 'missingKey', 'gprop', 'toString');\n"
        "    inE += checkIn(emptyObj, 'nope1', 'nope2', 'toString', 'nope3');\n"
        "    inP += checkIn(protoObj, 'inherited', 'nope1', 'toString', 'nope2');\n"
        "    inS += checkIn(o1, symHit, symMiss, 'beta', 'missingKey');\n"
        "    if (i < 5) inPx += checkIn(px, 'k', 'z', 'k', 'z');\n"
        "  }\n"
        "  /* Epoch invalidation: delete own key & add property on Object.prototype */\n"
        "  delete o1.alpha;\n"
        "  const afterDel = checkIn(o1, 'alpha', 'beta', 'missingKey', 'gprop');\n"
        "  Object.prototype.__u84_proto_key = 1;\n"
        "  let afterProtoAdd = 0;\n"
        "  try {\n"
        "    afterProtoAdd = checkIn(emptyObj, '__u84_proto_key', 'nope1', 'toString', 'nope2');\n"
        "  } finally {\n"
        "    delete Object.prototype.__u84_proto_key;\n"
        "  }\n"
        "  const afterProtoDel = checkIn(emptyObj, '__u84_proto_key', 'nope1', 'toString', 'nope2');\n"
        "  out.push([symWarm, inA, inE, inP, inS, inPx, getterCalls, proxyTraps, afterDel,\n"
        "            afterProtoAdd, afterProtoDel].join(','));\n"
        "\n"
        "  /* 4) P2-3a: Large (>4096B bytecode) looped function compiled through Tier-2 */\n"
        "  const bodyLines = ['let acc = 0; for (let i = 0; i < n; i++) {'];\n"
        "  for (let j = 0; j < 260; j++) {\n"
        "    bodyLines.push('acc = (acc + ((i ^ ' + j + ') & 15)) | 0;');\n"
        "  }\n"
        "  bodyLines.push('} return acc;');\n"
        "  const bigFn = new Function('n', bodyLines.join('\\n'));\n"
        "  let bigSum = 0;\n"
        "  for (let k = 0; k < 60; k++) bigSum = (bigSum + bigFn(20)) | 0;\n"
        "  out.push(String(bigSum));\n"
        "  return out.join('|');\n"
        "})();\n";

    char ref_buf[512];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32];
        int had_prev = 0;
        if (prev_jit) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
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
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u84>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U84 mismatch: jit='%s' != tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    return 0;
}

static int g_u85_irq_ticks = 0;
static int g_u85_irq_abort_at = 0;
static int u85_interrupt_cb(JSContext *ctx, void *opaque)
{
    (void)ctx;
    (void)opaque;
    g_u85_irq_ticks++;
    return (g_u85_irq_abort_at > 0 && g_u85_irq_ticks >= g_u85_irq_abort_at) ? 1 : 0;
}

static int test_u85_short_recursion_and_interrupt(void)
{
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "u85 rt");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "u85 ctx");

    /* 1) Self recursion, NFE recursion, multi-arg tail recursion, Error.stack across THIN_SELF,
     *    live binding reassignment mid-recursion, and exception unwind with borrowed self */
    const char *src =
        "function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }\n"
        "const nfe = function rec(n) { return n < 2 ? n : rec(n - 1) + rec(n - 2); };\n"
        "function tak(x, y, z) {\n"
        "  if (y >= x) return z;\n"
        "  return tak(tak(x - 1, y, z), tak(y - 1, z, x), tak(z - 1, x, y));\n"
        "}\n"
        "function ack(m, n) {\n"
        "  if (m === 0) return n + 1;\n"
        "  if (n === 0) return ack(m - 1, 1);\n"
        "  return ack(m - 1, ack(m, n - 1));\n"
        "}\n"
        "function traceDepth(n) {\n"
        "  if (n === 0) return new Error('leaf').stack;\n"
        "  return String(traceDepth(n - 1));\n"
        "}\n"
        "let dyn = function d(n) {\n"
        "  if (n === 2) { dyn = function(k) { return k + 100; }; }\n"
        "  return n <= 0 ? 1 : 1 + dyn(n - 1);\n"
        "};\n"
        "function throwArg() { throw new Error('arg_boom'); }\n"
        "function unwindSelf(n) {\n"
        "  if (n > 0) return unwindSelf(n - 1) + 1;\n"
        "  return unwindSelf(throwArg());\n"
        "}\n"
        "let caught = '';\n"
        "for (let i = 0; i < 40; i++) {\n"
        "  try { unwindSelf(4); } catch (e) { caught = e.message; }\n"
        "}\n"
        "let ovf = false;\n"
        "function inf(n) { return inf(n + 1) + 1; }\n"
        "try { inf(0); } catch (e) { ovf = (e instanceof RangeError); }\n"
        "let st = '';\n"
        "for (let i = 0; i < 80; i++) st = traceDepth(8);\n"
        "const okStack = st.indexOf('traceDepth') >= 0;\n"
        "let dynRes = 0;\n"
        "for (let i = 0; i < 80; i++) {\n"
        "  dyn = function d(n) {\n"
        "    if (n === 2) { dyn = function(k) { return k + 100; }; }\n"
        "    return n <= 0 ? 1 : 1 + dyn(n - 1);\n"
        "  };\n"
        "  dynRes = dyn(6);\n"
        "}\n"
        "function crossLeaf(a, b) {\n"
        "  if (a === 0) return new Error('cross').stack;\n"
        "  return crossLeaf(a - 1, b);\n"
        "}\n"
        "let crossDyn = null;\n"
        "let crossOk = true;\n"
        "for (let i = 0; i < 60; i++) {\n"
        "  crossDyn = function cd(n) {\n"
        "    if (n === 1) { crossDyn = function(k) { return crossLeaf(2, k); }; }\n"
        "    return n <= 0 ? '' : crossDyn(n - 1);\n"
        "  };\n"
        "  const cs = crossDyn(6);\n"
        "  if (cs.indexOf('crossLeaf') < 0 || cs.indexOf('cd') < 0) crossOk = false;\n"
        "}\n"
        "[fib(20), nfe(20), tak(18, 12, 6), ack(3, 4), caught, ovf, okStack, dynRes, crossOk].join(',');\n";

    JSValue v = JS_Eval(ctx, src, strlen(src), "<u85>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v), "u85 eval exception");
    const char *s = JS_ToCString(ctx, v);
    CHECK(s != NULL, "u85 to cstring");
    int ok_cmp = (strcmp(s, "6765,6765,7,125,arg_boom,true,true,106,true") == 0);
    if (!ok_cmp)
        fprintf(stderr, "u85 mismatch: got '%s'\n", s);
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, v);
    CHECK(ok_cmp, "u85 result match");

    /* 2) Regression test for interrupt_counter polling across >90,000 pure recursive JS calls */
    g_u85_irq_ticks = 0;
    g_u85_irq_abort_at = 0;
    JS_SetInterruptHandler(rt, u85_interrupt_cb, NULL);
    const char *irq_src =
        "function rsum(n) { return n < 2 ? 1 : rsum(n - 1) + rsum(n - 2); } rsum(23);";
    JSValue iv = JS_Eval(ctx, irq_src, strlen(irq_src), "<u85-irq>", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(iv), "u85 irq eval");
    int32_t ires = 0;
    CHECK(JS_ToInt32(ctx, &ires, iv) == 0, "u85 irq to_i32");
    JS_FreeValue(ctx, iv);
    CHECK(ires == 46368, "u85 irq value");
    CHECK(g_u85_irq_ticks >= 5, "u85 interrupt handler polled during pure recursion");

    /* 3) Also verify interrupt abort unwinds cleanly from deep THIN_SELF recursion */
    g_u85_irq_ticks = 0;
    g_u85_irq_abort_at = 2;
    JSValue av = JS_Eval(ctx, "rsum(30);", 9, "<u85-abort>", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(av), "u85 abort must throw");
    JSValue exc = JS_GetException(ctx);
    JS_FreeValue(ctx, exc);
    JS_SetInterruptHandler(rt, NULL, NULL);

    /* 4) Also verify self-TCO loop polls interrupts and aborts cleanly, and executes
     *    250,000+ tail calls in true O(1) C stack space with and without an interrupt handler */
    {
        const char *tco_long =
            "function tloopCount(n, acc) { return n <= 0 ? acc : tloopCount(n - 1, acc + 1); }\n"
            "tloopCount(250000, 0);";
        JSValue lv1 =
            JS_Eval(ctx, tco_long, strlen(tco_long), "<u85-tco-long1>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(lv1), "u85 tco 250k no-irq eval");
        int32_t lres1 = 0;
        CHECK(JS_ToInt32(ctx, &lres1, lv1) == 0 && lres1 == 250000,
              "u85 tco 250k no-irq == 250000");
        JS_FreeValue(ctx, lv1);

        g_u85_irq_ticks = 0;
        g_u85_irq_abort_at = 0;
        JS_SetInterruptHandler(rt, u85_interrupt_cb, NULL);
        JSValue lv2 =
            JS_Eval(ctx, "tloopCount(250000, 7);", 22, "<u85-tco-long2>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(lv2), "u85 tco 250k with-irq eval");
        int32_t lres2 = 0;
        CHECK(JS_ToInt32(ctx, &lres2, lv2) == 0 && lres2 == 250007,
              "u85 tco 250k with-irq == 250007");
        JS_FreeValue(ctx, lv2);
        CHECK(g_u85_irq_ticks >= 20, "u85 tco 250k polled >= 20 times in O(1) stack");
    }
    g_u85_irq_ticks = 0;
    g_u85_irq_abort_at = 2;
    JS_SetInterruptHandler(rt, u85_interrupt_cb, NULL);
    const char *tco_irq = "function tloop(n) { return tloop(n + 1); } tloop(0);";
    JSValue tv = JS_Eval(ctx, tco_irq, strlen(tco_irq), "<u85-tco-abort>", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(tv), "u85 tco abort must throw");
    exc = JS_GetException(ctx);
    JS_FreeValue(ctx, exc);
    JS_SetInterruptHandler(rt, NULL, NULL);

    /* 5) Gate A-1 regression: >=640B THIN_SELF frame freeing rc==1 string via dec_rc_rax_stub */
    {
        size_t cap = 8192;
        char *big_src = (char *)malloc(cap);
        CHECK(big_src != NULL, "u85 big_src alloc");
        size_t off = (size_t)snprintf(big_src, cap,
                                      "var gThinStr = 'init';\n"
                                      "function bigThinRec(n) {\n"
                                      "  if (!n) {\n"
                                      "    let s = gThinStr;\n"
                                      "    gThinStr = 1;\n"
                                      "    s = 2;\n"
                                      "    return s;\n"
                                      "  }\n"
                                      "  let r = bigThinRec(n - 1);\n");
        for (int bi = 0; bi < 180 && off + 48 < cap; bi++)
            off += (size_t)snprintf(big_src + off, cap - off, "  if (!n) return %d;\n", bi);
        off += (size_t)snprintf(
            big_src + off, cap - off,
            "  return r;\n"
            "}\n"
            "Object.defineProperty(globalThis, 'bigThinRec', { writable: false, configurable: "
            "false });\n"
            "let bigSum = 0;\n"
            "for (let iter = 0; iter < 500; iter++) {\n"
            "  gThinStr = 'dyn_' + iter;\n"
            "  bigSum += bigThinRec(4);\n"
            "}\n"
            "bigSum;\n");
        JSValue bv = JS_Eval(ctx, big_src, off, "<u85-big-thin>", JS_EVAL_TYPE_GLOBAL);
        free(big_src);
        CHECK(!JS_IsException(bv), "u85 bigThinRec eval");
        int32_t bres = 0;
        CHECK(JS_ToInt32(ctx, &bres, bv) == 0, "u85 bigThinRec to_i32");
        JS_FreeValue(ctx, bv);
        CHECK(bres == 1000, "u85 bigThinRec sum == 1000");
    }

    /* 6) Folded direct-call & self-entry guards for super/private-brand & new.target */
    {
        const char *guard_src =
            "class Base { m(k) { return k + 7; } }\n"
            "class Sub extends Base {\n"
            "  #v = 10;\n"
            "  callSuper(k) { return super.m(k); }\n"
            "  getPriv() { return this.#v; }\n"
            "}\n"
            "const sub = new Sub();\n"
            "function callViaFolded(obj, n) {\n"
            "  let s = 0;\n"
            "  for (let i = 0; i < n; i++) s += obj.callSuper(i) + obj.getPriv();\n"
            "  return s;\n"
            "}\n"
            "function CtorSelf(n) {\n"
            "  if (new.target) {\n"
            "    this.v = n <= 0 ? 1 : CtorSelf(n - 1);\n"
            "    return;\n"
            "  }\n"
            "  return n <= 0 ? 1 : CtorSelf(n - 1) + 1;\n"
            "}\n"
            "let csum = 0;\n"
            "for (let i = 0; i < 60; i++) csum += (new CtorSelf(4)).v;\n"
            "[callViaFolded(sub, 60), csum].join(',');\n";
        JSValue gv =
            JS_Eval(ctx, guard_src, strlen(guard_src), "<u85-guards>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(gv), "u85 guards eval");
        const char *gs = JS_ToCString(ctx, gv);
        CHECK(gs != NULL, "u85 guards to cstring");
        int gok = (strcmp(gs, "2790,240") == 0);
        if (!gok)
            fprintf(stderr, "u85 guards mismatch: got '%s'\n", gs);
        JS_FreeCString(ctx, gs);
        JS_FreeValue(ctx, gv);
        CHECK(gok, "u85 guards result match");
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("U85 short recursion, tail TCO & interrupt polling parity: PASS\n");
    return 0;
}

static int test_u86_audit_aab26937_regressions(void)
{
    /* 1) Fresh runtime before mega_cache allocation: P1-3 istr_cache negative-cache
     *    invalidation on 1-hop & 7-hop prototype chains + P2-3b Symbol OP_in cache */
    {
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u86 rt1");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u86 ctx1");
        const char *in_src =
            "const p1 = {};\n"
            "const c1 = Object.create(p1);\n"
            "let chain = {};\n"
            "const pDeep = chain;\n"
            "for (let d = 0; d < 6; d++) chain = Object.create(chain);\n"
            "const cDeep = Object.create(chain);\n"
            "const sym = Symbol('u86s');\n"
            "function hasK(o) { return 'k' in o; }\n"
            "function hasS(o) { return sym in o; }\n"
            "function getK(o) { return o['k']; }\n"
            "let pre = 0;\n"
            "for (let i = 0; i < 60; i++) {\n"
            "  if (hasK(c1)) pre++;\n"
            "  if (hasK(cDeep)) pre++;\n"
            "  if (hasS(c1)) pre++;\n"
            "  if (getK(c1) !== undefined) pre++;\n"
            "  if (getK(cDeep) !== undefined) pre++;\n"
            "}\n"
            "p1.k = 11;\n"
            "pDeep.k = 22;\n"
            "p1[sym] = 33;\n"
            "[pre, hasK(c1), hasK(cDeep), hasS(c1), getK(c1), getK(cDeep)].join(',');\n";
        JSValue iv = JS_Eval(ctx, in_src, strlen(in_src), "<u86-in>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(iv), "u86 in eval");
        const char *is = JS_ToCString(ctx, iv);
        CHECK(is != NULL, "u86 in cstr");
        int iok = (strcmp(is, "0,true,true,true,11,22") == 0);
        if (!iok)
            fprintf(stderr, "u86 in mismatch: got '%s'\n", is);
        JS_FreeCString(ctx, is);
        JS_FreeValue(ctx, iv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        CHECK(iok, "u86 in result match");
    }

    /* 2) P0-1 HOF Tier-1->Tier-2 elide_rest rkind==1 deopt (zero UAF/double-free/leak),
     *    P1-2 arrow (...rest) HOF trailing array arg, P2-1 ctor + elide_args check_ctor,
     *    P2-2 NFE put_loc_check_init recursion, P2-3a elided arguments[oob] identity & zero-alloc */
    {
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u86 rt2");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u86 ctx2");
        const char *src =
            "'use strict';\n"
            "let gFlip = 1;\n"
            "let hofSum = 0;\n"
            "function forwardAll(...rest) {\n"
            "  let x = gFlip + 1;\n"
            "  return (function(a, b, c) { return (a.v | 0) + b + c.length + (typeof x === 'string' ? 10 : 0); })(...rest);\n"
            "}\n"
            "function forwardTail(first, ...rest) {\n"
            "  let x = gFlip + 1;\n"
            "  return (function(idx, arr) { return (first.v | 0) + idx + arr.length + (typeof x === 'string' ? 20 : 0); })(...rest);\n"
            "}\n"
            "const objs = [];\n"
            "for (let i = 0; i < 80; i++) objs.push({ v: i + 1 });\n"
            "objs.forEach(function(el, i, a) {\n"
            "  if (i === 55) gFlip = 's';\n"
            "  hofSum += forwardAll(el, i, a);\n"
            "});\n"
            "gFlip = 1;\n"
            "objs.forEach(function(...rest) {\n"
            "  let x = gFlip + 1;\n"
            "  if (rest[1] === 55) gFlip = 's';\n"
            "  hofSum += (function(a, b, c) { return a.v + b + c.length + (typeof x === 'string' ? 1 : 0); })(...rest);\n"
            "});\n"
            "gFlip = 1;\n"
            "objs.map(function(a, ...rest) {\n"
            "  let x = gFlip + 1;\n"
            "  if (rest[0] === 55) gFlip = 's';\n"
            "  return (function(i, arr) { return a.v + i + arr.length + (typeof x === 'string' ? 2 : 0); })(...rest);\n"
            "}).forEach(v => { hofSum += v; });\n"
            "gFlip = 1;\n"
            "const redRes = objs.reduce(function(acc, ...rest) {\n"
            "  let x = gFlip + 1;\n"
            "  if (rest[1] === 55) gFlip = 's';\n"
            "  return acc + (function(el, i, arr) { return el.v + i + arr.length + (typeof x === 'string' ? 3 : 0); })(...rest);\n"
            "}, 0);\n"
            "const inspectMap = (v, i, arr) => v + i + arr.length;\n"
            "const arrowMap = (...rest) => inspectMap(...rest);\n"
            "let arrowMapSum = 0;\n"
            "for (let k = 0; k < 50; k++) {\n"
            "  const m = [10, 20, 30].map(arrowMap);\n"
            "  arrowMapSum += m[0] + m[1] + m[2];\n"
            "}\n"
            "const inspectRed = (acc, v, i, arr) => acc + v + i + arr.length;\n"
            "const arrowRed = (...rest) => inspectRed(...rest);\n"
            "let arrowRedSum = 0;\n"
            "for (let k = 0; k < 50; k++) arrowRedSum += [10, 20, 30].reduce(arrowRed, 0);\n"
            "class ArgsCtor {\n"
            "  constructor() { this.total = arguments.length + (arguments[0] | 0); }\n"
            "}\n"
            "let ctorSum = 0, ctorThrew = 0;\n"
            "for (let k = 0; k < 50; k++) ctorSum += (new ArgsCtor(k)).total;\n"
            "try { ArgsCtor(1); } catch (e) { if (e instanceof TypeError) ctorThrew = 1; }\n"
            "const nfeFact = function self(n) {\n"
            "  return n <= 1 ? 1 : (n + self(n - 1)) | 0;\n"
            "};\n"
            "let nfeSum = 0;\n"
            "for (let k = 0; k < 50; k++) nfeSum += nfeFact(20);\n"
            "function pickOob(a) {\n"
            "  return (arguments[0] | 0) + (arguments[5] === undefined ? 10 : 0);\n"
            "}\n"
            "let oobPre = 0;\n"
            "for (let k = 0; k < 50; k++) oobPre += pickOob(k);\n"
            "Object.defineProperty(Object.prototype, 5, { get() { return this; }, configurable: true });\n"
            "function sameThis() { return arguments[5] === arguments[5]; }\n"
            "let sameOk = 1;\n"
            "for (let k = 0; k < 50; k++) if (!sameThis(1, 2)) sameOk = 0;\n"
            "delete Object.prototype[5];\n"
            "[hofSum > 0, redRes > 0, arrowMapSum, arrowRedSum, ctorSum, ctorThrew, nfeSum, oobPre, sameOk].join(',');\n";
        JSValue v = JS_Eval(ctx, src, strlen(src), "<u86-main>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v), "u86 main eval");
        const char *s = JS_ToCString(ctx, v);
        CHECK(s != NULL, "u86 main cstr");
        int ok = (strcmp(s, "true,true,3600,3600,1275,1,10500,1725,1") == 0);
        if (!ok)
            fprintf(stderr, "u86 main mismatch: got '%s'\n", s);
        JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, v);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        CHECK(ok, "u86 main result match");
    }

    printf("U86 aab26937 audit P0/P1/P2/P3 regressions: PASS\n");
    return 0;
}

/* U87: Parity regression tests for HOF elide_rest Tier-2 deopt safety, arrow ...rest HOF trailing
 * array preservation, istr_cache negative prototype-chain invalidation (cold mega_cache & 8-hop
 * chain), Symbol in-cache population, elide_args prototype-getter `this` identity, non-loop
 * arguments apply forwarding, and guarded toFixed/toPrecision/toExponential + string sort/concat. */
static int test_u87_dual_arch_audit_parity(void)
{
    static const char *src =
        "(function () {\n"
        "  'use strict';\n"
        "  const out = [];\n"
        "\n"
        "  /* 1) P1-2: Fresh runtime (no prior mega_cache) + 8-level prototype chain */\n"
        "  const p0 = {};\n"
        "  let cur = p0;\n"
        "  for (let i = 0; i < 8; i++) cur = Object.create(cur);\n"
        "  const deepChild = Object.create(cur);\n"
        "  const shallowProto = {};\n"
        "  const shallowChild = Object.create(shallowProto);\n"
        "  function probeIn(o, k) { return k in o; }\n"
        "  function probeGet(o, k) { return o[k]; }\n"
        "  let preIn = 0, preGet = 0;\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    if (probeIn(shallowChild, 'lateKey')) preIn++;\n"
        "    if (probeIn(deepChild, 'deepLate')) preIn++;\n"
        "    if (probeGet(shallowChild, 'lateVal') !== undefined) preGet++;\n"
        "    if (probeGet(deepChild, 'deepVal') !== undefined) preGet++;\n"
        "  }\n"
        "  shallowProto.lateKey = 1;\n"
        "  shallowProto.lateVal = 11;\n"
        "  p0.deepLate = 2;\n"
        "  p0.deepVal = 22;\n"
        "  const postRes = [probeIn(shallowChild, 'lateKey'), probeIn(deepChild, 'deepLate'),\n"
        "                   probeGet(shallowChild, 'lateVal'), probeGet(deepChild, 'deepVal')].join(',');\n"
        "  out.push(preIn + ',' + preGet + ',' + postRes);\n"
        "\n"
        "  /* 2) P2-3: Symbol in-cache populated directly by OP_in (before any obj[sym]) */\n"
        "  const symA = Symbol('u86A');\n"
        "  const symB = Symbol.for('u86B');\n"
        "  const symObj = { [symA]: 1 };\n"
        "  let symCnt = 0;\n"
        "  for (let i = 0; i < 100; i++) {\n"
        "    if (probeIn(symObj, symA)) symCnt += 1;\n"
        "    if (probeIn(symObj, symB)) symCnt += 1000;\n"
        "  }\n"
        "  symObj[symB] = 2;\n"
        "  out.push(symCnt + ',' + probeIn(symObj, symB));\n"
        "\n"
        "  /* 3) P0-1: HOF resident frame with elide_rest upgrading to Tier-2 and deopting */\n"
        "  function hofDeoptSink(x, idx, arr) { return (x.v | 0) + idx + arr.length; }\n"
        "  function hofRestCb(el, ...rest) {\n"
        "    const y = el.v + 1;\n"
        "    return y ? hofDeoptSink(el, ...rest) : 0;\n"
        "  }\n"
        "  const objs = [];\n"
        "  for (let i = 0; i < 120; i++) objs.push({ v: i });\n"
        "  objs[110] = { v: 'trigger_deopt' };\n"
        "  let hofSum = 0;\n"
        "  objs.forEach(function (el, ...rest) { hofSum += hofRestCb(el, ...rest) | 0; });\n"
        "  const mapped = objs.slice(0, 60).map(hofRestCb);\n"
        "  out.push(hofSum + ',' + mapped[59]);\n"
        "\n"
        "  /* 4) P1-1: Arrow ...rest callback in HOF must receive trailing array argument */\n"
        "  function inspectArgs(a, b, c, d) {\n"
        "    return (Array.isArray(c) ? c.length : -1) + (Array.isArray(d) ? d.length * 100 : 0);\n"
        "  }\n"
        "  const arrowMap = (...rest) => inspectArgs(...rest);\n"
        "  const arrowRed = (...rest) => {\n"
        "    const tail = inspectArgs(...rest);\n"
        "    return rest[0] + rest[1] + tail;\n"
        "  };\n"
        "  const a3 = [10, 20, 30];\n"
        "  let arrowRes = 0;\n"
        "  for (let i = 0; i < 60; i++) {\n"
        "    const m = a3.map(arrowMap);\n"
        "    arrowRes += m[0] + m[1] + m[2];\n"
        "    arrowRes += a3.reduce(arrowRed, 0);\n"
        "  }\n"
        "  out.push(String(arrowRes));\n"
        "\n"
        "  /* 5) P1-4 + P2-3: Non-loop arguments apply + elide_args prototype getter `this` identity */\n"
        "  function add3(a, b, c) { return a + b * 2 + c * 3; }\n"
        "  function fwdApply() { return add3.apply(null, arguments); }\n"
        "  let fwdSum = 0;\n"
        "  for (let i = 0; i < 120; i++) fwdSum += fwdApply(1, 2, i);\n"
        "  function checkOobIdentity(a) { return arguments[5] === arguments[5]; }\n"
        "  function checkOobUndef(a) { return arguments[9]; }\n"
        "  let oobUndefOk = true;\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    if (checkOobUndef(i) !== undefined) oobUndefOk = false;\n"
        "  }\n"
        "  let idOk = true;\n"
        "  Object.defineProperty(Object.prototype, 5, {\n"
        "    get() { return this; },\n"
        "    configurable: true,\n"
        "  });\n"
        "  try {\n"
        "    for (let i = 0; i < 80; i++) {\n"
        "      if (!checkOobIdentity(i)) idOk = false;\n"
        "    }\n"
        "  } finally {\n"
        "    delete Object.prototype[5];\n"
        "  }\n"
        "  out.push(fwdSum + ',' + oobUndefOk + ',' + idOk);\n"
        "\n"
        "  /* 6) P2-5: toFixed/toPrecision/toExponential + default 8-bit string sort + concat */\n"
        "  const fRes = [(123.456).toFixed(2), (-0.005).toFixed(2), (1.005).toFixed(2),\n"
        "                (0.00001234).toPrecision(3), (12345.6).toExponential(4)].join('/');\n"
        "  const asc = [], desc = [], rnd = [];\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    const s = 'k' + String(100 + i);\n"
        "    asc.push(s);\n"
        "    desc.push('k' + String(179 - i));\n"
        "    rnd.push('p' + String(((i * 37) % 80) + 100));\n"
        "  }\n"
        "  asc.sort(); desc.sort(); rnd.sort();\n"
        "  const cat = 'a'.concat('b', 'cd', 'efghijklm') + 'z'.concat('\\u03b1');\n"
        "  out.push(fRes + ',' + asc[0] + ':' + desc[79] + ':' + rnd[0] + ':' + rnd[79] + ',' + cat);\n"
        "\n"
        "  /* 7) P1-2: 1-hop prototype hit -> delete + redefine as getter must invalidate mega_cache */\n"
        "  const h1Proto = { pval: 101 };\n"
        "  const h1Child = Object.create(h1Proto);\n"
        "  function readProtoKey(o, k) { return o[k]; }\n"
        "  let h1Sum = 0;\n"
        "  for (let i = 0; i < 60; i++) h1Sum += readProtoKey(h1Child, 'pval');\n"
        "  delete h1Proto.pval;\n"
        "  const h1AfterDel = readProtoKey(h1Child, 'pval');\n"
        "  let h1GetterCnt = 0;\n"
        "  Object.defineProperty(h1Proto, 'pval', {\n"
        "    get() { h1GetterCnt++; return 777; },\n"
        "    configurable: true,\n"
        "  });\n"
        "  const h1AfterGet = readProtoKey(h1Child, 'pval');\n"
        "  out.push(h1Sum + ',' + h1AfterDel + ',' + h1AfterGet + ',' + h1GetterCnt);\n"
        "\n"
        "  /* 8) P1-3: Large (>6KB) looped function promoted through Tier-2 */\n"
        "  const bigLines = ['let acc = 0; for (let i = 0; i < n; i++) {'];\n"
        "  for (let j = 0; j < 580; j++) {\n"
        "    bigLines.push('acc = (acc + ((i ^ ' + j + ') & 7)) | 0;');\n"
        "  }\n"
        "  bigLines.push('} return acc;');\n"
        "  const bigLoopFn = new Function('n', bigLines.join('\\n'));\n"
        "  let bigLoopSum = 0;\n"
        "  for (let i = 0; i < 80; i++) bigLoopSum = (bigLoopSum + bigLoopFn(16)) | 0;\n"
        "  out.push(String(bigLoopSum));\n"
        "\n"
        "  return out.join('|');\n"
        "})();\n";

    char ref_buf[512];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32];
        int had_prev = 0;
        if (prev_jit) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
            if (had_prev)
                setenv("QJS_BASELINE_JIT", saved_jit, 1);
            else
                unsetenv("QJS_BASELINE_JIT");
        }
        CHECK(rt != NULL, "u87 rt");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u87 ctx");
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u87>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U87 mismatch: jit='%s' != tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }

    /* P1-1: Under JS_SetMemoryLimit (mega_cache_fill early-return), negative istr_cache must NOT
     * populate unprotected (oproto|1) or un-MEGA_CACHED shapes for string or Symbol lookups. */
    {
        static const char *lim_src =
            "(function () {\n"
            "  'use strict';\n"
            "  const empty = {};\n"
            "  const shaped = { a: 1 };\n"
            "  const sym = Symbol('u87_lim');\n"
            "  function getK(o, k) { return o[k]; }\n"
            "  let pre = 0;\n"
            "  for (let i = 0; i < 80; i++) {\n"
            "    if (getK(empty, '__u87_lim_str') !== undefined) pre++;\n"
            "    if (getK(shaped, '__u87_lim_str') !== undefined) pre++;\n"
            "    if (getK(empty, sym) !== undefined) pre++;\n"
            "    if (getK(shaped, sym) !== undefined) pre++;\n"
            "  }\n"
            "  Object.prototype.__u87_lim_str = 42;\n"
            "  Object.prototype[sym] = 99;\n"
            "  let r = '';\n"
            "  try {\n"
            "    r = [pre, getK(empty, '__u87_lim_str'), getK(shaped, '__u87_lim_str'),\n"
            "         getK(empty, sym), getK(shaped, sym)].join(',');\n"
            "  } finally {\n"
            "    delete Object.prototype.__u87_lim_str;\n"
            "    delete Object.prototype[sym];\n"
            "  }\n"
            "  return r;\n"
            "})();\n";
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u87 memlimit rt");
        JS_SetMemoryLimit(rt, 64u * 1024u * 1024u);
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u87 memlimit ctx");
        JSValue lv = JS_Eval(ctx, lim_src, strlen(lim_src), "<u87-lim>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(lv), "u87 memlimit eval");
        const char *ls = JS_ToCString(ctx, lv);
        CHECK(ls != NULL, "u87 memlimit cstr");
        int lok = (strcmp(ls, "0,42,42,99,99") == 0);
        if (!lok)
            fprintf(stderr, "U87 memlimit negative istr_cache mismatch: got '%s'\n", ls);
        JS_FreeCString(ctx, ls);
        JS_FreeValue(ctx, lv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        CHECK(lok, "u87 memlimit negative istr_cache invalidation");
    }

    /* Regression parity for Cut J under compiled wrapper, G6-4b loc/arg string append
     * (including alias preservation & self-concat), array for..in + string index lookup,
     * and fast/sparse/read-only array.length shrinking. */
    {
        static const char *perf_parity_src =
            "(function () {\n"
            "  var out = [];\n"
            "  /* 1) Cut J wrapper (function() { this.initialize.apply(this, arguments); }) */\n"
            "  var Cls = function () { this.initialize.apply(this, arguments); };\n"
            "  Cls.prototype = { initialize: function (a, b, c) { this.x = a + b; this.y = c; } };\n"
            "  var csum = 0;\n"
            "  for (var i = 0; i < 120; i++) {\n"
            "    var o = new Cls(i, 2, 3);\n"
            "    csum += o.x + o.y;\n"
            "  }\n"
            "  out.push(csum);\n"
            "  /* 2) G6-4b loc += str, arg += str, alias preservation, self-concat, UTF-16 */\n"
            "  function buildLoc(n) {\n"
            "    var r = '', snap = '';\n"
            "    for (var j = 0; j < n; j++) {\n"
            "      r += 'ab';\n"
            "      if (j === 10) snap = r;\n"
            "    }\n"
            "    return r.length + ',' + snap.length + ',' + (snap === 'ab'.repeat(11));\n"
            "  }\n"
            "  function buildArg(n, r) {\n"
            "    r = '';\n"
            "    for (var j = 0; j < n; j++) r += 'x';\n"
            "    return r.length + ',' + r[0] + r[n - 1];\n"
            "  }\n"
            "  function buildSelf() {\n"
            "    var r = 'z';\n"
            "    for (var j = 0; j < 6; j++) r += r;\n"
            "    return r.length;\n"
            "  }\n"
            "  function buildUtf16(n) {\n"
            "    var r = '', snap = '';\n"
            "    for (var j = 0; j < n; j++) {\n"
            "      r += '\\u0100';\n"
            "      if (j === 10) snap = r;\n"
            "    }\n"
            "    return r.length + ',' + r.charCodeAt(n - 1) + ',' + (snap.length === 11);\n"
            "  }\n"
            "  function inlineAddHelper(a, b) { return a + b; }\n"
            "  function inlineAddCaller(s) {\n"
            "    var snap = s;\n"
            "    for (var j = 0; j < 40; j++) s = inlineAddHelper(s, 'k');\n"
            "    return s.length + ',' + snap;\n"
            "  }\n"
            "  out.push(buildLoc(80), buildArg(90, ''), buildSelf(), buildUtf16(70),\n"
            "           inlineAddCaller('p'));\n"
            "  /* 3) array & arguments for..in + numeric string index lookup (incl. '01' / OOB) */\n"
            "  var arr = [];\n"
            "  for (var i = 0; i < 110; i++) arr[i] = i + 1;\n"
            "  function sumForIn(a) {\n"
            "    var s = 0;\n"
            "    for (var k in a) s += a[k];\n"
            "    return s;\n"
            "  }\n"
            "  function sumArgsForIn() {\n"
            "    var s = 0;\n"
            "    for (var k in arguments) s += arguments[k];\n"
            "    return s + ',' + String(arguments['01']) + ',' + String(arguments['99']);\n"
            "  }\n"
            "  var fis = 0, afis = '';\n"
            "  for (var i = 0; i < 30; i++) {\n"
            "    fis = sumForIn(arr);\n"
            "    afis = sumArgsForIn(1, 2, 3, 4, 5, 6, 7, 8);\n"
            "  }\n"
            "  out.push(fis, afis, String(arr['01']), String(arr['110']), String(arr['0']));\n"
            "  /* 4) array.length shrink: dense, objects (GC ref), sparse, non-configurable, read-only */\n"
            "  function shrinkDense(a) {\n"
            "    for (var k = a.length - 1; k >= 0; k--) a.length = k;\n"
            "    return a.length;\n"
            "  }\n"
            "  var d1 = []; for (var i = 0; i < 64; i++) d1[i] = { v: i };\n"
            "  var s1 = []; for (var i = 0; i < 64; i++) if (i !== 3) s1[i] = i;\n"
            "  var r1 = shrinkDense(d1);\n"
            "  d1.length = 32;\n"
            "  var r2 = shrinkDense(d1);\n"
            "  var r3 = shrinkDense(s1);\n"
            "  s1.length = 32;\n"
            "  var r4 = shrinkDense(s1);\n"
            "  var nc = [1, 2, 3];\n"
            "  Object.defineProperty(nc, 1, { value: 20, configurable: false });\n"
            "  nc.length = 0;\n"
            "  var ro = [1, 2];\n"
            "  Object.defineProperty(ro, 'length', { writable: false });\n"
            "  var roErr = 0;\n"
            "  try { (function () { 'use strict'; ro.length = 0; })(); } catch (e) { roErr = 1; }\n"
            "  out.push(r1, r2, r3, r4, nc.length, nc[1], ro.length, roErr);\n"
            "  return out.join('|');\n"
            "})();\n";
        char p_ref[256];
        p_ref[0] = '\0';
        for (int mode = 0; mode < 2; mode++) {
            const char *prev_jit = getenv("QJS_BASELINE_JIT");
            char saved_jit[32];
            int had_prev = 0;
            if (prev_jit) {
                snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
                had_prev = 1;
            }
            if (mode == 0)
                setenv("QJS_BASELINE_JIT", "0", 1);
            JSRuntime *rt = JS_NewRuntime();
            if (mode == 0) {
                if (had_prev)
                    setenv("QJS_BASELINE_JIT", saved_jit, 1);
                else
                    unsetenv("QJS_BASELINE_JIT");
            }
            CHECK(rt != NULL, "u87 perf parity rt");
            JSContext *ctx = JS_NewContext(rt);
            CHECK(ctx != NULL, "u87 perf parity ctx");
            JSValue rv = JS_Eval(ctx, perf_parity_src, strlen(perf_parity_src), "<u87-perf>",
                                 JS_EVAL_TYPE_GLOBAL);
            int bad = 0;
            if (JS_IsException(rv)) {
                bad = 1;
            } else {
                const char *cs = JS_ToCString(ctx, rv);
                if (!cs) {
                    bad = 1;
                } else if (mode == 0) {
                    snprintf(p_ref, sizeof(p_ref), "%s", cs);
                } else if (strcmp(cs, p_ref) != 0) {
                    fprintf(stderr, "U87 perf parity mismatch: jit='%s' != tier0='%s'\n", cs,
                            p_ref);
                    bad = 1;
                }
                if (cs)
                    JS_FreeCString(ctx, cs);
            }
            JS_FreeValue(ctx, rv);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            CHECK(!bad, "u87 perf parity");
        }
    }

    printf(
        "U87 HOF elide_rest/arrow, istr_cache proto/Symbol/memlimit, elide_args & dtoa/sort parity: PASS\n");
    return 0;
}

static int test_u88_mega_1hop_proto_invalidation(void)
{
    static const char *src = "(function () {\n"
                             "  var proto = { v: 11 };\n"
                             "  var objs = [\n"
                             "    { __proto__: proto, a: 1 },\n"
                             "    { __proto__: proto, b: 2 },\n"
                             "    { __proto__: proto, c: 3 },\n"
                             "    { __proto__: proto, d: 4 },\n"
                             "    { __proto__: proto, e: 5 },\n"
                             "    { __proto__: proto, f: 6 }\n"
                             "  ];\n"
                             "  function readV(o) { return o.v; }\n"
                             "  var s1 = 0;\n"
                             "  for (var i = 0; i < 60; i++) s1 += readV(objs[i % objs.length]);\n"
                             "  delete proto.v;\n"
                             "  var s2 = String(readV(objs[0])) + ',' + String(readV(objs[3]));\n"
                             "  var gcalls = 0;\n"
                             "  Object.defineProperty(proto, 'v', {\n"
                             "    configurable: true,\n"
                             "    get: function () { gcalls++; return 77; }\n"
                             "  });\n"
                             "  var s3 = readV(objs[1]) + readV(objs[4]);\n"
                             "  return s1 + '|' + s2 + '|' + s3 + '|' + gcalls;\n"
                             "})();";
    char ref_buf[128];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32];
        int had_prev = 0;
        if (prev_jit) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
            if (had_prev)
                setenv("QJS_BASELINE_JIT", saved_jit, 1);
            else
                unsetenv("QJS_BASELINE_JIT");
        }
        CHECK(rt != NULL, "u88 rt");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u88 ctx");
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u88>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U88 mismatch: jit='%s' != tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    printf("U88 1-hop mega_cache prototype invalidation & getter parity: PASS\n");
    return 0;
}

/* U89: Comprehensive parity & edge-case tests for general-purpose TJIT optimizations:
 *  - string_build1 (OP_add_loc) & string_build2 (OP_put_arg) in-place + alias/UTF-16/reentrancy
 *  - PIN_I32 integral Float64 preload with -0.0 / NaN / Infinity / >INT32_MAX guards
 *  - float_arith 2-pass F64 inference & pre-loop copy propagation
 *  - OP_get_loc0_loc1 LICM-3 prop_write & array grow/read/write/append/sparse-deopt
 *  - BigInt 64/128/256-bit fused mul-add & in-place alias/overflow/underflow/sign edges
 *  - Array.length shrink/grow (dense refcounted, self-cycle, sparse tombstones, non-writable, RangeError)
 *  - OP_SPECIAL_OBJECT_NULL_PROTO, OP_for_in_next (dense/sparse/proto), num+'' & Number.prototype.to* */
static int test_u89_tjit_hotloop_opt_parity(void)
{
    static const char *src =
        "(function(){\n"
        "  var out = [];\n"
        "  // 1. OP_add_loc & OP_put_arg string append + alias safety + UTF-16 + valueOf reentrancy\n"
        "  function sb1(n) {\n"
        "    var r = '', s = '';\n"
        "    for (var i = 0; i < n; i++) {\n"
        "      if (i === 5) s = r;\n"
        "      r += 'x';\n"
        "    }\n"
        "    return r.length + ':' + s.length + ':' + s;\n"
        "  }\n"
        "  function sb2(n, r) {\n"
        "    r = '';\n"
        "    var snap = '';\n"
        "    for (var i = 0; i < n; i++) {\n"
        "      if (i === 4) snap = r;\n"
        "      r += 'y';\n"
        "    }\n"
        "    return r.length + ':' + snap.length + ':' + snap;\n"
        "  }\n"
        "  function sb_wide_reent() {\n"
        "    var w = '\\u03b1';\n"
        "    for (var i = 0; i < 40; i++) w += '\\u03b2';\n"
        "    var t = 'a';\n"
        "    t += { toString: function() { return t + '!'; } };\n"
        "    return w.length + ':' + w.charCodeAt(0) + ':' + w.charCodeAt(40) + ':' + t;\n"
        "  }\n"
        "  for (var k = 0; k < 40; k++) { sb1(30); sb2(30); sb_wide_reent(); }\n"
        "  out.push(sb1(50), sb2(50), sb_wide_reent());\n"
        "\n"
        "  // 2. Integral Float64 PIN_I32 + -0.0 / NaN / Infinity / fractional / overflow guards\n"
        "  function f64_lim(n, z) {\n"
        "    var s = 0;\n"
        "    for (var i = 0; i < n; i++) s += 1;\n"
        "    var negz = (1 / z) === -Infinity;\n"
        "    return s + ':' + negz;\n"
        "  }\n"
        "  for (var k = 0; k < 40; k++) f64_lim(10 * 2.5, 0);\n"
        "  out.push(f64_lim(10 * 2.5, 0), f64_lim(10 * 2.5, -0.0), f64_lim(3.5, 0), f64_lim(NaN, 0));\n"
        "  function neg_zero_loop(x, n) {\n"
        "    var r = x;\n"
        "    for (var i = 0; i < n; i++) { if (i === 999999) r = 1; }\n"
        "    return (1 / r) === -Infinity;\n"
        "  }\n"
        "  for (var k = 0; k < 40; k++) neg_zero_loop(0, 10);\n"
        "  out.push(neg_zero_loop(-0.0, 10), neg_zero_loop(0.0, 10));\n"
        "\n"
        "  // 3. float_arith (pre-loop copy + 2-pass F64 inference)\n"
        "  function farith(n) {\n"
        "    var a0 = 0.1, incr = 1.1, sum = 0, a = a0;\n"
        "    for (var i = 0; i < n; i++) { sum += a * a; a += incr; }\n"
        "    return Math.round(sum * 100);\n"
        "  }\n"
        "  for (var k = 0; k < 40; k++) farith(50);\n"
        "  out.push(farith(100));\n"
        "\n"
        "  // 4. OP_get_loc0_loc1 prop_write + array grow/read/write/append/sparse\n"
        "  function pw_loc01(n) {\n"
        "    var obj = { a: 1, b: 2, c: 3, d: 4 }, j;\n"
        "    for (j = 0; j < n; j++) { obj.a = j; obj.b = j; obj.c = j; obj.d = j; }\n"
        "    return obj.a + obj.b + obj.c + obj.d;\n"
        "  }\n"
        "  function arr_rw(n, sparse_idx) {\n"
        "    var tab = [], i, j, sum = 0;\n"
        "    for (i = 0; i < 20; i++) tab[i] = i;\n"
        "    if (sparse_idx > 0) tab[sparse_idx] = 77;\n"
        "    for (j = 0; j < n; j++) {\n"
        "      tab[0] = j; tab[1] = j + 1; sum += tab[0] + tab[1] + tab[19];\n"
        "    }\n"
        "    return sum + ':' + tab.length;\n"
        "  }\n"
        "  for (var k = 0; k < 40; k++) { pw_loc01(100); arr_rw(50, 0); }\n"
        "  out.push(pw_loc01(250 * 2.0), arr_rw(100, 0), arr_rw(10, 5000));\n"
        "\n"
        "  // 5. BigInt 64/128/256-bit fused mul-add, alias safety, overflow/underflow/sign\n"
        "  function bi_loop(bits, n) {\n"
        "    var sum = 0n, a = 1n << BigInt(Math.floor((bits - 10) * 0.5)), incr = 1n, snap = 0n;\n"
        "    for (var i = 0; i < n; i++) {\n"
        "      if (i === 25) snap = sum;\n"
        "      sum += a * a;\n"
        "      a += incr;\n"
        "    }\n"
        "    return sum.toString(16) + ':' + snap.toString(16);\n"
        "  }\n"
        "  function bi_edges() {\n"
        "    var acc = (1n << 62n) - 10n;\n"
        "    var x = 100000n, y = 100000n;\n"
        "    for (var i = 0; i < 40; i++) {\n"
        "      acc += x * y; // crosses 2-limb -> 3-limb boundary\n"
        "      x += 1n;\n"
        "    }\n"
        "    var neg = -1000000000000n;\n"
        "    var p = 1000000n;\n"
        "    for (var i = 0; i < 40; i++) neg += p * p; // crosses back into ShortBigInt/positive\n"
        "    var s = 10n;\n"
        "    for (var i = 0; i < 40; i++) s += 3n * 4n; // stays ShortBigInt\n"
        "    var s2 = (1n << 30n) - 5n;\n"
        "    for (var i = 0; i < 40; i++) s2 += 1n; // ShortBigInt -> 2-limb overflow\n"
        "    return acc.toString() + '|' + neg.toString() + '|' + s.toString() + '|' + s2.toString();\n"
        "  }\n"
        "  for (var k = 0; k < 30; k++) { bi_loop(64, 50); bi_loop(256, 40); bi_edges(); }\n"
        "  out.push(bi_loop(64, 80), bi_loop(256, 60), bi_edges());\n"
        "\n"
        "  // 6. Array.length shrink/grow: dense, refcounted, self-cycle, sparse tombstones, readonly, RangeError\n"
        "  function arr_len_ops() {\n"
        "    var a = [];\n"
        "    for (var i = 0; i < 60; i++) a[i] = { v: i };\n"
        "    a[0] = a; // self-cycle\n"
        "    for (var i = 59; i >= 0; i--) a.length = i;\n"
        "    for (var i = 59; i >= 0; i--) a.length = i; // count==0 grow/shrink\n"
        "    var sp = [];\n"
        "    for (var i = 0; i < 50; i++) if (i !== 3) sp[i] = i;\n"
        "    for (var j = 0; j < 5; j++) for (var i = 49; i >= 0; i--) sp.length = i;\n"
        "    var ro = [1, 2, 3];\n"
        "    Object.defineProperty(ro, 'length', { writable: false });\n"
        "    var ro_threw = false;\n"
        "    try { (function() { 'use strict'; ro.length = 1; })(); } catch (e) { ro_threw = (e instanceof TypeError); }\n"
        "    var neg_threw = false;\n"
        "    try { a.length = -1; } catch (e) { neg_threw = (e instanceof RangeError); }\n"
        "    return a.length + ':' + sp.length + ':' + ro.length + ':' + ro_threw + ':' + neg_threw;\n"
        "  }\n"
        "  for (var k = 0; k < 30; k++) arr_len_ops();\n"
        "  out.push(arr_len_ops());\n"
        "\n"
        "  // 7. null-proto object, for..in (dense/sparse/proto), num+'' & Number.prototype.to*\n"
        "  function misc_fast(n) {\n"
        "    var last = null;\n"
        "    for (var i = 0; i < n; i++) last = { __proto__: null };\n"
        "    var ok_null = (Object.getPrototypeOf(last) === null && last.toString === undefined);\n"
        "    var arr = [];\n"
        "    for (var i = 0; i < 20; i++) arr[i] = i * 2;\n"
        "    var fsum = 0;\n"
        "    for (var k in arr) fsum += arr[k];\n"
        "    var obj = { a: 1, b: 2, c: 3 };\n"
        "    var keys = '';\n"
        "    for (var k in obj) keys += k;\n"
        "    var ns = (42 + '') + '|' + ('' + (-0.0)) + '|' + (3.25 + '') + '|' + ('' + NaN) + '|';\n"
        "    ns += (1.2345).toFixed(2) + '|' + (1234.5).toExponential(2) + '|' + (123.45).toPrecision(4);\n"
        "    ns += '|' + (123.456).toExponential() + '|' + (123.456).toExponential(undefined);\n"
        "    ns += '|' + (123.456).toFixed() + '|' + (123.456).toPrecision();\n"
        "    ns += '|' + (1.5).toFixed(0) + '|' + (1.5).toExponential(0);\n"
        "    ns += '|' + (1.5).toFixed({ valueOf: function() { return 2; } });\n"
        "    var rng = false, rng_stk = false;\n"
        "    try { (1.5).toFixed(200); } catch (e) {\n"
        "      rng = (e instanceof RangeError);\n"
        "      rng_stk = (String(e.stack).indexOf('toFixed') >= 0);\n"
        "    }\n"
        "    return ok_null + ':' + fsum + ':' + keys + ':' + ns + ':' + rng + ':' + rng_stk;\n"
        "  }\n"
        "  for (var k = 0; k < 40; k++) misc_fast(20);\n"
        "  out.push(misc_fast(50));\n"
        "\n"
        "  // 8. Unpublished child frame Error.stack parity on -, /, %, < slow paths & valueOf reentrancy\n"
        "  function childSub(a, b) { return a - b; }\n"
        "  function childDiv(a, b) { return a / b; }\n"
        "  function childMod(a, b) { return a % b; }\n"
        "  function childRel(a, b) { return a < b; }\n"
        "  for (var k = 0; k < 40; k++) {\n"
        "    childSub(5, 2); childDiv(6, 2); childMod(7, 3); childRel(1, 2);\n"
        "  }\n"
        "  var s_sub = false, s_div = false, s_mod = false, s_rel = false, s_vo = false;\n"
        "  try { childSub(1n, 1); } catch (e) { s_sub = String(e.stack).indexOf('childSub') >= 0; }\n"
        "  try { childDiv(1n, 1); } catch (e) { s_div = String(e.stack).indexOf('childDiv') >= 0; }\n"
        "  try { childMod(1n, 1); } catch (e) { s_mod = String(e.stack).indexOf('childMod') >= 0; }\n"
        "  try { childRel(Symbol(), 1); } catch (e) { s_rel = String(e.stack).indexOf('childRel') >= 0; }\n"
        "  var vo_stk = '';\n"
        "  var vo_obj = { valueOf: function() { vo_stk = String(new Error().stack); return 10; } };\n"
        "  childSub(vo_obj, 3);\n"
        "  s_vo = vo_stk.indexOf('childSub') >= 0;\n"
        "  out.push(s_sub + ':' + s_div + ':' + s_mod + ':' + s_rel + ':' + s_vo);\n"
        "\n"
        "  // 9. Direct ctor & Class.create() wrapper initialize() Tier-2 upgrade trampolines\n"
        "  function NonBpCtor(a, b) {\n"
        "    this.x = (a & 1) ? (a + b) : (a - b);\n"
        "    this.y = a * 2 + b;\n"
        "  }\n"
        "  var WrapCls = function() { this.initialize.apply(this, arguments); };\n"
        "  WrapCls.prototype = {\n"
        "    initialize: function(a, b) {\n"
        "      this.x = (a & 1) ? (a + b) : (a - b);\n"
        "      this.y = a * 2 + b;\n"
        "    }\n"
        "  };\n"
        "  function driveCtors(n) {\n"
        "    var acc = 0;\n"
        "    for (var i = 0; i < n; i++) {\n"
        "      var c1 = new NonBpCtor(i, 3);\n"
        "      var c2 = new WrapCls(i, 5);\n"
        "      acc += c1.x + c1.y + c2.x + c2.y;\n"
        "    }\n"
        "    return acc;\n"
        "  }\n"
        "  var ctot = 0;\n"
        "  for (var k = 0; k < 25; k++) ctot += driveCtors(100);\n"
        "  out.push(ctot);\n"
        "\n"
        "  // 10. Self-reference overwrite WeakRef parity (top-level & inlined put_array_el / put_field) + tiny null-proto factory\n"
        "  var wr_top, wr_reg, wr_ino, wr_ina;\n"
        "  function mkSelfArrTop() { var a = [null]; wr_top = new WeakRef(a); a[0] = a; return a; }\n"
        "  function stepArrTop() { mkSelfArrTop()[0] = 0; }\n"
        "  function mkSelfArrReg() { var a = [null]; wr_reg = new WeakRef(a); a[0] = a; return a; }\n"
        "  function getValZero() { return 0; }\n"
        "  function stepArrReg() { mkSelfArrReg()[getValZero()] = getValZero(); }\n"
        "  function mkSelfObjIn() { var o = { self: null }; wr_ino = new WeakRef(o); o.self = o; return o; }\n"
        "  function clrObjIn(o) { o.self = null; }\n"
        "  function stepObjIn() { clrObjIn(mkSelfObjIn()); }\n"
        "  function mkSelfArrIn() { var a = [null]; wr_ina = new WeakRef(a); a[0] = a; return a; }\n"
        "  function clrArrIn(a) { a[0] = 0; }\n"
        "  function stepArrIn() { clrArrIn(mkSelfArrIn()); }\n"
        "  function mkNullProto() { return { __proto__: null }; }\n"
        "  var np_ok = true;\n"
        "  for (var k = 0; k < 150; k++) {\n"
        "    stepArrTop(); stepArrReg(); stepObjIn(); stepArrIn();\n"
        "    var np = mkNullProto();\n"
        "    if (Object.getPrototypeOf(np) !== null) np_ok = false;\n"
        "  }\n"
        "  out.push(typeof wr_top.deref() + ':' + typeof wr_reg.deref() + ':' + typeof wr_ino.deref() + ':' + typeof wr_ina.deref() + ':' + np_ok);\n"
        "  return out.join(' ## ');\n"
        "})();\n";

    char ref_buf[2048];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        char saved_jit[32];
        int had_prev = 0;
        const char *prev = getenv("QJS_BASELINE_JIT");
        if (prev) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
            if (had_prev)
                setenv("QJS_BASELINE_JIT", saved_jit, 1);
            else
                unsetenv("QJS_BASELINE_JIT");
        }
        CHECK(rt != NULL, "u89 rt");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u89 ctx");
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u89>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U89 mismatch:\n  jit  ='%s'\n  tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    printf("U89 TJIT hotloop opt parity (str/f64-pin/loc01/arr/bigint/len/for-in/num-str): PASS\n");
    return 0;
}

static int32_t u90_sig_ctr = 0;

static JSValue u90_c_sig(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewInt32(ctx, ++u90_sig_ctr);
}

static JSValue u90_c_dom(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int sum = JS_IsObject(this_val) ? 10 : 0;
    for (int i = 0; i < argc; i++) {
        if (JS_IsString(argv[i])) {
            size_t len = 0;
            const char *s = JS_ToCStringLen(ctx, &len, argv[i]);
            if (!s)
                return JS_EXCEPTION;
            sum += (int)len;
            JS_FreeCString(ctx, s);
        } else if (JS_IsUndefined(argv[i])) {
            sum += 100;
        } else {
            int32_t v = 0;
            if (JS_ToInt32(ctx, &v, argv[i]) < 0)
                return JS_EXCEPTION;
            sum += v;
        }
    }
    return JS_NewInt32(ctx, sum);
}

static JSValue u90_c_throw(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc > 0 && JS_ToBool(ctx, argv[0]))
        return JS_ThrowRangeError(ctx, "u90_boom");
    return JS_NewInt32(ctx, 7);
}

static JSValue u90_c_reenter(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc < 2)
        return JS_UNDEFINED;
    return JS_Call(ctx, argv[0], JS_UNDEFINED, 1, &argv[1]);
}

static int test_u90_template_cfunc_forin_concat_parity(void)
{
    static const char src[] =
        "(() => {\n"
        "  const out = [];\n"
        "  /* 1. Template literals, string+int, int+string, aliased concat, loc += int */\n"
        "  const reactive = (() => {\n"
        "    const a = __u90_sig, b = __u90_sig, prefix = 'Row ';\n"
        "    return () => `${prefix}${a()} · ${b()}`;\n"
        "  })();\n"
        "  const propThunk = (() => {\n"
        "    const a = __u90_sig, b = __u90_sig;\n"
        "    const props = { variant: 'primary', get title() { return `Row ${a()} · ${b()}`; } };\n"
        "    return () => __u90_dom(props.missing ?? props.title, props.variant ?? 'primary');\n"
        "  })();\n"
        "  const strIntMix = (x) => {\n"
        "    const s1 = 'v=' + x + ':' + (x + 'px') + ':' + (-2147483648 + '!') + ':' + ('!' + -2147483648);\n"
        "    let acc = 'A';\n"
        "    for (let i = 0; i < 12; i++) acc += i;\n"
        "    const dup = acc + acc;\n"
        "    const wide = 'π' + x + 'Ω';\n"
        "    return s1 + '|' + acc + '|' + dup.length + '|' + wide;\n"
        "  };\n"
        "  let lastR = '', lastP = 0, lastM = '';\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    lastR = reactive();\n"
        "    lastP = propThunk();\n"
        "    lastM = strIntMix(i - 50);\n"
        "  }\n"
        "  out.push(lastR, String(lastP), lastM);\n"
        "\n"
        "  /* 2. Generic CFunction: method this_val, under-applied padding, rc==1 args, throw+stack, reenter */\n"
        "  const hostObj = { m: __u90_dom };\n"
        "  const cfSuite = (k) => {\n"
        "    const a = hostObj.m('ab' + k, 'cd' + k);\n"
        "    const b = __u90_dom('xy' + k); /* argc=1 < length=2 */\n"
        "    const c = __u90_reenter((v) => v * 3 + 1, k);\n"
        "    let caught = 0;\n"
        "    try { __u90_throw(k === 99, { tmp: k }, 'str' + k); } catch (e) {\n"
        "      caught = (e instanceof RangeError && String(e.message).indexOf('u90_boom') >= 0 && String(e.stack).indexOf('cfSuite') >= 0) ? 1 : -1;\n"
        "    }\n"
        "    return a + ':' + b + ':' + c + ':' + caught;\n"
        "  };\n"
        "  let cfLast = '';\n"
        "  for (let i = 0; i < 100; i++) cfLast = cfSuite(i);\n"
        "  out.push(cfLast);\n"
        "\n"
        "  /* 3. Dense/large/sparse array for..in + numeric & non-canonical string keys */\n"
        "  const forInDense = (arr) => {\n"
        "    let s = 0;\n"
        "    for (let k in arr) s += arr[k];\n"
        "    return s;\n"
        "  };\n"
        "  const dense100 = [];\n"
        "  for (let i = 0; i < 100; i++) dense100[i] = i;\n"
        "  const dense120 = [];\n"
        "  for (let i = 0; i < 120; i++) dense120[i] = i;\n"
        "  const sparse = [1, , 3, , 5];\n"
        "  let fi100 = 0, fi120 = 0, fiSp = 0;\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    fi100 = forInDense(dense100);\n"
        "    fi120 = forInDense(dense120);\n"
        "    fiSp = forInDense(sparse);\n"
        "  }\n"
        "  const edgeKey = (arr, k) => arr[k];\n"
        "  let ek = '';\n"
        "  const ekArr = [10, 20, 30];\n"
        "  ekArr['00'] = 999;\n"
        "  ekArr['01'] = 888;\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    ek = [edgeKey(ekArr, '0'), edgeKey(ekArr, '2'), edgeKey(ekArr, '00'), edgeKey(ekArr, '01'), edgeKey(ekArr, '0a'), edgeKey(ekArr, '-1'), edgeKey(ekArr, '99')].join(',');\n"
        "  }\n"
        "  let shrinkSum = 0;\n"
        "  const shArr = [1, 2, 3, 4, 5, 6];\n"
        "  for (let k in shArr) { shrinkSum += shArr[k]; if (k === '2') shArr.length = 3; }\n"
        "  out.push(fi100 + ':' + fi120 + ':' + fiSp + ':' + ek + ':' + shrinkSum);\n"
        "\n"
        "  /* 4. String.prototype.concat with 32 & 256 args + mixed non-string / UTF-16 fallback */\n"
        "  const xs32 = 'x'.repeat(32).split('').map((_, idx) => `'${idx % 10}'`);\n"
        "  const f32 = new Function('', `return 'p'.concat(${xs32.join(',')})`);\n"
        "  const xs256 = 'x'.repeat(256).split('').map((_, idx) => `'${String.fromCharCode(97 + (idx % 26))}'`);\n"
        "  const f256 = new Function('', `return 'q'.concat(${xs256.join(',')})`);\n"
        "  let s32 = '', s256 = '', sMix = '';\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    s32 = f32();\n"
        "    s256 = f256();\n"
        "    sMix = 'a'.concat('b', 42, 'π', { toString() { return 'Z'; } });\n"
        "  }\n"
        "  out.push(s32 + '|' + s256.length + ':' + s256.slice(0, 8) + ':' + s256.slice(-4) + '|' + sMix);\n"
        "  return out.join(' ## ');\n"
        "})();\n";

    char ref_buf[2048];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        u90_sig_ctr = 0;
        char saved_jit[32];
        int had_prev = 0;
        const char *prev = getenv("QJS_BASELINE_JIT");
        if (prev) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
            if (had_prev)
                setenv("QJS_BASELINE_JIT", saved_jit, 1);
            else
                unsetenv("QJS_BASELINE_JIT");
        }
        CHECK(rt != NULL, "u90 rt");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u90 ctx");
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__u90_sig", JS_NewCFunction(ctx, u90_c_sig, "__u90_sig", 0));
        JS_SetPropertyStr(ctx, g, "__u90_dom", JS_NewCFunction(ctx, u90_c_dom, "__u90_dom", 2));
        JS_SetPropertyStr(ctx, g, "__u90_throw",
                          JS_NewCFunction(ctx, u90_c_throw, "__u90_throw", 1));
        JS_SetPropertyStr(ctx, g, "__u90_reenter",
                          JS_NewCFunction(ctx, u90_c_reenter, "__u90_reenter", 2));
        JS_FreeValue(ctx, g);

        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u90>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            JSValue exc = JS_GetException(ctx);
            const char *es = JS_ToCString(ctx, exc);
            fprintf(stderr, "U90 exception (mode=%d): %s\n", mode, es ? es : "<null>");
            if (es)
                JS_FreeCString(ctx, es);
            JS_FreeValue(ctx, exc);
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U90 mismatch:\n  jit  ='%s'\n  tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        /* Also test root C->JS calls on closure_leaf & reactive_thunk directly */
        {
            JSValue fn_res = JS_Eval(ctx, "(() => { let k = 10; return (x) => x + k; })()", 44,
                                     "<u90_leaf>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(fn_res), "u90 leaf eval");
            for (int k = 0; k < 64; k++) {
                JSValue arg = JS_NewInt32(ctx, k);
                JSValue r = JS_Call(ctx, fn_res, JS_UNDEFINED, 1, &arg);
                int32_t iv = 0;
                CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &iv, r) == 0 && iv == k + 10,
                      "u90 root closure_leaf");
                JS_FreeValue(ctx, r);
            }
            JS_FreeValue(ctx, fn_res);
        }
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    printf("U90 template/str+int + generic-cfunc ASM + array for-in/str-idx + concat32/256 parity: "
           "PASS\n");
    return 0;
}

static JSValue u91_run_gc(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    JS_RunGC(JS_GetRuntime(ctx));
    return JS_UNDEFINED;
}

/* U91: Regression suite for PR #64 80ea32a9 audit Gate A-1..A-5, Gate B-1,
 * 43e39488 numeric str-key self-aliasing, and 0428d648 Tier-2 vs_depth>3 store. */
static int test_u91_audit_80ea32a9_gate_ab_parity(void)
{
    static const char *src =
        "(function () {\n"
        "  'use strict';\n"
        "  const out = [];\n"
        "\n"
        "  /* 1) Gate A-1: cf_h_is_array & cf_h_num_pred with unrooted rc==1 receiver */\n"
        "  const targetArr = [1, 2, 3];\n"
        "  const targetStr = 'heap_str_' + Math.floor(123.4);\n"
        "  function probeIsArr(a) { return ({ f: Array.isArray }).f(a); }\n"
        "  function probeIsInt(x) { return ({ f: Number.isInteger }).f(x); }\n"
        "  function probeIsFin(x) { return ({ f: Number.isFinite }).f(x); }\n"
        "  function probeIsNaN(x) { return ({ f: Number.isNaN }).f(x); }\n"
        "  let a1Ok = 0;\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    if (probeIsArr(targetArr) === true) a1Ok++;\n"
        "    if (probeIsArr(targetStr) === false) a1Ok++;\n"
        "    if (probeIsInt(targetStr) === false) a1Ok++;\n"
        "    if (probeIsFin(targetStr) === false) a1Ok++;\n"
        "    if (probeIsNaN(targetStr) === false) a1Ok++;\n"
        "    if (probeIsInt(42) === true) a1Ok++;\n"
        "  }\n"
        "  out.push(a1Ok + ':' + targetArr.length + ':' + targetStr.length);\n"
        "\n"
        "  /* 2) Gate B-1: aliased this===func_obj + inline_bp_ctor unused aliased rc==2 WeakRef */\n"
        "  function testAliasCFunc() {\n"
        "    let sum = 0;\n"
        "    const fImul = Math.imul;\n"
        "    fImul.self = fImul;\n"
        "    const fFloor = Math.floor;\n"
        "    fFloor.self = fFloor;\n"
        "    const fFcc = String.fromCharCode;\n"
        "    fFcc.self = fFcc;\n"
        "    const fIsArr = Array.isArray;\n"
        "    fIsArr.self = fIsArr;\n"
        "    try {\n"
        "      for (let i = 0; i < 80; i++) {\n"
        "        sum += fImul.self(3, 4);\n"
        "        sum += fFloor.self(2.9);\n"
        "        sum += fFcc.self(65).charCodeAt(0);\n"
        "        sum += fIsArr.self(fIsArr) ? 100 : 1;\n"
        "      }\n"
        "    } finally {\n"
        "      delete fImul.self;\n"
        "      delete fFloor.self;\n"
        "      delete fFcc.self;\n"
        "      delete fIsArr.self;\n"
        "    }\n"
        "    return sum;\n"
        "  }\n"
        "  function BpBox(x) { this.x = x; }\n"
        "  function makeBp(a, u1, u2) { return new BpBox(a, u1, u2); }\n"
        "  let wr = null;\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    let dead = { id: i };\n"
        "    if (i === 79) wr = new WeakRef(dead);\n"
        "    const b = makeBp(i, dead, dead);\n"
        "    if (b.x !== i) throw new Error('bp mismatch');\n"
        "    dead = null;\n"
        "  }\n"
        "  __u91_gc();\n"
        "  out.push(testAliasCFunc() + ':' + (wr.deref() === undefined));\n"
        "\n"
        "  /* 3) Gate A-2: String.prototype data prop aliasing receiver heap string */\n"
        "  const dynSelf = 'self_heap_' + String(987654);\n"
        "  String.prototype.__u91Self = dynSelf;\n"
        "  function readProtoSelf(s) {\n"
        "    let last = '';\n"
        "    for (let i = 0; i < 4; i++) last = s.__u91Self;\n"
        "    return last;\n"
        "  }\n"
        "  let a2Ok = 0;\n"
        "  try {\n"
        "    for (let i = 0; i < 120; i++) {\n"
        "      if (readProtoSelf(dynSelf) === dynSelf) a2Ok++;\n"
        "    }\n"
        "  } finally {\n"
        "    delete String.prototype.__u91Self;\n"
        "  }\n"
        "  out.push(a2Ok + ':' + dynSelf);\n"
        "\n"
        "  /* 4) Gate A-3: Freed short-lived bp_cb + caller Tier-2 compile + JSArena ABA reuse */\n"
        "  const sharedProto = {};\n"
        "  function makeCtor(C) { return new C(); }\n"
        "  {\n"
        "    let A = new Function(\"this.a = 'const_from_cpool';\");\n"
        "    A.prototype = sharedProto;\n"
        "    for (let i = 0; i < 30; i++) {\n"
        "      if (makeCtor(A).a !== 'const_from_cpool') throw new Error('A mismatch');\n"
        "    }\n"
        "    A = null;\n"
        "  }\n"
        "  __u91_gc();\n"
        "  let B = new Function('this.x = 1; return { custom: 42 };');\n"
        "  B.prototype = sharedProto;\n"
        "  let a3Ok = 0;\n"
        "  for (let i = 0; i < 200; i++) {\n"
        "    const r = makeCtor(B);\n"
        "    if (r && r.custom === 42) a3Ok++;\n"
        "  }\n"
        "  out.push(String(a3Ok));\n"
        "\n"
        "  /* 5) Gate A-4: Negative 2-limb JSBigInt + ShortBigInt crossing -2^31-1 -> -2^31 */\n"
        "  function biAddDirect(a, b) { return a + b; }\n"
        "  function biAddAcc(start, step, n) {\n"
        "    let x = start;\n"
        "    for (let i = 0; i < n; i++) x = x + step;\n"
        "    return x;\n"
        "  }\n"
        "  let a4Ok = 0;\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    const d1 = biAddDirect(-2147483649n, 1n);\n"
        "    const d2 = biAddDirect(-2147483649n, 2147483647n);\n"
        "    const a1 = biAddAcc(-2147483649n, 1n, 1);\n"
        "    const a2 = biAddAcc(-2147483649n, 2147483647n, 1);\n"
        "    if (d1 === -2147483648n && !(d2 < -1000000n) && d2 === -2n &&\n"
        "        a1 === -2147483648n && !(a2 < -1000000n) && a2 === -2n) a4Ok++;\n"
        "  }\n"
        "  out.push(String(a4Ok));\n"
        "\n"
        "  /* 6) Gate A-5: Speculative ctor warming must not double-invoke newTarget.prototype getter */\n"
        "  let protoGets1 = 0, protoGets2 = 0;\n"
        "  function ArgsCtor() { this.n = arguments.length; }\n"
        "  const NT1 = (function () {}).bind(null);\n"
        "  Object.defineProperty(NT1, 'prototype', {\n"
        "    get() { protoGets1++; return ArgsCtor.prototype; },\n"
        "    configurable: true,\n"
        "  });\n"
        "  function callArgsCtor() { return Reflect.construct(ArgsCtor, [1, 2], NT1); }\n"
        "  for (let i = 0; i < 40; i++) {\n"
        "    if (callArgsCtor().n !== 2) throw new Error('ArgsCtor mismatch');\n"
        "  }\n"
        "  class ClsCtor { constructor(v) { this.v = v; } }\n"
        "  const NT2 = (function () {}).bind(null);\n"
        "  Object.defineProperty(NT2, 'prototype', {\n"
        "    get() { protoGets2++; return ClsCtor.prototype; },\n"
        "    configurable: true,\n"
        "  });\n"
        "  function callClsWarm(nt) { return Reflect.construct(ClsCtor, [42], nt); }\n"
        "  for (let i = 0; i < 40; i++) callClsWarm(ClsCtor);\n"
        "  for (let i = 0; i < 20; i++) {\n"
        "    if (callClsWarm(NT2).v !== 42) throw new Error('ClsCtor mismatch');\n"
        "  }\n"
        "  out.push(protoGets1 + ',' + protoGets2);\n"
        "\n"
        "  /* 7) 43e39488 str-key self-alias & 0428d648 Tier-2 vs_depth > 3 array store */\n"
        "  const k0 = '' + (0 * 1);\n"
        "  const k11 = '' + (10 + 1);\n"
        "  const denseSelf = [null, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, k11];\n"
        "  denseSelf[0] = denseSelf;\n"
        "  const sparseSelf = [];\n"
        "  Object.defineProperty(sparseSelf, 0, { value: 0, writable: true, configurable: true });\n"
        "  sparseSelf[7] = sparseSelf;\n"
        "  function readAliased(a, b, s0, s11) {\n"
        "    let ok = 0;\n"
        "    for (let i = 0; i < 8; i++) {\n"
        "      if (a[s0] === a && a[s11] === s11 && b[7] === b) ok++;\n"
        "    }\n"
        "    return ok;\n"
        "  }\n"
        "  function midExprStore(arr, n) {\n"
        "    let acc = 0;\n"
        "    for (let i = 0; i < n; i++) {\n"
        "      acc = acc + ((arr[i & 3] = i + 1), 1) + ((arr[(i + 1) & 3] = i + 2), 2);\n"
        "    }\n"
        "    return acc + arr[0] + arr[1] + arr[2] + arr[3];\n"
        "  }\n"
        "  let a7Ok = 0, mSum = 0;\n"
        "  const mArr = [0, 0, 0, 0];\n"
        "  for (let i = 0; i < 80; i++) {\n"
        "    a7Ok += readAliased(denseSelf, sparseSelf, k0, k11);\n"
        "    mSum = midExprStore(mArr, 32);\n"
        "  }\n"
        "  denseSelf[0] = null;\n"
        "  sparseSelf[7] = null;\n"
        "  out.push(a7Ok + ':' + mSum);\n"
        "  return out.join('|');\n"
        "})();\n";

    char ref_buf[512];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32];
        int had_prev = 0;
        if (prev_jit) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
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
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__u91_gc", JS_NewCFunction(ctx, u91_run_gc, "__u91_gc", 0));
        JS_FreeValue(ctx, g);

        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u91>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            JSValue exc = JS_GetException(ctx);
            const char *es = JS_ToCString(ctx, exc);
            fprintf(stderr, "U91 exception (mode=%d): %s\n", mode, es ? es : "<null>");
            if (es)
                JS_FreeCString(ctx, es);
            JS_FreeValue(ctx, exc);
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
                if (!strstr(ref_buf, "|40,20|")) {
                    fprintf(stderr, "U91 unexpected tier0 baseline: '%s'\n", ref_buf);
                    bad = 1;
                }
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U91 mismatch:\n  jit  ='%s'\n  tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    printf("U91 80ea32a9 audit Gate A-1..A-5 & B-1/self-alias/vs-depth parity: PASS\n");
    return 0;
}

static int test_u92_elide_mapped_args_and_fncall_peeling(void)
{
    static const char *src =
        "var out = [];\n"
        /* 1) Strict & sloppy EventEmitter-style emit with >3 args + OOB + dynamic key */
        "function sloppyEmit(type, a1, a2, a3) {\n"
        "  var h = this.map[type];\n"
        "  if (!h) return 0;\n"
        "  var len = arguments.length;\n"
        "  if (typeof h === 'function') {\n"
        "    if (len === 1) return h.call(this);\n"
        "    if (len === 2) return h.call(this, a1);\n"
        "    if (len === 3) return h.call(this, a1, a2);\n"
        "    if (len === 4) return h.call(this, a1, a2, a3);\n"
        "    var rest = new Array(len - 1);\n"
        "    for (var i = 1; i < len; i++) rest[i - 1] = arguments[i];\n"
        "    return h.apply(this, rest);\n"
        "  }\n"
        "  var acc = 0;\n"
        "  for (var j = 0; j < h.length; j++) {\n"
        "    if (len === 2) acc += h[j].call(this, a1);\n"
        "    else acc += h[j].call(this, a1, a2, a3);\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "function strictEmit(type, a1, a2, a3) {\n"
        "  'use strict';\n"
        "  var h = this.map[type];\n"
        "  if (!h) return 0;\n"
        "  var len = arguments.length;\n"
        "  if (typeof h === 'function') {\n"
        "    if (len === 2) return h.call(this, a1);\n"
        "    if (len === 3) return h.call(this, a1, a2);\n"
        "    var rest = new Array(len - 1);\n"
        "    for (var i = 1; i < len; i++) rest[i - 1] = arguments[i];\n"
        "    return h.apply(this, rest);\n"
        "  }\n"
        "  var acc = 0;\n"
        "  for (var j = 0; j < h.length; j++) acc += h[j].call(this, a1);\n"
        "  return acc;\n"
        "}\n"
        "function underFn(x, y, z) { return (x || 0) + (y === undefined ? 10 : y) + (z === undefined ? 100 : z) + this.base; }\n"
        "function mutArgFn(x, y) { x = x + 3; return x + (y || 0) + this.base; }\n"
        "function sum5(a, b, c, d, e) { return a + b + c + d + e + this.base; }\n"
        "var ee = { base: 7, map: { one: underFn, mut: mutArgFn, five: sum5, multi: [underFn, mutArgFn, function(v){ return v * 2 + this.base; }] } };\n"
        "var s1 = 0, s2 = 0;\n"
        "for (var i = 0; i < 400; i++) {\n"
        "  s1 += sloppyEmit.call(ee, 'one', i);\n"
        "  s1 += sloppyEmit.call(ee, 'mut', i);\n"
        "  s1 += sloppyEmit.call(ee, 'multi', i);\n"
        "  s2 += strictEmit.call(ee, 'one', i);\n"
        "  s2 += strictEmit.call(ee, 'multi', i);\n"
        "}\n"
        "out.push(s1 + ':' + s2 + ':' + sloppyEmit.call(ee, 'five', 1, 2, 3, 4, 5));\n"
        /* 2) Non-strict 0-param, named-param, default-param, and mutated-param arguments.callee/OOB */
        "function sloppy0() { var k = arguments.length > 0 ? arguments[0] : 0; return arguments[k]; }\n"
        "function sloppyNamed(a, b) { return arguments[a]; }\n"
        "function sloppyDefault(a = 1) { return arguments[a]; }\n"
        "function sloppyMut(a) { a = 99; return arguments[0]; }\n"
        "var ok0 = 0, okNamed = 0, okDefThrow = 0, okMut = 0, okOob = 0;\n"
        "for (var i = 0; i < 300; i++) {\n"
        "  if (sloppy0('callee') === sloppy0) ok0++;\n"
        "  if (sloppyNamed('callee', 1) === sloppyNamed) okNamed++;\n"
        "  if (sloppyNamed(99, 1) === undefined && sloppyNamed(-1, 1) === undefined) okOob++;\n"
        "  try { sloppyDefault('callee'); } catch (e) { if (e instanceof TypeError) okDefThrow++; }\n"
        "  if (sloppyMut(5) === 99) okMut++;\n"
        "}\n"
        "out.push([ok0, okNamed, okDefThrow, okMut, okOob].join(','));\n"
        /* 3) Primitive this (strict vs sloppy), 0-arg .call(), nested .call.call, class ctor .call */
        "function strictThis(x) { 'use strict'; return typeof this + ':' + String(this) + ':' + x; }\n"
        "function sloppyThis(x) { return typeof this + ':' + (this === globalThis) + ':' + x; }\n"
        "class CtorOnly { constructor(v) { this.v = v; } }\n"
        "var fns = [strictThis, sloppyThis];\n"
        "var pRes = '';\n"
        "var ctorErrs = 0, zeroCallOk = 0, nestedOk = 0;\n"
        "for (var i = 0; i < 300; i++) {\n"
        "  var rA = fns[0].call(42, i);\n"
        "  var rB = fns[1].call(42, i);\n"
        "  var rC = fns[0].call(null, i);\n"
        "  var rD = fns[1].call(null, i);\n"
        "  if (i === 299) pRes = rA + '|' + rB + '|' + rC + '|' + rD;\n"
        "  if (strictThis.call() === 'undefined:undefined:undefined') zeroCallOk++;\n"
        "  if (Function.prototype.call.call(underFn, ee, 5) === 122) nestedOk++;\n"
        "  try { CtorOnly.call(ee, i); } catch (e) { if (e instanceof TypeError) ctorErrs++; }\n"
        "}\n"
        "out.push(pRes + ':' + zeroCallOk + ':' + nestedOk + ':' + ctorErrs);\n"
        /* 4) Borrowed heap args + exception unwind stress through cf_h_fncall (incl. under-arity !BORROW_DCS) */
        "function throwUnder(a, b, c) { a = a; if (this.boom) throw new Error('u92_' + a.v); return a.v; }\n"
        "function throwBor(a) { if (this.boom) throw new Error('b92_' + a.v); return a.v; }\n"
        "var tfns = [throwUnder, throwBor];\n"
        "var excCnt = 0;\n"
        "for (var i = 0; i < 600; i++) {\n"
        "  var o = { boom: (i & 1) === 1 };\n"
        "  var arg = { v: i };\n"
        "  try {\n"
        "    tfns[i & 1].call(o, arg);\n"
        "  } catch (e) {\n"
        "    if (e.message === ((i & 1) ? 'b92_' + i : 'u92_' + i)) excCnt++;\n"
        "  }\n"
        "  try {\n"
        "    tfns[0].call({ boom: true }, { v: i });\n"
        "  } catch (e) {\n"
        "    if (e.message === 'u92_' + i) excCnt++;\n"
        "  }\n"
        "}\n"
        "out.push('exc=' + excCnt);\n"
        /* 5) Gate A-1: re-entrant Tier-2 speculative deopt on non-strict elide_args */
        "function sloppyReent(n, x) {\n"
        "  var s = 0;\n"
        "  for (var i = 0; i < 40; i++) s += x;\n"
        "  if (n > 0) {\n"
        "    sloppyReent(0, 1.5);\n"
        "    return arguments['callee'] === sloppyReent ? 'OK' : 'BAD';\n"
        "  }\n"
        "  return s + arguments.length;\n"
        "}\n"
        "for (var i = 0; i < 400; i++) sloppyReent(0, 1);\n"
        "out.push('reent=' + sloppyReent(1, 1));\n"
        /* 6) Gate A-2: Object.prototype getter sync & coherence (pre-compile, post-T2, mid-frame) */
        "function sloppySyncPre(a) { return [arguments[5], a, arguments[0]].join(':'); }\n"
        "function sloppyEscPre(a) {\n"
        "  var esc = arguments[5]; esc[0] = 888;\n"
        "  return [a, arguments[0]].join(':');\n"
        "}\n"
        "function sloppySyncPost(a) { return [arguments[5], a, arguments[0]].join(':'); }\n"
        "function sloppyEscPost(a) {\n"
        "  var esc = arguments[5]; if (esc) esc[0] = 888;\n"
        "  return [a, arguments[0]].join(':');\n"
        "}\n"
        "function strictSyncPost(a) { 'use strict'; return [arguments[5], arguments[0]].join(':'); }\n"
        "for (var i = 0; i < 400; i++) {\n"
        "  sloppySyncPost(10);\n"
        "  sloppyEscPost(10);\n"
        "  strictSyncPost(10);\n"
        "}\n"
        "Object.defineProperty(Object.prototype, '5', {\n"
        "  configurable: true,\n"
        "  get: function() { this[0] = 999; return 42; }\n"
        "});\n"
        "var preSync = '', postSync = '', postStrict = '';\n"
        "for (var i = 0; i < 100; i++) {\n"
        "  preSync = sloppySyncPre(10);\n"
        "  postSync = sloppySyncPost(10);\n"
        "  postStrict = strictSyncPost(10);\n"
        "}\n"
        "Object.defineProperty(Object.prototype, '5', {\n"
        "  configurable: true,\n"
        "  get: function() { return this; }\n"
        "});\n"
        "var preEsc = '', postEsc = '';\n"
        "for (var i = 0; i < 100; i++) {\n"
        "  preEsc = sloppyEscPre(10);\n"
        "  postEsc = sloppyEscPost(10);\n"
        "}\n"
        "delete Object.prototype['5'];\n"
        "function midPolluteStrict(k, a) {\n"
        "  'use strict';\n"
        "  return [arguments[k], arguments[0]].join(':');\n"
        "}\n"
        "for (var i = 0; i < 400; i++) midPolluteStrict(1, 10);\n"
        "var midKey = {\n"
        "  toString: function() {\n"
        "    Object.defineProperty(Object.prototype, '5', {\n"
        "      configurable: true,\n"
        "      get: function() { this[0] = 999; return 42; }\n"
        "    });\n"
        "    return '5';\n"
        "  }\n"
        "};\n"
        "var midRes = midPolluteStrict(midKey, 10);\n"
        "delete Object.prototype['5'];\n"
        "function autoInitProtoArg(k) {\n"
        "  return arguments[k] === Object.prototype.toString;\n"
        "}\n"
        "var autoInitOk = 0;\n"
        "for (var i = 0; i < 300; i++) if (autoInitProtoArg('toString')) autoInitOk++;\n"
        "function activeAutoInitEmit(type) {\n"
        "  var fn = this.h[type];\n"
        "  return fn.call(this, arguments[1]);\n"
        "}\n"
        "var aiObj = {\n"
        "  base: 5,\n"
        "  h: {\n"
        "    a: function(x) { return this.base + x; },\n"
        "    init: function(x) { ({}).hasOwnProperty('base'); ({}).valueOf(); return this.base + x; }\n"
        "  },\n"
        "  emit: activeAutoInitEmit\n"
        "};\n"
        "var aiSum = 0;\n"
        "for (var i = 0; i < 200; i++) aiSum += aiObj.emit('a', i & 7);\n"
        "aiSum += aiObj.emit('init', 3);\n"
        "for (var i = 0; i < 200; i++) aiSum += aiObj.emit('a', i & 7);\n"
        "out.push([preSync, postSync, postStrict, preEsc, postEsc, midRes, autoInitOk, aiSum].join('|'));\n"
        /* 7) Refcounted primitive thisArg (dynamic string, Symbol, heap BigInt) via cf_h_fncall */
        "function strictRefThis(n) {\n"
        "  'use strict';\n"
        "  return typeof this + ':' + (typeof this === 'symbol' ? this.description : String(this)) + ':' + n;\n"
        "}\n"
        "var refThisLast = '';\n"
        "for (var i = 0; i < 300; i++) {\n"
        "  var rS = strictRefThis.call('dyn_' + i, i);\n"
        "  var rY = strictRefThis.call(Symbol('sym_' + i), i);\n"
        "  var rB = strictRefThis.call((1n << 80n) + BigInt(i), i);\n"
        "  if (i === 299) refThisLast = rS + '|' + rY + '|' + rB;\n"
        "}\n"
        "out.push(refThisLast);\n"
        /* 8) Default base & derived ES6 class ctors rejected by cf_h_fncall */
        "class EmptyBase {}\n"
        "class EmptySub extends EmptyBase {}\n"
        "var baseErr = 0, subErr = 0;\n"
        "for (var i = 0; i < 300; i++) {\n"
        "  try { EmptyBase.call(ee); } catch (e) { if (e instanceof TypeError) baseErr++; }\n"
        "  try { EmptySub.call(ee); } catch (e) { if (e instanceof TypeError) subErr++; }\n"
        "}\n"
        "out.push('dctor=' + baseErr + ':' + subErr);\n"
        /* 9) Mixed borrow/owned throw unwind + >10500 interrupt_counter rollover through cf_h_fncall */
        "var holder = { fn: throwBor };\n"
        "var mixExc = 0;\n"
        "for (var i = 0; i < 300; i++) {\n"
        "  var localFn = throwBor;\n"
        "  var localArg = { v: i };\n"
        "  var localThis = { boom: true };\n"
        "  try { localFn.call({ boom: true }, localArg); } catch (e) { if (e.message === 'b92_' + i) mixExc++; }\n"
        "  try { holder.fn.call(localThis, { v: i }); } catch (e) { if (e.message === 'b92_' + i) mixExc++; }\n"
        "}\n"
        "function incCall(x) { return x + this.base; }\n"
        "var rollSum = 0;\n"
        "for (var i = 0; i < 11000; i++) rollSum += incCall.call(ee, i & 7);\n"
        "out.push('mix=' + mixExc + ':roll=' + rollSum);\n"
        /* 10) Active-frame elided arguments.length mutation + sloppy mapped arg sync / delete / throw */
        "function strictLenActive(k) {\n"
        "  'use strict';\n"
        "  var x = arguments[k];\n"
        "  var n = arguments.length;\n"
        "  return x + ':' + n;\n"
        "}\n"
        "for (var i = 0; i < 200; i++) strictLenActive(0);\n"
        "var sLenRes = strictLenActive({\n"
        "  toString: function() {\n"
        "    Object.defineProperty(Object.prototype, 'hk_u92_len', {\n"
        "      configurable: true,\n"
        "      get: function() { this.length = 999; return 42; }\n"
        "    });\n"
        "    return 'hk_u92_len';\n"
        "  }\n"
        "});\n"
        "delete Object.prototype.hk_u92_len;\n"
        "function runHook92(h) { if (h) h(); }\n"
        "function sloppyIntOOB92(a, h) {\n"
        "  runHook92(h);\n"
        "  var oob = arguments[2];\n"
        "  return a + ':' + oob + ':' + arguments[0] + ':' + arguments.length;\n"
        "}\n"
        "for (var i = 0; i < 200; i++) sloppyIntOOB92(10, null);\n"
        "var sOobRes = sloppyIntOOB92(10, function() {\n"
        "  Object.defineProperty(Object.prototype, '2', {\n"
        "    configurable: true,\n"
        "    get: function() { this[0] = 777; this.length = 55; return 99; }\n"
        "  });\n"
        "});\n"
        "delete Object.prototype['2'];\n"
        "function sloppyUnderDel92(a, h, c) {\n"
        "  runHook92(h);\n"
        "  var v = arguments[5];\n"
        "  return a + ':' + v + ':' + arguments.length + ':' + (c === undefined);\n"
        "}\n"
        "for (var i = 0; i < 200; i++) sloppyUnderDel92('s' + (i & 3), null);\n"
        "var sDelRes = sloppyUnderDel92('orig', function() {\n"
        "  Object.defineProperty(Object.prototype, '5', {\n"
        "    configurable: true,\n"
        "    get: function() { this[0] = 'mut_' + this[0]; delete this[0]; this.length = 33; return 88; }\n"
        "  });\n"
        "});\n"
        "delete Object.prototype['5'];\n"
        "function sloppyThrow92(a, h) {\n"
        "  runHook92(h);\n"
        "  return arguments[4] + a;\n"
        "}\n"
        "for (var i = 0; i < 200; i++) sloppyThrow92('t' + (i & 3), null);\n"
        "var sThrRes = '';\n"
        "try {\n"
        "  sloppyThrow92('base', function() {\n"
        "    Object.defineProperty(Object.prototype, '4', {\n"
        "      configurable: true,\n"
        "      get: function() { this[0] = 'thr_' + this[0]; throw new Error('u92_p12_thr'); }\n"
        "    });\n"
        "  });\n"
        "} catch (e) { sThrRes = e.message; }\n"
        "delete Object.prototype['4'];\n"
        "out.push([sLenRes, sOobRes, sDelRes, sThrRes].join('|'));\n"
        /* 11) direct_ctor_stub escaped mapped arguments (under-arity & full-arity) + stomp + GC */
        "var escCtorUnder = null, escCtorFull = null;\n"
        "function SloppyCtor92(a, h, pad) { runHook92(h); var z = arguments[5]; return { x: z, a: a, p: pad }; }\n"
        "function OtherCtor92(a, h, pad) { runHook92(h); return { a: a, p: pad }; }\n"
        "function drvUnder92(v, h) { var r; for (var k = 0; k < 4; k++) r = new SloppyCtor92(v, k === 3 ? h : null); return r; }\n"
        "function drvFull92(v, h) { var r; for (var k = 0; k < 4; k++) r = new SloppyCtor92(v, k === 3 ? h : null, 'p' + k); return r; }\n"
        "function drvOther92(v) { var r; for (var k = 0; k < 4; k++) r = new OtherCtor92(v, null, 'o' + k); return r; }\n"
        "for (var i = 0; i < 100; i++) {\n"
        "  SloppyCtor92('w' + i, null); OtherCtor92('u' + i, null);\n"
        "  drvUnder92('w' + i, null); drvFull92('f' + i, null); drvOther92('o' + i);\n"
        "}\n"
        "drvUnder92('ALIVE_' + 123, function() {\n"
        "  Object.defineProperty(Object.prototype, '5', {\n"
        "    configurable: true,\n"
        "    get: function() { escCtorUnder = this; return 42; }\n"
        "  });\n"
        "});\n"
        "delete Object.prototype['5'];\n"
        "drvFull92('FULL_' + 456, function() {\n"
        "  Object.defineProperty(Object.prototype, '5', {\n"
        "    configurable: true,\n"
        "    get: function() { escCtorFull = this; return 43; }\n"
        "  });\n"
        "});\n"
        "delete Object.prototype['5'];\n"
        "for (var j = 0; j < 8; j++) drvOther92('STOMPED_' + j);\n"
        "globalThis.__u92_esc = [escCtorUnder, escCtorFull];\n"
        "out.push('ctor=' + escCtorUnder[0] + ':' + escCtorFull[0] + ':' + escCtorFull[2]);\n"
        "out.join(' || ');\n";

    char ref_buf[2048];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32];
        int had_prev = 0;
        if (prev_jit) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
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
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u92>", JS_EVAL_TYPE_GLOBAL);
        JS_RunGC(rt);
        int bad = 0;
        if (JS_IsException(rv)) {
            JSValue exc = JS_GetException(ctx);
            const char *es = JS_ToCString(ctx, exc);
            fprintf(stderr, "U92 exception (mode=%d): %s\n", mode, es ? es : "<null>");
            if (es)
                JS_FreeCString(ctx, es);
            JS_FreeValue(ctx, exc);
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
                if (!strstr(ref_buf, "300,300,300,300,300") || !strstr(ref_buf, "exc=900")) {
                    fprintf(stderr, "U92 unexpected tier0 baseline: '%s'\n", ref_buf);
                    bad = 1;
                }
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U92 mismatch:\n  jit  ='%s'\n  tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    printf("U92 folded elide_args + mapped_args + cf_h_fncall peeling parity: PASS\n");
    return 0;
}

static int test_u93_elide_args_loop_proto_and_call_parity(void)
{
    static const char src[] =
        "(function() {\n"
        "  const out = [];\n"
        "  /* 1. Hot-loop strict & sloppy arguments with mid-loop Object.prototype getter */\n"
        "  function strictLoop(a, b) {\n"
        "    'use strict';\n"
        "    let s = 0;\n"
        "    for (let k = 0; k < 16; k++) {\n"
        "      s += (Number(arguments[0]) || 0) + (Number(arguments[2]) || 0) + arguments.length;\n"
        "    }\n"
        "    return s + ':' + a + ':' + b;\n"
        "  }\n"
        "  function sloppyLoop(a, b) {\n"
        "    let s = 0;\n"
        "    for (let k = 0; k < 16; k++) {\n"
        "      const p = arguments[2];\n"
        "      s += (Number(a) || 0) + (Number(p) || 0) + arguments.length;\n"
        "    }\n"
        "    return s + ':' + a + ':' + arguments[0];\n"
        "  }\n"
        "  /* 2. Under-arg sloppy delete this[0] inside Object.prototype getter */\n"
        "  function underArgDel(a, b) {\n"
        "    let s = 0;\n"
        "    for (let k = 0; k < 12; k++) {\n"
        "      const g = arguments[1];\n"
        "      s += (Number(g) || 0) + (Number(a) || 0);\n"
        "    }\n"
        "    return s + ':' + a + ':' + String(arguments[0]) + ':' + (0 in arguments);\n"
        "  }\n"
        "  /* 3. Getter mutating this[0] then throwing */\n"
        "  function getterThrow(a, b) {\n"
        "    let hit = 'none';\n"
        "    try {\n"
        "      hit = String(arguments[1]);\n"
        "    } catch (e) {\n"
        "      hit = e.message;\n"
        "    }\n"
        "    return hit + ':' + a + ':' + arguments[0];\n"
        "  }\n"
        "  /* 4. Escaped mapped arguments from constructor + stack churn + GC */\n"
        "  function SloppyCtor(x) {\n"
        "    x = x + 5;\n"
        "    return arguments;\n"
        "  }\n"
        "  function churn(n) { let s = 0; for (let i = 0; i < n; i++) s += i * 3; return s; }\n"
        "  /* 5. fn.call / fn.apply polymorphic forwarding chain */\n"
        "  function leafCall(u, v) { return (this ? (this.w | 0) : 0) + (u | 0) * 2 + (v | 0); }\n"
        "  function fwdCall(obj, u, v) { return leafCall.call(obj, u, v) + leafCall.apply(obj, [u]); }\n"
        "\n"
        "  for (let i = 0; i < 30; i++) {\n"
        "    strictLoop(i, i + 1);\n"
        "    sloppyLoop(i, i + 1);\n"
        "    underArgDel(i);\n"
        "    getterThrow(i);\n"
        "    fwdCall({ w: i }, i, i + 2);\n"
        "  }\n"
        "  try {\n"
        "    Object.defineProperty(Object.prototype, '2', {\n"
        "      configurable: true,\n"
        "      get() { return 11; }\n"
        "    });\n"
        "    out.push('sl=' + strictLoop(3, 4));\n"
        "  } finally {\n"
        "    delete Object.prototype[2];\n"
        "  }\n"
        "  try {\n"
        "    Object.defineProperty(Object.prototype, '2', {\n"
        "      configurable: true,\n"
        "      get() { if (this && this.length >= 1) this[0] = 77; return 11; }\n"
        "    });\n"
        "    out.push('mp=' + sloppyLoop(3, 4));\n"
        "  } finally {\n"
        "    delete Object.prototype[2];\n"
        "  }\n"
        "  try {\n"
        "    Object.defineProperty(Object.prototype, '1', {\n"
        "      configurable: true,\n"
        "      get() { delete this[0]; return 42; }\n"
        "    });\n"
        "    out.push('del=' + underArgDel(9));\n"
        "  } finally {\n"
        "    delete Object.prototype[1];\n"
        "  }\n"
        "  try {\n"
        "    Object.defineProperty(Object.prototype, '1', {\n"
        "      configurable: true,\n"
        "      get() { this[0] = 333; throw new Error('boom1'); }\n"
        "    });\n"
        "    out.push('th=' + getterThrow(8));\n"
        "  } finally {\n"
        "    delete Object.prototype[1];\n"
        "  }\n"
        "  const escaped = [];\n"
        "  for (let i = 0; i < 25; i++) escaped.push(new SloppyCtor(i));\n"
        "  churn(200);\n"
        "  __u91_gc();\n"
        "  escaped[12][0] += 100;\n"
        "  out.push('esc=' + escaped[0][0] + ',' + escaped[12][0] + ',' + escaped[24].length);\n"
        "  let fsum = 0;\n"
        "  for (let i = 0; i < 25; i++) fsum += fwdCall({ w: i + 1 }, i, i - 1);\n"
        "  out.push('fwd=' + fsum);\n"
        "  return out.join('|');\n"
        "})();\n";

    char ref_buf[512];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32];
        int had_prev = 0;
        if (prev_jit) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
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
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__u91_gc", JS_NewCFunction(ctx, u91_run_gc, "__u91_gc", 0));
        JS_FreeValue(ctx, g);

        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u93>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        if (JS_IsException(rv)) {
            JSValue exc = JS_GetException(ctx);
            const char *es = JS_ToCString(ctx, exc);
            fprintf(stderr, "U93 exception (mode=%d): %s\n", mode, es ? es : "<null>");
            if (es)
                JS_FreeCString(ctx, es);
            JS_FreeValue(ctx, exc);
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            if (!cs) {
                bad = 1;
            } else if (mode == 0) {
                snprintf(ref_buf, sizeof(ref_buf), "%s", cs);
            } else if (strcmp(cs, ref_buf) != 0) {
                fprintf(stderr, "U93 mismatch:\n  jit  ='%s'\n  tier0='%s'\n", cs, ref_buf);
                bad = 1;
            }
            if (cs)
                JS_FreeCString(ctx, cs);
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    printf("U93 elide_args hot-loop proto getter/delete/throw/ctor/call parity: PASS\n");
    return 0;
}

static int test_u94_folded_frame_tco_and_mixed_entry_parity(void)
{
    static const char *src =
        "'use strict';\n"
        "function leafTiny(a) { return (a * 3 + 1) | 0; }\n"
        "function slimFold(x, y) { return (x + y * 2) | 0; }\n"
        "function loopFold(n, k) {\n"
        "  let s = k | 0;\n"
        "  for (let i = 0; i < n; i++) s = (s + i) | 0;\n"
        "  return s;\n"
        "}\n"
        "function inlFold(a, b) {\n"
        "  let s = 0;\n"
        "  for (let i = 0; i < 4; i++) s = (s + leafTiny((a + i) | 0) + leafTiny((b + i) | 0)) | 0;\n"
        "  return s;\n"
        "}\n"
        "function wideBucket(a, b, c, d, e, f) {\n"
        "  let l0 = a + b, l1 = c + d, l2 = e + f;\n"
        "  let l3 = l0 + l1, l4 = l1 + l2, l5 = l2 + l0;\n"
        "  let l6 = l3 ^ l4, l7 = l4 ^ l5, l8 = l5 ^ l6;\n"
        "  return (l0 + l1 + l2 + l3 + l4 + l5 + l6 + l7 + l8) | 0;\n"
        "}\n"
        "function cleanOrThrow(x, doThrow) {\n"
        "  let a = x + 1, b = x + 2;\n"
        "  if (doThrow) throw new Error('u94_' + x);\n"
        "  return (a + b) | 0;\n"
        "}\n"
        "function tailSum(n, acc) {\n"
        "  if (n <= 0) return acc;\n"
        "  return tailSum(n - 1, (acc + n) | 0);\n"
        "}\n"
        "function thinSelf(n, throwAt) {\n"
        "  if (n === throwAt) throw new Error('thin_' + n);\n"
        "  if (n <= 0) return 1;\n"
        "  return (thinSelf(n - 1, throwAt) + n) | 0;\n"
        "}\n"
        "function foldedClosureAndCfunc(x) {\n"
        "  const f = () => (x + 2) | 0;\n"
        "  const ks = Object.keys({ a: x, b: x + 1 }).length;\n"
        "  const st = new Error('u94_st').stack;\n"
        "  return (f() + ks + (st && st.length > 0 ? 1 : 0)) | 0;\n"
        "}\n"
        "globalThis.__u94_slim = slimFold;\n"
        "globalThis.__u94_loop = loopFold;\n"
        "globalThis.__u94_inl = inlFold;\n"
        "globalThis.__u94_wide = wideBucket;\n"
        "globalThis.__u94_throw = cleanOrThrow;\n"
        "globalThis.__u94_tail = tailSum;\n"
        "globalThis.__u94_thin = thinSelf;\n"
        "let out = [];\n"
        "let acc = 0;\n"
        "for (let i = 0; i < 64; i++) {\n"
        "  acc = (acc + slimFold(i, 3) + loopFold(5, i) + inlFold(i, i + 1)\n"
        "         + wideBucket(i, 1, 2, 3, 4, 5) + tailSum(20, i) + thinSelf(6, -1)\n"
        "         + foldedClosureAndCfunc(i)) | 0;\n"
        "}\n"
        "out.push('loop=' + acc);\n"
        "let caught = 0;\n"
        "for (let i = 0; i < 40; i++) {\n"
        "  try { caught += cleanOrThrow(i, (i & 3) === 3); } catch (e) { caught += e.message.length; }\n"
        "  try { caught += thinSelf(6, (i & 7) === 7 ? 2 : -1); } catch (e) { caught += e.message.length; }\n"
        "}\n"
        "out.push('exc=' + caught);\n"
        "out.join('|');\n";

    char ref_buf[512];
    ref_buf[0] = '\0';
    for (int mode = 0; mode < 2; mode++) {
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        char saved_jit[32];
        int had_prev = 0;
        if (prev_jit) {
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
            had_prev = 1;
        }
        if (mode == 0)
            setenv("QJS_BASELINE_JIT", "0", 1);
        JSRuntime *rt = JS_NewRuntime();
        if (mode == 0) {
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
        JSValue rv = JS_Eval(ctx, src, strlen(src), "<u94>", JS_EVAL_TYPE_GLOBAL);
        int bad = 0;
        char run_buf[512];
        run_buf[0] = '\0';
        if (JS_IsException(rv)) {
            JSValue exc = JS_GetException(ctx);
            const char *es = JS_ToCString(ctx, exc);
            fprintf(stderr, "U94 eval exception (mode=%d): %s\n", mode, es ? es : "<null>");
            if (es)
                JS_FreeCString(ctx, es);
            JS_FreeValue(ctx, exc);
            bad = 1;
        } else {
            const char *cs = JS_ToCString(ctx, rv);
            /* Also exercise direct top-level C JS_Call (non-folded tjit_try_exec entry)
             * into every compiled folded-frame, self-TCO, thin-self, and throwing function. */
            JSValue g = JS_GetGlobalObject(ctx);
            JSValue fn_slim = JS_GetPropertyStr(ctx, g, "__u94_slim");
            JSValue fn_loop = JS_GetPropertyStr(ctx, g, "__u94_loop");
            JSValue fn_inl = JS_GetPropertyStr(ctx, g, "__u94_inl");
            JSValue fn_wide = JS_GetPropertyStr(ctx, g, "__u94_wide");
            JSValue fn_thr = JS_GetPropertyStr(ctx, g, "__u94_throw");
            JSValue fn_tail = JS_GetPropertyStr(ctx, g, "__u94_tail");
            JSValue fn_thin = JS_GetPropertyStr(ctx, g, "__u94_thin");
            int32_t c_acc = 0;
            for (int k = 0; k < 48 && !bad; k++) {
                JSValue a2[2] = {JS_NewInt32(ctx, k), JS_NewInt32(ctx, 5)};
                JSValue a6[6] = {JS_NewInt32(ctx, k), JS_NewInt32(ctx, 1), JS_NewInt32(ctx, 2),
                                 JS_NewInt32(ctx, 3), JS_NewInt32(ctx, 4), JS_NewInt32(ctx, 5)};
                JSValue t2[2] = {JS_NewInt32(ctx, 25), JS_NewInt32(ctx, k)};
                JSValue th2[2] = {JS_NewInt32(ctx, 6), JS_NewInt32(ctx, (k & 7) == 7 ? 2 : -1)};
                JSValue tr2[2] = {JS_NewInt32(ctx, k), JS_NewBool(ctx, (k & 7) == 7)};
                JSValue r1 = JS_Call(ctx, fn_slim, JS_UNDEFINED, 2, a2);
                JSValue r2 = JS_Call(ctx, fn_loop, JS_UNDEFINED, 2, a2);
                JSValue r3 = JS_Call(ctx, fn_inl, JS_UNDEFINED, 2, a2);
                JSValue r4 = JS_Call(ctx, fn_wide, JS_UNDEFINED, 6, a6);
                JSValue r5 = JS_Call(ctx, fn_tail, JS_UNDEFINED, 2, t2);
                JSValue r6 = JS_Call(ctx, fn_thin, JS_UNDEFINED, 2, th2);
                JSValue r7 = JS_Call(ctx, fn_thr, JS_UNDEFINED, 2, tr2);
                int32_t v = 0;
                if (JS_IsException(r1) || JS_IsException(r2) || JS_IsException(r3) ||
                    JS_IsException(r4) || JS_IsException(r5)) {
                    bad = 1;
                } else {
                    if (JS_ToInt32(ctx, &v, r1) == 0)
                        c_acc += v;
                    if (JS_ToInt32(ctx, &v, r2) == 0)
                        c_acc += v;
                    if (JS_ToInt32(ctx, &v, r3) == 0)
                        c_acc += v;
                    if (JS_ToInt32(ctx, &v, r4) == 0)
                        c_acc += v;
                    if (JS_ToInt32(ctx, &v, r5) == 0)
                        c_acc += v;
                }
                if (JS_IsException(r6)) {
                    JSValue ex = JS_GetException(ctx);
                    JS_FreeValue(ctx, ex);
                    c_acc += 100;
                } else if (JS_ToInt32(ctx, &v, r6) == 0) {
                    c_acc += v;
                }
                if (JS_IsException(r7)) {
                    JSValue ex = JS_GetException(ctx);
                    JS_FreeValue(ctx, ex);
                    c_acc += 200;
                } else if (JS_ToInt32(ctx, &v, r7) == 0) {
                    c_acc += v;
                }
                JS_FreeValue(ctx, r1);
                JS_FreeValue(ctx, r2);
                JS_FreeValue(ctx, r3);
                JS_FreeValue(ctx, r4);
                JS_FreeValue(ctx, r5);
                JS_FreeValue(ctx, r6);
                JS_FreeValue(ctx, r7);
            }
            JS_FreeValue(ctx, fn_slim);
            JS_FreeValue(ctx, fn_loop);
            JS_FreeValue(ctx, fn_inl);
            JS_FreeValue(ctx, fn_wide);
            JS_FreeValue(ctx, fn_thr);
            JS_FreeValue(ctx, fn_tail);
            JS_FreeValue(ctx, fn_thin);
            JS_FreeValue(ctx, g);
            if (!cs) {
                bad = 1;
            } else {
                snprintf(run_buf, sizeof(run_buf), "%s|c_call=%d", cs, c_acc);
                if (mode == 0) {
                    snprintf(ref_buf, sizeof(ref_buf), "%s", run_buf);
                } else if (strcmp(run_buf, ref_buf) != 0) {
                    fprintf(stderr, "U94 mismatch:\n  jit  ='%s'\n  tier0='%s'\n", run_buf,
                            ref_buf);
                    bad = 1;
                }
                JS_FreeCString(ctx, cs);
            }
        }
        JS_FreeValue(ctx, rv);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        if (bad)
            return 1;
    }
    printf("U94 folded-frame/self-TCO/thin-self mixed C+JS entry parity: PASS\n");
    return 0;
}
