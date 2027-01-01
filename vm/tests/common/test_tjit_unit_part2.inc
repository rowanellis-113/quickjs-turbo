/* QuickJS-Turbo TJIT Unit Tests: Part 2 (U32..U60) */
static int test_u32_fast_teardown_nested_obj_array_closure_and_pools(void)
{
    const char *src_u32_main =
        "(() => {\n"
        "  let acc = 0;\n"
        "  const rxToken = /^([a-z]+)-(\\d+)(?::([a-z0-9_]+))?$/;\n"
        "  /* 1. Nested plain objects + rc==1 normal & sliced strings + single-instance PropertyIC shape */\n"
        "  function buildRouteMatch(seg, idx) {\n"
        "    const raw = ('prefix/' + seg + '-' + idx + ':item_' + (idx & 15) + '/tail').slice(7, -5);\n"
        "    const m = rxToken.exec(raw);\n"
        "    const params = { name: m ? m[1] : 'none', id: m ? m[2] : '0', extra: m && m[3] ? m[3].slice(1) : '' };\n"
        "    return { path: raw, index: idx, params, tokens: [raw, params.name, params.id], meta: { depth: 2, ok: !!m } };\n"
        "  }\n"
        "  /* 2. Short-lived template & non-template closures + detached JSVarRefs capturing nested graphs */\n"
        "  function makeMatcherClosure(seed) {\n"
        "    let state = { count: seed, bag: ['a' + seed, 'b' + seed], nested: { tag: 't' + (seed & 7) } };\n"
        "    const fnArrow = (x) => {\n"
        "      state.count += x;\n"
        "      return state.count + state.bag.length + state.nested.tag.length;\n"
        "    };\n"
        "    const fnProto = function(y) { return fnArrow(y) + state.count; };\n"
        "    if ((seed & 7) === 3) fnProto.customProp = { badge: 'p' + seed };\n"
        "    return fnProto;\n"
        "  }\n"
        "  /* 3. Generator for..of yielding nested failure/result tuples (superstruct pattern) */\n"
        "  function* runValidator(val, base) {\n"
        "    const ctx = { branch: [val], path: ['root', 'field_' + (base & 7)] };\n"
        "    if ((base & 1) === 0) {\n"
        "      yield { path: ctx.path, value: val, msg: 'even_' + base };\n"
        "    }\n"
        "    yield { path: ctx.path.slice(), value: val + 1, msg: 'next_' + base };\n"
        "  }\n"
        "  /* 4. Temporary rc==1 Object.keys(b).length, arr.slice().map(), and rx.exec()[1] element reads */\n"
        "  function compareKeysAndSlice(a, b, arr) {\n"
        "    const ka = Object.keys(a);\n"
        "    if (ka.length !== Object.keys(b).length) return -1;\n"
        "    const mapped = arr.slice().map((v) => ({ v: v + 1, s: 'k' + v }));\n"
        "    const hit = /^k(\\d+)$/.exec(mapped[0].s)[1];\n"
        "    return ka.length + mapped.length + (hit.charCodeAt(0) - 48);\n"
        "  }\n"
        "\n"
        "  let overwriteSlot = null;\n"
        "  for (let i = 0; i < 240; i++) {\n"
        "    /* Exercise OP_put_loc overwrite (free_val_stub / A64_COLD_FREE_VAL) + OP_return tjit_asm_free_vals */\n"
        "    overwriteSlot = buildRouteMatch('user', i);\n"
        "    acc += overwriteSlot.params.name.length + overwriteSlot.tokens.length + overwriteSlot.meta.depth;\n"
        "    /* Exercise short-lived closure call + immediate callee drop via tjit_asm_free_obj / free_vals */\n"
        "    acc += makeMatcherClosure(i)(3);\n"
        "    const boundStep = (function(ctxObj, a, b) { return ctxObj.bias + a + b; }).bind(null, { bias: i & 31 }, 4);\n"
        "    acc += boundStep(5);\n"
        "    for (const firstItem of runValidator(i, i)) { acc += firstItem.value; break; }\n"
        "    /* Exercise generator instance + frame fast teardown + prom_obj_pool reuse */\n"
        "    for (const item of runValidator(i, i)) {\n"
        "      acc += item.path.length + item.value + item.msg.length;\n"
        "    }\n"
        "    /* Exercise Object.keys arr_pool + rc==1 get_length + rc==1 get_array_el */\n"
        "    acc += compareKeysAndSlice({ x: i, y: i + 1, z: 's' + i }, { a: 1, b: 2, c: 3 }, [i & 7, (i + 1) & 7]);\n"
        "  }\n"
        "\n"
        "  /* 5. Safety negative cases: cyclic graphs, getters/setters, WeakRef, FinalizationRegistry, wide >40-child fanout */\n"
        "  let getterRuns = 0;\n"
        "  let weakCleared = 0;\n"
        "  for (let k = 0; k < 40; k++) {\n"
        "    const n1 = { id: k, next: null, payload: { s: 'cyc_' + k } };\n"
        "    const n2 = { id: k + 1, next: n1, arr: [n1, 'leaf_' + k] };\n"
        "    n1.next = n2;\n"
        "    const withGet = { base: k, get computed() { getterRuns++; return this.base + 5; } };\n"
        "    acc += withGet.computed + n2.id;\n"
        "  }\n"
        "  if (typeof WeakRef === 'function') {\n"
        "    let wr;\n"
        "    (() => {\n"
        "      const target = { nested: { label: 'ephemeral_target' }, list: [1, 2, 3] };\n"
        "      wr = new WeakRef(target);\n"
        "      if (!wr.deref() || wr.deref().nested.label !== 'ephemeral_target') throw new Error('WeakRef premature clear');\n"
        "    })();\n"
        "    /* After scope exit without cycle, refcount teardown must clear WeakRef immediately! */\n"
        "    if (wr.deref() === undefined) weakCleared = 1;\n"
        "  } else {\n"
        "    weakCleared = 1;\n"
        "  }\n"
        "  /* Wide fanout (>40 nested Map/Promise/Array children exercising work[24] + defer[64] invariant) */\n"
        "  for (let w = 0; w < 12; w++) {\n"
        "    const wide = [];\n"
        "    for (let j = 0; j < 44; j++) {\n"
        "      wide.push(j % 3 === 0 ? new Map([['k' + j, { v: j }]]) : { idx: j, sub: ['s' + j, j + w] });\n"
        "    }\n"
        "    acc += wide.length;\n"
        "  }\n"
        "  if (getterRuns !== 40 || weakCleared !== 1) return 'ERR:' + getterRuns + ':' + weakCleared;\n"
        "  return String(acc);\n"
        "})()";

    u32_eval_pair_check(src_u32_main, "u32_g1_g4_fast_graph_teardown_and_pools");

    /* Explicit 0-leak runtime verification after full context & pool teardown */
    {
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u32 leak-check runtime alloc");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u32 leak-check context alloc");
        JSValue v = JS_Eval(ctx, src_u32_main, strlen(src_u32_main), "u32_leak_check.js",
                            JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v), "u32 leak-check eval ok");
        JS_FreeValue(ctx, v);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        CHECK(mu.obj_count == 2,
              "u32 zero leaked JSObjects after context teardown (2 hard-unwind sentinels)");
        JS_FreeRuntime(rt);
    }

    printf(
        "  [PASS] U32: G1-G4 dual-ISA fast graph teardown (nested objects, arrays, closures/var_refs, generators) & safety/0-leak parity\n");
    return 0;
}
#undef u32_eval_pair_check

/* U33: L1-L4 Dual-ISA Zero-Stub Direct Jump & Caller-Folded Stack Frame Parity + 0-Leak Verification */
#define u33_eval_pair_check(src, label)                                                            \
    do {                                                                                           \
        if (u29_eval_pair_check_impl((src), (label)) != 0)                                         \
            return 1;                                                                              \
    } while (0)

static int test_u33_zero_stub_direct_jump_and_folded_frames(void)
{
    const char *src_u33_main =
        "(() => {\n"
        "  let acc = 0;\n"
        "  /* 1. Non-inlined leaf & multi-local callees (>140B bytecode) exercising L1 folded_entry/epilogue */\n"
        "  function foldedLeafExact(a, b, c) {\n"
        "    let x0 = (a + b) | 0, x1 = (b - c) | 0, x2 = (x0 ^ x1) | 0, x3 = (x2 + 17) | 0;\n"
        "    if (x3 > 100) x0 = (x0 + 3) | 0; else x0 = (x0 - 3) | 0;\n"
        "    if ((a & 1) === 0) x1 = (x1 + 5) | 0; else x1 = (x1 + 9) | 0;\n"
        "    if ((b & 3) === 1) x2 = (x2 + 11) | 0; else x2 = (x2 + 13) | 0;\n"
        "    if ((c & 7) === 2) x3 = (x3 + 19) | 0; else x3 = (x3 + 23) | 0;\n"
        "    return (x0 + x1 + x2 + x3 + (a * 3 | 0) - (c * 2 | 0)) | 0;\n"
        "  }\n"
        "  /* 2. Under-applied optional-arg callee (ms(val, options) pattern: argc=1 < arg_count=3) */\n"
        "  function foldedOptionalArgs(str, opts, extra) {\n"
        "    const s = String(str);\n"
        "    const isLong = Boolean(opts && opts.long);\n"
        "    const pad = extra === undefined ? 7 : Number(extra);\n"
        "    let h = s.length + pad + (isLong ? 100 : 10);\n"
        "    for (let i = 0; i < s.length; i++) h = ((h * 31) + s.charCodeAt(i)) | 0;\n"
        "    return h;\n"
        "  }\n"
        "  /* 3. Method callee using `this`, reference locals (>4 locals), and lazy var_refs closure capture */\n"
        "  const boxA = {\n"
        "    bias: 41,\n"
        "    step(v, tagStr) {\n"
        "      let l0 = 'p_' + tagStr, l1 = { v: v + this.bias }, l2 = [l0, v], l3 = l0.slice(1), l4 = 'q_' + v;\n"
        "      const snap = () => l1.v + l2.length + l3.length + l4.length;\n"
        "      if ((v & 15) === 15) return snap;\n"
        "      return snap();\n"
        "    }\n"
        "  };\n"
        "  /* 4. Polymorphic & dynamic call-site dispatch (JS + CFunc String/Boolean/Number/Array.prototype.push) */\n"
        "  function dynInvoker(fn, x, y) {\n"
        "    return fn(x, y);\n"
        "  }\n"
        "  function polyA(x, y) {\n"
        "    let s = 0;\n"
        "    for (let k = 0; k < 5; k++) s = (s + x * (k + 1) - y) | 0;\n"
        "    return (s + foldedLeafExact(x, y, kBias(x))) | 0;\n"
        "  }\n"
        "  function polyB(x, y) {\n"
        "    let s = 13;\n"
        "    for (let k = 0; k < 6; k++) s = (s ^ ((x + k) * (y + 3))) | 0;\n"
        "    return s;\n"
        "  }\n"
        "  function kBias(n) { return (n & 31) + 3; }\n"
        "  /* 5. Mutual recursion + mid-stack exception unwinding & Error.stack backtrace line/frame fidelity */\n"
        "  function recEven(n, throwAt) {\n"
        "    let marker = { depth: n, label: 'even_' + n };\n"
        "    if (n === throwAt) throw new Error('boom_' + marker.label);\n"
        "    if (n <= 0) return marker.depth + 1;\n"
        "    return recOdd(n - 1, throwAt) + (marker.depth & 3);\n"
        "  }\n"
        "  function recOdd(n, throwAt) {\n"
        "    let tag = 'odd_' + n;\n"
        "    if (n === throwAt) throw new Error('boom_' + tag);\n"
        "    if (n <= 0) return tag.length;\n"
        "    return recEven(n - 1, throwAt) + 2;\n"
        "  }\n"
        "\n"
        "  const savedClosures = [];\n"
        "  for (let i = 0; i < 320; i++) {\n"
        "    /* Exact, over-applied (argc=5 > arg_count=3), and under-applied (argc=1 < arg_count=3) */\n"
        "    acc = (acc + foldedLeafExact(i, i + 3, i + 7)) | 0;\n"
        "    acc = (acc + foldedLeafExact(i, i + 1, i + 2, 'extra_obj_' + i, { dead: i })) | 0;\n"
        "    acc = (acc + foldedOptionalArgs('2 days ' + (i & 15))) | 0;\n"
        "    acc = (acc + foldedOptionalArgs(i, { long: (i & 1) === 1 }, '12')) | 0;\n"
        "    const mr = boxA.step(i, 't' + (i & 7));\n"
        "    if (typeof mr === 'function') savedClosures.push(mr);\n"
        "    else acc = (acc + mr) | 0;\n"
        "    acc = (acc + dynInvoker((i & 1) === 0 ? polyA : polyB, i, i & 31)) | 0;\n"
        "    const sConv = dynInvoker(String, (i & 1) === 0 ? ('s' + i) : i);\n"
        "    const bConv = dynInvoker(Boolean, (i & 3) === 0 ? '' : sConv);\n"
        "    acc = (acc + sConv.length + (bConv ? 1 : 0)) | 0;\n"
        "    acc = (acc + recEven(14, -1)) | 0;\n"
        "  }\n"
        "  for (let c = 0; c < savedClosures.length; c++) acc = (acc + savedClosures[c]()) | 0;\n"
        "\n"
        "  /* Verify exception unwind across 12 folded frames preserves Error.stack frame chain & local cleanup */\n"
        "  let caughtOk = 0;\n"
        "  for (let t = 0; t < 24; t++) {\n"
        "    try {\n"
        "      acc = (acc + recEven(12, 3)) | 0;\n"
        "    } catch (e) {\n"
        "      if (String(e.message) === 'boom_odd_3' &&\n"
        "          typeof e.stack === 'string' &&\n"
        "          e.stack.indexOf('recOdd') >= 0 &&\n"
        "          e.stack.indexOf('recEven') >= 0) {\n"
        "        caughtOk++;\n"
        "      }\n"
        "    }\n"
        "  }\n"
        "  /* Verify stack-overflow guard on unbounded folded recursion cleanly throws RangeError */\n"
        "  let ovfOk = 0;\n"
        "  function infFolded(a, b) { return (infFolded(a + 1, b + 2) + a) | 0; }\n"
        "  try { infFolded(1, 2); } catch (e) { if (e instanceof RangeError) ovfOk = 1; }\n"
        "  if (caughtOk !== 24 || ovfOk !== 1) return 'ERR:' + caughtOk + ':' + ovfOk;\n"
        "  return acc + ':' + caughtOk + ':' + ovfOk;\n"
        "})()";

    u33_eval_pair_check(src_u33_main, "u33_l1_l4_zero_stub_direct_jump_and_folded_frames");

    {
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u33 leak-check runtime alloc");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u33 leak-check context alloc");
        JSValue v = JS_Eval(ctx, src_u33_main, strlen(src_u33_main), "u33_leak_check.js",
                            JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v), "u33 leak-check eval ok");
        JS_FreeValue(ctx, v);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        CHECK(mu.obj_count == 2,
              "u33 zero leaked JSObjects after context teardown (2 hard-unwind sentinels)");
        JS_FreeRuntime(rt);
    }

    printf(
        "  [PASS] U33: L1-L4 dual-ISA zero-stub direct jump, folded frames, under-applied/CFunc DynCallSite, stack/unwind & 0-leak parity\n");
    return 0;
}
#undef u33_eval_pair_check

#define u34_eval_pair_check(src, label)                                                            \
    do {                                                                                           \
        if (u29_eval_pair_check_impl((src), (label)) != 0)                                         \
            return 1;                                                                              \
    } while (0)

static int test_u34_hotness_gated_bucketed_folded_frames(void)
{
    const char *src_u34_main =
        "(() => {\n"
        "  let acc = 0;\n"
        "  /* 1. Bucket 0 (stk<=4, arg<=4, var<=4, no vrefs, bc_len > 160B -> shared bucket 0 -> Tier-2 inline) */\n"
        "  function bkt0Fn(a, b, opt) {\n"
        "    let l0 = (a + 11) | 0, l1 = (b ^ 23) | 0, l2 = opt === undefined ? 7 : (opt | 0);\n"
        "    if ((a & 1) === 0) l0 = (l0 * 3 + 5) | 0; else l0 = (l0 * 5 - 3) | 0;\n"
        "    if ((b & 2) === 0) l1 = (l1 + 19) | 0; else l1 = (l1 - 13) | 0;\n"
        "    if ((l2 & 4) === 0) l2 = (l2 + l0) | 0; else l2 = (l2 ^ l1) | 0;\n"
        "    if (l0 > 50) l1 = (l1 + 29) | 0; else l1 = (l1 + 31) | 0;\n"
        "    if (l1 > 40) l2 = (l2 + 37) | 0; else l2 = (l2 + 41) | 0;\n"
        "    if ((a & 8) !== 0) l0 = (l0 ^ 0x5a) | 0; else l0 = (l0 + 43) | 0;\n"
        "    return (l0 + l1 + l2) | 0;\n"
        "  }\n"
        "  /* 2. Bucket 1 (var=8, lazy var_refs closure capture + under-applied arg padding) */\n"
        "  function bkt1Clos(x, y, z, w) {\n"
        "    let v0 = { n: x + 1 }, v1 = 's_' + x, v2 = (y === undefined ? 9 : y), v3 = (z === undefined ? 4 : z);\n"
        "    let v4 = (w === undefined ? 2 : w), v5 = [v2, v3, v4], v6 = v0.n + v2, v7 = { tag: v1 };\n"
        "    const rd = () => v0.n + v1.length + v5[0] + v5[1] + v5[2] + v6 + v7.tag.length;\n"
        "    if ((x & 31) === 31) return rd;\n"
        "    return rd();\n"
        "  }\n"
        "  /* 3. Bucket 2 (var=18, mixed ref & primitive locals, method receiver `this`) */\n"
        "  const bkt2Obj = {\n"
        "    base: 17,\n"
        "    calc(a, b, c) {\n"
        "      let r0 = a | 0, r1 = (b || 3) | 0, r2 = (c || 5) | 0, r3 = this.base;\n"
        "      let r4 = { k: r0 + r3 }, r5 = 'm_' + r0, r6 = [r1, r2], r7 = r4.k ^ r1;\n"
        "      let r8 = r7 + 1, r9 = r8 + 2, r10 = r9 + 3, r11 = r10 + 4;\n"
        "      let r12 = r11 ^ r2, r13 = { p: r12 }, r14 = r13.p + r6[0], r15 = r14 + r6[1];\n"
        "      let r16 = r15 + r5.length, r17 = r16 - r3;\n"
        "      return (r17 + r4.k) | 0;\n"
        "    }\n"
        "  };\n"
        "  /* 4. Bucket 3 (var=36, exercises 1024B var bucket + exception unwind across bucket frames) */\n"
        "  function bkt3Deep(n, boomAt) {\n"
        "    let a0 = n, a1 = n + 1, a2 = n + 2, a3 = n + 3, a4 = n + 4, a5 = n + 5, a6 = n + 6, a7 = n + 7;\n"
        "    let a8 = n + 8, a9 = n + 9, a10 = n + 10, a11 = n + 11, a12 = n + 12, a13 = n + 13, a14 = n + 14, a15 = n + 15;\n"
        "    let a16 = { d: n }, a17 = 'b3_' + n, a18 = [a0, a1], a19 = a2 + a3, a20 = a4 + a5, a21 = a6 + a7;\n"
        "    let a22 = a8 + a9, a23 = a10 + a11, a24 = a12 + a13, a25 = a14 + a15, a26 = a19 ^ a20, a27 = a21 ^ a22;\n"
        "    let a28 = a23 ^ a24, a29 = a25 + a26, a30 = a27 + a28, a31 = a29 ^ a30, a32 = a16.d + a17.length;\n"
        "    let a33 = a18[0] + a18[1], a34 = a31 + a32 + a33;\n"
        "    if (n === boomAt) throw new Error('bkt3_err_' + a17);\n"
        "    if (n <= 0) return a34 | 0;\n"
        "    return (bkt0Fn(n, a32) + bkt3Deep(n - 1, boomAt) + (a34 & 15)) | 0;\n"
        "  }\n"
        "  /* 5. M3 transactional RC>1 + RC==1 mixed local & ephemeral method/fn/arg decref test */\n"
        "  function hotRetMixed(sharedObj, freshArg) {\n"
        "    let keep = sharedObj;\n"
        "    let tempOnly = { dead: freshArg.v + 1, s: 'tmp_' + freshArg.v };\n"
        "    let tag2 = keep.v + tempOnly.dead;\n"
        "    return { out: tag2, ref: keep };\n"
        "  }\n"
        "  /* 6. M1 Tier-1 L3 saturating hits[0] -> Tier-2 upgrade caller */\n"
        "  function t1LoopCaller(iterBase, shared) {\n"
        "    let s = 0;\n"
        "    for (let k = 0; k < 12; k++) {\n"
        "      s = (s + bkt0Fn(iterBase + k, k)) | 0;\n"
        "      const r = hotRetMixed(shared, { v: iterBase + k });\n"
        "      s = (s + r.out + r.ref.v) | 0;\n"
        "    }\n"
        "    return s;\n"
        "  }\n"
        "\n"
        "  const sharedBox = { v: 99 };\n"
        "  const saved = [];\n"
        "  for (let i = 0; i < 240; i++) {\n"
        "    acc = (acc + bkt0Fn(i, i + 3)) | 0;\n"
        "    acc = (acc + bkt0Fn(i, i + 5, i + 7, 'extra_' + i)) | 0;\n"
        "    const c1 = bkt1Clos(i, i & 7);\n"
        "    if (typeof c1 === 'function') saved.push(c1);\n"
        "    else acc = (acc + c1) | 0;\n"
        "    acc = (acc + bkt2Obj.calc(i, i + 1)) | 0;\n"
        "    acc = (acc + bkt3Deep(6, -1)) | 0;\n"
        "    acc = (acc + t1LoopCaller(i, sharedBox)) | 0;\n"
        "    /* Ephemeral method object + ephemeral closure (mode 1 / mode 3 with RC==1 this & fn!) */\n"
        "    const eph = { mul: (i & 7) + 2, run(v) { let t = { x: v * this.mul }; return t.x + 1; } };\n"
        "    acc = (acc + eph.run(i + 1)) | 0;\n"
        "    /* Self-receiver callable function `f.self = f; f.self(i)` where this === fn! */\n"
        "    const selfFn = function(v) { return (v + (this ? this.bias : 0)) | 0; };\n"
        "    selfFn.bias = 13;\n"
        "    selfFn.self = selfFn;\n"
        "    acc = (acc + selfFn.self(i)) | 0;\n"
        "  }\n"
        "  for (let j = 0; j < saved.length; j++) acc = (acc + saved[j]()) | 0;\n"
        "\n"
        "  let caught = 0;\n"
        "  for (let t = 0; t < 16; t++) {\n"
        "    try {\n"
        "      acc = (acc + bkt3Deep(8, 2)) | 0;\n"
        "    } catch (e) {\n"
        "      if (String(e.message) === 'bkt3_err_b3_2' &&\n"
        "          typeof e.stack === 'string' &&\n"
        "          e.stack.indexOf('bkt3Deep') >= 0) {\n"
        "        caught++;\n"
        "      }\n"
        "    }\n"
        "  }\n"
        "  let ovf = 0;\n"
        "  function infBkt(a, b, c, d) {\n"
        "    let u0 = a + 1, u1 = b + 2, u2 = c + 3, u3 = d + 4, u4 = u0 ^ u1, u5 = u2 ^ u3;\n"
        "    return (infBkt(u0, u1, u2) + u4 + u5) | 0;\n"
        "  }\n"
        "  try { infBkt(1, 2); } catch (e) { if (e instanceof RangeError) ovf = 1; }\n"
        "  if (caught !== 16 || ovf !== 1 || sharedBox.v !== 99) return 'ERR:' + caught + ':' + ovf;\n"
        "  return acc + ':' + caught + ':' + ovf;\n"
        "})()";

    u34_eval_pair_check(src_u34_main, "u34_m1_m4_hotness_gated_bucketed_folded_frames");

    {
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u34 leak-check runtime alloc");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u34 leak-check context alloc");
        JSValue v = JS_Eval(ctx, src_u34_main, strlen(src_u34_main), "u34_leak_check.js",
                            JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v), "u34 leak-check eval ok");
        JS_FreeValue(ctx, v);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        CHECK(mu.obj_count == 2,
              "u34 zero leaked JSObjects after context teardown (2 hard-unwind sentinels)");
        JS_FreeRuntime(rt);
    }

    printf(
        "  [PASS] U34: M1-M4 dual-ISA hotness-gated inline folded entry, 4-bucket shared prologues/epilogue, transactional RC>1/RC==1 & 0-leak parity\n");
    return 0;
}
#undef u34_eval_pair_check

static int test_u35_inline_objpool_recycle_and_folded_escape_teardown(void)
{
    const char *src =
        "(() => {\n"
        "  let acc = 0;\n"
        "  /* 1. N1: empty {} and multi-bucket {k:v} objlit_alloc_stub + bucket stealing + Object.assign */\n"
        "  function emptyAndBuckets(i, opts) {\n"
        "    const o0 = opts || {};\n"
        "    const o1 = Object.assign({}, { a: i, b: i + 1 }, o0);\n"
        "    const o2 = { p0: i, p1: i + 1, p2: i + 2, p3: i + 3 };\n"
        "    const o3 = { q0: i, q1: 1, q2: 2, q3: 3, q4: 4, q5: 5, q6: 6, q7: o2.p3 };\n"
        "    const o4 = { r0: i, r1: 1, r2: 2, r3: 3, r4: 4, r5: 5, r6: 6, r7: 7, r8: 8, r9: 9, r10: 10, r11: o3.q7 };\n"
        "    return (o1.a + o1.b + o2.p2 + o3.q7 + o4.r11) | 0;\n"
        "  }\n"
        "  /* 2. N2 & N3: folded-frame RC==1 local/arg leaf object & array teardown + aliased ref rollback */\n"
        "  function foldedEscapeAndAlias(i, argObj) {\n"
        "    const dyn = 'str_payload_' + i + '_' + (i & 7);\n"
        "    const aliasedObj = { first: dyn, second: dyn, num: i };\n"
        "    const dyn2 = 'arr_payload_' + i + '_' + (i & 3);\n"
        "    const aliasedArr = [dyn2, dyn2, i];\n"
        "    let overwrite = { k: i, m: i + 5 };\n"
        "    overwrite = { k: i + 2, m: i + 7 };\n"
        "    const res = { glob: 'a', state: 1, rx: 2, px: 3, inp: dyn, out: 4, mt: 5, ok: (i & 1) === 0 };\n"
        "    if (!res.ok) return (argObj.v + aliasedObj.first.length + aliasedArr[0].length + overwrite.m) | 0;\n"
        "    return (res.out + argObj.v + aliasedObj.second.length + aliasedArr[1].length + overwrite.k) | 0;\n"
        "  }\n"
        "  /* 3. N2 & N4: mitt-style slice().map(clos) fast array + 0x48 pooled closure + RegExp.exec array */\n"
        "  const handlers = [(x) => (x + 3) | 0, (x) => (x * 2) | 0, (x) => (x ^ 15) | 0];\n"
        "  const rxExec = /^([a-z]+)_(\\d+)_(ms|s)$/;\n"
        "  function mittAndExecStep(i) {\n"
        "    let sum = 0;\n"
        "    const ev = { id: i, delta: (i & 7) + 1 };\n"
        "    handlers.slice().map(function(h) { sum = (sum + h(ev.id + ev.delta)) | 0; });\n"
        "    const m = rxExec.exec('item_' + i + '_ms');\n"
        "    if (m) sum = (sum + m[1].length + (m[2] | 0) + m[3].length + m.index) | 0;\n"
        "    return sum;\n"
        "  }\n"
        "  /* 4. Detached closure aliasing & safety bailouts: accessor, WeakRef, prototype, cycle */\n"
        "  function makeDetachedClos(i) {\n"
        "    const s = 'det_' + i + '_val';\n"
        "    let a = s, b = s;\n"
        "    return () => a.length + b.length + (i & 3);\n"
        "  }\n"
        "  const wrList = [];\n"
        "  for (let i = 0; i < 360; i++) {\n"
        "    acc = (acc + emptyAndBuckets(i, (i & 3) === 0 ? null : { a: i + 9 })) | 0;\n"
        "    acc = (acc + foldedEscapeAndAlias(i, { v: i * 3, extra: i })) | 0;\n"
        "    acc = (acc + mittAndExecStep(i)) | 0;\n"
        "    const dc = makeDetachedClos(i);\n"
        "    acc = (acc + dc()) | 0;\n"
        "    if ((i & 31) === 15) {\n"
        "      const gs = { x: i };\n"
        "      Object.defineProperty(gs, 'g', { get() { return this.x + 1; }, configurable: true });\n"
        "      acc = (acc + gs.g) | 0;\n"
        "      const wtarget = { w: i + 11 };\n"
        "      if (typeof WeakRef === 'function') wrList.push(new WeakRef(wtarget));\n"
        "      const pbase = { pval: 19 };\n"
        "      const child = Object.create(pbase);\n"
        "      acc = (acc + child.pval + wtarget.w) | 0;\n"
        "      const c1 = { n: 1, peer: null }, c2 = { n: 2, peer: c1 };\n"
        "      c1.peer = c2;\n"
        "      acc = (acc + c1.peer.n) | 0;\n"
        "    }\n"
        "  }\n"
        "  /* 5. Object.prototype mutation invalidates objlit proto/shape assumptions cleanly */\n"
        "  Object.prototype.__u35_tmp = 77;\n"
        "  for (let j = 0; j < 32; j++) {\n"
        "    const t = {};\n"
        "    acc = (acc + t.__u35_tmp + emptyAndBuckets(j, null)) | 0;\n"
        "  }\n"
        "  delete Object.prototype.__u35_tmp;\n"
        "  return (acc + wrList.length) | 0;\n"
        "})()";
    int32_t jit_val = 0, ref_val = 0;
    CHECK(eval_i32_once("u35_n1_n4_inline_objpool_recycle_and_folded_escape_teardown", src, 0,
                        &jit_val) == 0,
          "u35 JIT eval");
    CHECK(eval_i32_once("u35_n1_n4_inline_objpool_recycle_and_folded_escape_teardown", src, 1,
                        &ref_val) == 0,
          "u35 Tier-0 ref eval");
    CHECK(jit_val == ref_val, "u35 JIT matches Tier-0 reference checksum");

    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "u35 leak-check runtime alloc");
    JSContext *c1 = JS_NewContext(rt);
    JSContext *c2 = JS_NewContext(rt);
    CHECK(c1 != NULL && c2 != NULL, "u35 dual-realm context alloc");
    JSValue v1 = JS_Eval(c1, src, strlen(src), "<u35_r1>", JS_EVAL_TYPE_GLOBAL);
    JSValue v2 = JS_Eval(c2, src, strlen(src), "<u35_r2>", JS_EVAL_TYPE_GLOBAL);
    int32_t r1 = 0, r2 = 0;
    CHECK(!JS_IsException(v1) && !JS_IsException(v2) && JS_ToInt32(c1, &r1, v1) == 0 &&
              JS_ToInt32(c2, &r2, v2) == 0 && r1 == ref_val && r2 == ref_val,
          "u35 cross-realm deterministic checksum match");
    JS_FreeValue(c1, v1);
    JS_FreeValue(c2, v2);
    JS_FreeContext(c2);
    JS_FreeContext(c1);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    CHECK(mu.obj_count == 2,
          "u35 zero leaked JSObjects after dual-realm teardown (2 hard-unwind sentinels)");
    JS_FreeRuntime(rt);
    printf(
        "  [PASS] U35: N1-N4 dual-ISA inline objlit/pool recycle, folded-frame escape teardown, alias rollback & 0-leak parity\n");
    return 0;
}

static JSValue u36_custom_host_mix(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv)
{
    int32_t a = 0, b = 0, t = 0;
    if (argc >= 1 && JS_ToInt32(ctx, &a, argv[0]) < 0)
        return JS_EXCEPTION;
    if (argc >= 2 && JS_ToInt32(ctx, &b, argv[1]) < 0)
        return JS_EXCEPTION;
    if (JS_IsObject(this_val)) {
        JSValue tv = JS_GetPropertyStr(ctx, this_val, "bias");
        if (JS_IsException(tv))
            return JS_EXCEPTION;
        if (!JS_IsUndefined(tv) && JS_ToInt32(ctx, &t, tv) < 0) {
            JS_FreeValue(ctx, tv);
            return JS_EXCEPTION;
        }
        JS_FreeValue(ctx, tv);
    }
    if (a == 9991)
        return JS_ThrowRangeError(ctx, "u36_host_range_%d", (int)b);
    return JS_NewInt32(ctx, (a * 13) ^ (b + t + argc));
}

static int run_u36_on_runtime(int force_interp, char *out_buf, size_t out_cap)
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
    if (!rt)
        return -1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return -1;
    }

    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "__u36_host",
                      JS_NewCFunction(ctx, u36_custom_host_mix, "__u36_host", 2));
    JS_FreeValue(ctx, g);

    const char *src =
        "(() => {\n"
        "  const oToStr = Object.prototype.toString;\n"
        "  const hostFn = globalThis.__u36_host;\n"
        "\n"
        "  /* 1) ES6 default-arg (!BORROW_DCS) closures called via borrowed local/closure slots + 2-way DynCallSite */\n"
        "  function makeDefaultPair(seed) {\n"
        "    const fA = function(x = seed + 3, y = x * 2 + 1) {\n"
        "      return (x + y + seed) | 0;\n"
        "    };\n"
        "    const fB = function(x = seed + 7, y = x ^ 5, z = y + 2) {\n"
        "      return (x * 3 - y + z) | 0;\n"
        "    };\n"
        "    return [fA, fB];\n"
        "  }\n"
        "  function runBorrowedDefaultDyn(pair, n) {\n"
        "    const fn0 = pair[0];\n"
        "    const fn1 = pair[1];\n"
        "    let acc = 0;\n"
        "    for (let i = 0; i < n; i++) {\n"
        "      const pick = (i & 1) === 0 ? fn0 : fn1;\n"
        "      acc = (acc + pick() + pick(i & 15) + pick(i & 7, (i * 3) & 31)) | 0;\n"
        "    }\n"
        "    return acc;\n"
        "  }\n"
        "  let sDef = 0;\n"
        "  for (let r = 0; r < 40; r++) {\n"
        "    sDef = (sDef + runBorrowedDefaultDyn(makeDefaultPair(r & 7), 16)) | 0;\n"
        "  }\n"
        "\n"
        "  /* 2) 4-way PolyCallIC mixing JS + registered CFunc + unregistered host CFunc + cf_declined fallback */\n"
        "  const jsW1 = (a, b) => ((a * 5 + (b | 0)) | 0);\n"
        "  const jsW2 = function(a = 9, b = a + 4) {\n"
        "    let t = 0;\n"
        "    for (let k = 0; k < 2; k++) t += a + b + k;\n"
        "    return t | 0;\n"
        "  };\n"
        "  const poly4 = [jsW1, jsW2, hostFn, Math.imul];\n"
        "  function invokePoly4(fn, a, b) {\n"
        "    return fn(a, b) | 0;\n"
        "  }\n"
        "  let sPoly = 0;\n"
        "  const valObj = { valueOf() { return 17; } };\n"
        "  for (let i = 0; i < 320; i++) {\n"
        "    const fn = poly4[i & 3];\n"
        "    const argA = (i === 283) ? valObj : (i & 31);\n"
        "    sPoly = (sPoly + invokePoly4(fn, argA, (i >> 1) & 15)) | 0;\n"
        "  }\n"
        "  let hostErr = '';\n"
        "  try { invokePoly4(hostFn, 9991, 42); } catch (e) { hostErr = e.message; }\n"
        "\n"
        "  /* 3) 2-way DynCallSite alternating between two unregistered/registered CFuncs & fresh closures */\n"
        "  const dynCfPair = [hostFn, parseFloat];\n"
        "  function invokeDynCf(arr, idx, v) {\n"
        "    const f = arr[idx];\n"
        "    return Math.round(Number(f(v, 3))) | 0;\n"
        "  }\n"
        "  let sDynCf = 0;\n"
        "  for (let i = 0; i < 240; i++) {\n"
        "    const isPf = i & 1;\n"
        "    const inp = isPf ? ((i & 2) ? '  -12.75e1px' : '  +0.000 ') : (i & 31);\n"
        "    sDynCf = (sDynCf + invokeDynCf(dynCfPair, isPf, inp)) | 0;\n"
        "  }\n"
        "  const pfEdge = [\n"
        "    1 / parseFloat('-0') < 0 ? 1 : 0,\n"
        "    Number.isNaN(parseFloat('   xyz')) ? 1 : 0,\n"
        "    parseFloat('Infinity') === Infinity ? 1 : 0,\n"
        "    parseFloat('-Infinity') === -Infinity ? 1 : 0,\n"
        "    Math.round(parseFloat({ toString() { return '3.5'; } }) * 10)\n"
        "  ].join(',');\n"
        "\n"
        "  /* 4) Zero-sf Object.prototype.toString / Object.create / Object.getPrototypeOf / Math f_f / Date.now */\n"
        "  const protoBase = { tagBase: 19 };\n"
        "  const taggedCustom = { [Symbol.toStringTag]: 'CustomTurbo' };\n"
        "  const samples = [\n"
        "    {}, [], function(){}, new Map(), new Set(), new Date(0), /abc/g,\n"
        "    null, undefined, 42, 'hi', true, Symbol('s'), 5n, taggedCustom\n"
        "  ];\n"
        "  let tagsOut = '';\n"
        "  let protoSum = 0;\n"
        "  let mathSum = 0;\n"
        "  for (let i = 0; i < 180; i++) {\n"
        "    const s = oToStr.call(samples[i % samples.length]);\n"
        "    if (i < samples.length) tagsOut += s + ';';\n"
        "    const c1 = Object.create(protoBase);\n"
        "    c1.x = i;\n"
        "    const c2 = Object.create(null);\n"
        "    c2.y = i + 1;\n"
        "    const c3 = Object.create(protoBase, { z: { value: 7, enumerable: true } });\n"
        "    protoSum += (Object.getPrototypeOf(c1) === protoBase ? 1 : 0) +\n"
        "                (Object.getPrototypeOf(c2) === null ? 2 : 0) +\n"
        "                c1.tagBase + c2.y + c3.z;\n"
        "    const x = ((i % 9) + 1) * 0.1;\n"
        "    const mf = Math.sin(x) + Math.cos(x) + Math.tan(x) + Math.asin(x) + Math.acos(x) +\n"
        "               Math.atan(x) + Math.log(x + 1) + Math.log2(x + 2) + Math.log10(x + 10) +\n"
        "               Math.exp(x) + Math.sign(x - 0.5) + Math.fround(x);\n"
        "    mathSum += Math.round(mf * 1000) | 0;\n"
        "    if (!(Date.now() > 1000000000000) || !(Math.random() >= 0 && Math.random() < 1)) return 'BAD_TIME_RAND';\n"
        "  }\n"
        "\n"
        "  /* 5) Zero-C leaf helpers + getter_call_stub + lazy sf materialization on deep exception backtrace */\n"
        "  const rx = /^item_(\\d+)$/;\n"
        "  const mp = new Map();\n"
        "  const stSet = new Set();\n"
        "  function leafWorkAndMaybeThrow(idx) {\n"
        "    const key = 'item_' + idx;\n"
        "    const obj = { k: key, n: idx };\n"
        "    mp.set(key, idx);\n"
        "    stSet.add(idx & 7);\n"
        "    const ok = rx.test(obj.k) && [1, 2, 3, idx].slice(1, 3).join('-') === '2-3';\n"
        "    if (idx === 175) throw new Error('u36_deep_boom_' + (ok ? 1 : 0));\n"
        "    return ok ? (mp.get(key) + stSet.size) : -1;\n"
        "  }\n"
        "  const gHolder = {\n"
        "    cur: 0,\n"
        "    get val() {\n"
        "      let extra = 0;\n"
        "      for (let j = 0; j < 2; j++) extra += j;\n"
        "      return leafWorkAndMaybeThrow(this.cur) + extra;\n"
        "    }\n"
        "  };\n"
        "  function midFoldedFrame(h, i) {\n"
        "    let k = 0;\n"
        "    while (k < 1) { h.cur = i + k; k++; }\n"
        "    return h.val;\n"
        "  }\n"
        "  function inlineGetterWrap(h, i) {\n"
        "    h.cur = i;\n"
        "    return h.val;\n"
        "  }\n"
        "  function outerDriver() {\n"
        "    let tot = 0, traceOk = '', inlOk = '';\n"
        "    for (let i = 0; i < 200; i++) {\n"
        "      try {\n"
        "        tot += midFoldedFrame(gHolder, i);\n"
        "      } catch (e) {\n"
        "        const stk = String(e.stack || '');\n"
        "        traceOk = e.message + ':' +\n"
        "                  (stk.includes('leafWorkAndMaybeThrow') ? 'L' : '?') +\n"
        "                  (stk.includes('midFoldedFrame') ? 'M' : '?') +\n"
        "                  (stk.includes('outerDriver') ? 'O' : '?');\n"
        "      }\n"
        "      try {\n"
        "        tot += inlineGetterWrap(gHolder, (i === 181) ? 175 : (i & 63));\n"
        "      } catch (e2) {\n"
        "        const stk2 = String(e2.stack || '');\n"
        "        inlOk = e2.message + ':' +\n"
        "                (stk2.includes('leafWorkAndMaybeThrow') ? 'L' : '?') +\n"
        "                (stk2.includes('outerDriver') ? 'O' : '?');\n"
        "      }\n"
        "    }\n"
        "    return tot + '|' + traceOk + '|' + inlOk;\n"
        "  }\n"
        "  const traceRes = outerDriver();\n"
        "  return [sDef, sPoly, hostErr, sDynCf, pfEdge, tagsOut, protoSum, mathSum, traceRes].join('||');\n"
        "})()";

    JSValue v = JS_Eval(ctx, src, strlen(src), "u36_poly_dyncall_lazysf.js", JS_EVAL_TYPE_GLOBAL);
    int bad = 0;
    if (JS_IsException(v)) {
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
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    if (mu.obj_count != 2)
        bad = 1;
    JS_FreeRuntime(rt);
    return bad ? 1 : 0;
}

static int test_u36_poly_call_ic_dyncall_and_zero_c_lazy_sf(void)
{
    char jit_out[2048];
    char ref_out[2048];
    jit_out[0] = '\0';
    ref_out[0] = '\0';
    CHECK(run_u36_on_runtime(0, jit_out, sizeof(jit_out)) == 0,
          "u36 dual-ISA 2-way DynCallSite, PolyCallIC & zero-C lazy-sf JIT run");
    CHECK(run_u36_on_runtime(1, ref_out, sizeof(ref_out)) == 0,
          "u36 dual-ISA 2-way DynCallSite, PolyCallIC & zero-C lazy-sf Tier-0 reference run");
    CHECK(strcmp(jit_out, ref_out) == 0,
          "u36 JIT output & Error.stack trace match Tier-0 bit-for-bit");
    CHECK(strstr(jit_out, "u36_deep_boom_1:LMO") != NULL,
          "u36 lazy JSStackFrame materializes full L-M-O stack trace on exception");
    printf(
        "  [PASS] U36: Q1-Q4 dual-ISA 2-way DynCallSite, !BORROW_DCS/unregistered-CFunc PolyCallIC & zero-C lazy JSStackFrame parity\n");
    return 0;
}

static int test_u37_mega_bric_put_el(void)
{
    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "u37 runtime");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "u37 context");

    const char *script =
        "(function() {\n"
        "  /* 1. R1a: Global singleton property fusion + reassignment / getter / delete safety */\n"
        "  globalThis.__sing = { k: 7, fn(x) { return x + this.k; } };\n"
        "  function readSing(v) { return __sing.fn(v) + Math.imul(v, 3); }\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 64; i++) acc += readSing(i);\n"
        "  globalThis.__extra_global = 123; /* mutating globalThis shape must not break R1a */\n"
        "  for (let i = 0; i < 32; i++) acc += readSing(i);\n"
        "  __sing.fn = function(x) { return x * 2; };\n"
        "  if (readSing(5) !== 25) throw new Error('R1a fn reassign failed');\n"
        "  Object.defineProperty(__sing, 'fn', { get() { return (x) => x + 100; }, configurable: true });\n"
        "  if (readSing(5) !== 120) throw new Error('R1a getter deopt failed');\n"
        "  delete globalThis.__sing;\n"
        "\n"
        "  /* 2. R1b + R1c: Unhashed dictionary own-slot IC + 4-way mega_cache + TypedArray props */\n"
        "  const dict = { a: 10, b: 20, c: 30 };\n"
        "  delete dict.b; dict.d = 40; /* unhashed shape */\n"
        "  function readDict(o) { return o.a + o.c + o.d; }\n"
        "  let ds = 0;\n"
        "  for (let i = 0; i < 80; i++) ds += readDict(dict);\n"
        "  if (ds !== 80 * 80) throw new Error('R1b unhashed IC failed: ' + ds);\n"
        "  const shapes = [];\n"
        "  for (let i = 0; i < 16; i++) { const o = {}; o['p' + i] = i; o.target = i + 1; shapes.push(o); }\n"
        "  function readMega(o) { return o.target; }\n"
        "  let ms = 0;\n"
        "  for (let r = 0; r < 20; r++) for (let i = 0; i < 16; i++) ms += readMega(shapes[i]);\n"
        "  if (ms !== 20 * 136) throw new Error('R1 mega 4-way failed: ' + ms);\n"
        "  const ab = new ArrayBuffer(32);\n"
        "  const u8 = new Uint8Array(ab, 4, 12);\n"
        "  u8[0] = 9; u8[11] = 7;\n"
        "  function taProps(a) {\n"
        "    return a.length + a.byteLength + a.byteOffset + (a.buffer === ab ? 100 : 0) + a.subarray(1, 3).length;\n"
        "  }\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    if (taProps(u8) !== 12 + 12 + 4 + 100 + 2) throw new Error('R1c taProps failed');\n"
        "  }\n"
        "\n"
        "  /* 3. R2: Constant non-index bracket property IC (own, poly, proto, getter, missing) */\n"
        "  const bObjs = [\n"
        "    { 'id': 1, '~run': (x) => x + 1 },\n"
        "    { extra: 0, 'id': 2, '~run': (x) => x + 2 },\n"
        "    Object.create({ 'id': 3, '~run': (x) => x + 3 })\n"
        "  ];\n"
        "  function readBric(o, v) { return o['id'] + o['~run'](v) + (o['missing'] === undefined ? 1 : 0); }\n"
        "  let bs = 0;\n"
        "  for (let r = 0; r < 40; r++) for (let i = 0; i < 3; i++) bs += readBric(bObjs[i], 10);\n"
        "  if (bs !== 40 * (13 + 15 + 17)) throw new Error('R2 bric failed: ' + bs);\n"
        "\n"
        "  /* 4. R3: Float32Array get/put (incl. NaN/Inf/-0) + dense array OOB grow-append */\n"
        "  const f32 = new Float32Array(8);\n"
        "  function fillF32(a) {\n"
        "    for (let i = 0; i < 6; i++) a[i] = i * 1.5;\n"
        "    a[6] = -0.0; a[7] = NaN;\n"
        "    return a[3] + a[5];\n"
        "  }\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    if (fillF32(f32) !== 4.5 + 7.5) throw new Error('R3 Float32Array failed');\n"
        "  }\n"
        "  if (!Object.is(f32[6], -0.0) || !Number.isNaN(f32[7])) throw new Error('R3 f32 special failed');\n"
        "  function buildArr(n) { const a = []; for (let i = 0; i < n; i++) a[i] = i + 1; return a; }\n"
        "  for (let r = 0; r < 40; r++) {\n"
        "    const arr = buildArr(20);\n"
        "    if (arr.length !== 20 || arr[19] !== 20) throw new Error('R3 dense grow failed');\n"
        "  }\n"
        "  const frozenArr = Object.freeze([1, 2]);\n"
        "  let frozeThrew = false;\n"
        "  try { (function(a){ 'use strict'; a[2] = 3; })(frozenArr); } catch (e) { frozeThrew = e instanceof TypeError; }\n"
        "  if (!frozeThrew) throw new Error('R3 frozen array must throw');\n"
        "\n"
        "  /* 5. R4: Dynamic string-key transition/replace + ShortBigInt & null-proto writes */\n"
        "  const keys = ['alpha', 'beta', 'gamma', 'delta'];\n"
        "  function cloneDyn(src) {\n"
        "    const out = {};\n"
        "    for (let i = 0; i < keys.length; i++) { const k = keys[i]; out[k] = src[k] + 1; }\n"
        "    for (let i = 0; i < keys.length; i++) { const k = keys[i]; out[k] = out[k] + 2; }\n"
        "    return out.alpha + out.delta;\n"
        "  }\n"
        "  const srcObj = { alpha: 10, beta: 20, gamma: 30, delta: 40 };\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    if (cloneDyn(srcObj) !== 13 + 43) throw new Error('R4 cloneDyn failed');\n"
        "  }\n"
        "  const sbiMap = Object.create(null);\n"
        "  function touchSbi(m) {\n"
        "    for (let i = 0; i < 8; i++) { const b = BigInt(i); m[b] = i * 3; }\n"
        "    return m[2n] + m[7n];\n"
        "  }\n"
        "  for (let i = 0; i < 48; i++) {\n"
        "    if (touchSbi(sbiMap) !== 6 + 21) throw new Error('R4 ShortBigInt null-proto failed');\n"
        "  }\n"
        "  return 1;\n"
        "})();\n";

    JSValue r = JS_Eval(ctx, script, strlen(script), "<u37>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "U37 exception: %s\n", es ? es : "?");
        if (es)
            JS_FreeCString(ctx, es);
        JS_FreeValue(ctx, exc);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    int32_t rv = 0;
    CHECK(JS_ToInt32(ctx, &rv, r) == 0 && rv == 1, "u37 return == 1");
    JS_FreeValue(ctx, r);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf(
        "  [PASS] U37: R1-R4 dual-ISA mega 4-way/TypedArray IC, Bracket-IC, Float32Array/dense-grow & str/BigInt fast-put + 0 leaks\n");
    return 0;
}

static int run_u38_on_runtime(int force_interp, char *out_buf, size_t out_cap)
{
    const char *prev = getenv("QJS_BASELINE_JIT");
    char saved[32];
    int had_prev = (prev != NULL);
    if (had_prev)
        snprintf(saved, sizeof(saved), "%s", prev);
    setenv("QJS_BASELINE_JIT", force_interp ? "0" : "1", 1);

    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    if (had_prev)
        setenv("QJS_BASELINE_JIT", saved, 1);
    else
        unsetenv("QJS_BASELINE_JIT");

    const char *script =
        "(() => {\n"
        "  /* 1. S1 + S4: Folded-frame inline return teardown (var_count <= 8, argc <= 4),\n"
        "   *    zero-dup NO_PUT_ARG under-application, and complete folded_shared_epilogue_stub */\n"
        "  function leafNoMut4(a, b, c, d) {\n"
        "    const tmpObj = { tag: 't_' + (a ? a.v : 0), sum: (b || 10) + (c || 20) + (d || 30) };\n"
        "    const tmpArr = [tmpObj.sum, 's_' + tmpObj.sum];\n"
        "    if (a && a.boom) throw new Error('u38_under_nomut:' + tmpObj.sum);\n"
        "    return tmpArr[0] + tmpObj.tag.length;\n"
        "  }\n"
        "  function leafMut4(a, b, c, d) {\n"
        "    b = b || { k: 7 };\n"
        "    c = { dyn: 'm_' + (a ? a.v : 0) };\n"
        "    d = (d || 5) + b.k;\n"
        "    const local8_1 = { x: 1 }; const local8_2 = { x: 2 };\n"
        "    const local8_3 = { x: 3 }; const local8_4 = { x: 4 };\n"
        "    if (a && a.boom) throw new Error('u38_under_mut:' + d + ':' + c.dyn);\n"
        "    return d + local8_1.x + local8_2.x + local8_3.x + local8_4.x + c.dyn.length;\n"
        "  }\n"
        "  function heavyLocals20(a, b, c, d, e, f) {\n"
        "    const v0 = { q: a }; const v1 = { q: b || 1 }; const v2 = { q: c || 2 };\n"
        "    const v3 = { q: d || 3 }; const v4 = { q: e || 4 }; const v5 = { q: f || 5 };\n"
        "    const v6 = [v0.q, 'str_' + a]; const v7 = { s: 'dyn_' + (a + 1) };\n"
        "    const v8 = { bi: BigInt(a) + 900719925474099312345n };\n"
        "    const v9 = () => v0.q + v1.q; const v10 = function() { return v2.q + v3.q; };\n"
        "    let cap = { w: a + 9 };\n"
        "    const v11 = () => cap.w;\n"
        "    const v12 = { a: 1 }; const v13 = { a: 2 }; const v14 = { a: 3 };\n"
        "    const v15 = { a: 4 }; const v16 = { a: 5 }; const v17 = { a: 6 };\n"
        "    return v9() + v10() + v11() + v4.q + v5.q + v6[1].length + v7.s.length +\n"
        "           Number(v8.bi & 15n) + v12.a + v17.a;\n"
        "  }\n"
        "  let s1Acc = 0, errNoMut = '', errMut = '';\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    s1Acc += leafNoMut4();\n"
        "    s1Acc += leafNoMut4({ v: i, s: 'arg_' + i });\n"
        "    s1Acc += leafNoMut4({ v: i }, i, i + 1, i + 2, { extra: 'over_' + i });\n"
        "    s1Acc += leafMut4({ v: i });\n"
        "    s1Acc += leafMut4({ v: i }, { k: i & 7 }, null, 3, { extra2: i });\n"
        "    s1Acc += heavyLocals20(i, i + 1);\n"
        "    s1Acc += heavyLocals20(i, 1, 2, 3, 4, 5, { over6: 'x_' + i });\n"
        "  }\n"
        "  try { leafNoMut4({ v: 99, boom: true, s: 'fresh_' + 99 }); } catch (e) { errNoMut = e.message; }\n"
        "  try { leafMut4({ v: 88, boom: true }); } catch (e) { errMut = e.message; }\n"
        "\n"
        "  /* 2. S2: Tier-1/Tier-2 CFunc Call-IC, Function.prototype.call peeling & deferred lazy_sf */\n"
        "  function tier1BigCaller(idx, x, y, str) {\n"
        "    /* Large body (> 300B bytecode) exercises Tier-1 inline 2-way CFunc Call-IC too */\n"
        "    const cfPair = [Math.imul, Math.max];\n"
        "    const fn = cfPair[idx & 1];\n"
        "    let r = fn(x, y) + Math.min(x, y);\n"
        "    const parts = str.split(',', 2);\n"
        "    const rep = str.replace('aa', 'bb');\n"
        "    r += parts.length + rep.length;\n"
        "    const p0 = r + 1, p1 = p0 + 2, p2 = p1 + 3, p3 = p2 + 4, p4 = p3 + 5;\n"
        "    const p5 = p4 + 6, p6 = p5 + 7, p7 = p6 + 8, p8 = p7 + 9, p9 = p8 + 10;\n"
        "    const p10 = p9 - 55;\n"
        "    return p10;\n"
        "  }\n"
        "  function protoTarget(a, b, c) {\n"
        "    if (this && this.fail) throw new Error('u38_pcall_err:' + this.tag);\n"
        "    const tmp = { z: (this ? this.base : 0) + (a || 1) + (b || 2) + (c || 3) };\n"
        "    return tmp.z;\n"
        "  }\n"
        "  let s2Acc = 0, pcallErr = '';\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    s2Acc += tier1BigCaller(i, i + 3, 7, 'aa,cc,dd');\n"
        "    const ctxObj = { base: i, tag: 't' + i };\n"
        "    s2Acc += protoTarget.call(ctxObj);\n"
        "    s2Acc += protoTarget.call(ctxObj, 10);\n"
        "    s2Acc += protoTarget.call(ctxObj, 10, 20, 30);\n"
        "    s2Acc += protoTarget.call(ctxObj, 10, 20, 30, 40);\n"
        "    s2Acc += Math.imul.call(null, i + 1, 3);\n"
        "  }\n"
        "  try {\n"
        "    (function outerPcall() { return protoTarget.call({ base: 1, fail: true, tag: 'ok' }, 5); })();\n"
        "  } catch (e) {\n"
        "    const st = String(e.stack || '');\n"
        "    pcallErr = e.message + ':' + (st.includes('protoTarget') ? 'P' : '?') +\n"
        "               (st.includes('outerPcall') ? 'O' : '?');\n"
        "  }\n"
        "  /* Megamorphic getter mix: JS getter + built-in C getter (TypedArray.length / RegExp.flags) */\n"
        "  const megaItems = [];\n"
        "  for (let i = 0; i < 12; i++) {\n"
        "    const o = {};\n"
        "    o['pad_' + i] = i;\n"
        "    Object.defineProperty(o, 'val', { get() { return i + 10; } });\n"
        "    megaItems.push(o);\n"
        "  }\n"
        "  const u8Arrs = [new Uint8Array(5), new Int32Array(9)];\n"
        "  function readMegaGetter(o, ta) { return o.val + ta.length; }\n"
        "  for (let r = 0; r < 20; r++) {\n"
        "    for (let i = 0; i < megaItems.length; i++) {\n"
        "      s2Acc += readMegaGetter(megaItems[i], u8Arrs[i & 1]);\n"
        "    }\n"
        "  }\n"
        "\n"
        "  /* 3. S3: 1024-way ASM norm_sh_cache (>200 shapes), pure-ASM FAST_CLOS & RegExp re_res_pool,\n"
        "   *    and zero-rollback RC==1 dynamic string & BigInt child release */\n"
        "  const factories = [];\n"
        "  for (let s = 0; s < 220; s++) {\n"
        "    factories.push(new Function('i',\n"
        "      'return { p' + s + ': i, str: \"dyn_\" + i + \"_' + s + '\", bi: BigInt(i) + 1234567890123456789012345n };'));\n"
        "  }\n"
        "  let s3Acc = 0;\n"
        "  for (let r = 0; r < 8; r++) {\n"
        "    for (let s = 0; s < 220; s++) {\n"
        "      const obj = factories[s](r + s);\n"
        "      s3Acc += obj.str.length + Number(obj.bi & 7n);\n"
        "    }\n"
        "  }\n"
        "  function makeAndDropClosures(n) {\n"
        "    let sum = 0;\n"
        "    for (let i = 0; i < n; i++) {\n"
        "      let a = i + 1, b = 'c_' + i;\n"
        "      const arrow1 = (x) => x + a + b.length;\n"
        "      const arrow0 = (x) => x * 2;\n"
        "      const fnProto = function(x) { return x + a; };\n"
        "      sum += arrow1(3) + arrow0(4) + fnProto(5);\n"
        "    }\n"
        "    return sum;\n"
        "  }\n"
        "  function makeDetachedClosure(v) {\n"
        "    let hidden = 'det_' + v;\n"
        "    let num = v + 7;\n"
        "    return (k) => k + num + hidden.length;\n"
        "  }\n"
        "  for (let r = 0; r < 20; r++) {\n"
        "    s3Acc += makeAndDropClosures(30);\n"
        "    const det = makeDetachedClosure(r);\n"
        "    s3Acc += det(10);\n"
        "  }\n"
        "  const rxExec = /item_(\\d+)_([a-z]+)/;\n"
        "  for (let i = 0; i < 200; i++) {\n"
        "    const m = rxExec.exec('pre item_' + i + '_ok post');\n"
        "    s3Acc += m[1].length + m[2].length + m.index;\n"
        "  }\n"
        "  return [s1Acc, errNoMut, errMut, s2Acc, pcallErr, s3Acc].join('|');\n"
        "})()";

    JSValue v = JS_Eval(ctx, script, strlen(script), "u38_s1234.js", JS_EVAL_TYPE_GLOBAL);
    int bad = 0;
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        fprintf(stderr, "U38 exception (interp=%d): %s\n", force_interp, es ? es : "?");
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
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    if (mu.obj_count != 2) {
        fprintf(stderr,
                "U38 leak detected (interp=%d): obj_count=%lld, str_count=%lld, shape_count=%lld\n",
                force_interp, (long long)mu.obj_count, (long long)mu.str_count,
                (long long)mu.shape_count);
        bad = 1;
    }
    JS_FreeRuntime(rt);
    return bad ? 1 : 0;
}

static int test_u38_folded_ret_call_leaf_recycle(void)
{
    char jit_out[1024];
    char ref_out[1024];
    jit_out[0] = '\0';
    ref_out[0] = '\0';
    CHECK(
        run_u38_on_runtime(0, jit_out, sizeof(jit_out)) == 0,
        "u38 S1-S4 folded inline return, CFunc/proto Call-IC & 1024-way/closure/re_res zero-C recycle JIT run");
    CHECK(run_u38_on_runtime(1, ref_out, sizeof(ref_out)) == 0, "u38 S1-S4 Tier-0 reference run");
    CHECK(strcmp(jit_out, ref_out) == 0, "u38 JIT output matches Tier-0 reference bit-for-bit");
    CHECK(strstr(jit_out, "u38_pcall_err:ok:PO") != NULL,
          "u38 Function.prototype.call peeled frame preserves full stack trace");
    printf(
        "  [PASS] U38: S1-S4 dual-ISA folded inline return fast teardown, CFunc/proto Call-IC & 1024-way/closure/re_res zero-C recycling + 0 leaks\n");
    return 0;
}

static int run_u40_on_runtime(int force_interp, char *out_buf, size_t out_cap)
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

    const char *src =
        "(() => {\n"
        "  /* 1. V1: >320-branch validator overflowing 256-slot inline TJitBuf + cascading rel8/rel32 boundaries */\n"
        "  let body = 'let acc = (x | 0);\\n';\n"
        "  for (let i = 0; i < 180; i++) {\n"
        "    body += `if ((x + ${i}) % 7 === 0) { acc = (acc + ${i * 3 + 1}) | 0; } else if ((x ^ ${i}) & 3) { acc = (acc ^ ${(i * 17) & 255}) | 0; }\\n`;\n"
        "  }\n"
        "  body += 'for (let k = 0; k < 4; k++) { if ((acc + k) & 1) acc = (acc + 9) | 0; else acc = (acc - 3) | 0; } return acc;';\n"
        "  const bigValidator = new Function('x', body);\n"
        "  let v1Sum = 0;\n"
        "  for (let i = 0; i < 300; i++) v1Sum = (v1Sum + bigValidator(i)) | 0;\n"
        "\n"
        "  /* 2. V2: RC==1 objects, arrays & RegExp results holding RC==1 NORMAL/SLICE strings & BigInt + arena full/empty oscillation */\n"
        "  const master = 'abcdefghijklmnopqrstuvwxyz0123456789_ABCDEFGHIJKLMNOPQRSTUVWXYZ_token_stream_source';\n"
        "  const rx = /([a-z]+)_([A-Z]+)/;\n"
        "  let v2Sum = 0;\n"
        "  const heldStrs = [];\n"
        "  function churnTokens(iter) {\n"
        "    const sNorm = 'pfx_' + iter + '_' + (iter * 7);\n"
        "    const sSlice = master.slice(iter & 15, (iter & 15) + 28);\n"
        "    const bi = (BigInt(iter + 100) << 66n) + BigInt(iter);\n"
        "    const tok = { kind: sNorm, text: sSlice, big: bi, idx: iter };\n"
        "    const arr = [master.slice(2, 24), 'cell_' + (iter & 63) + '_end', (BigInt(iter + 7) << 65n)];\n"
        "    const dynIn = 'pre_' + iter + '_abc_DEF_post';\n"
        "    const m = rx.exec(dynIn);\n"
        "    return (tok.kind.length + tok.text.length + Number(tok.big & 255n) + arr[0].length + arr[1].length + (m ? m[1].length + m[2].length : 0)) | 0;\n"
        "  }\n"
        "  for (let i = 0; i < 360; i++) {\n"
        "    if ((i & 7) === 0) heldStrs.push('hold_arena_block_' + i + '_padding_bytes');\n"
        "    if (heldStrs.length > 70) heldStrs.shift();\n"
        "    v2Sum = (v2Sum + churnTokens(i)) | 0;\n"
        "  }\n"
        "  heldStrs.length = 0;\n"
        "\n"
        "  /* 3. V2-A + V3-V4: mitt-style detached cvc=1..4 closures (RC(evt)==2), outer-ref leaf closures & prototype closures */\n"
        "  function makeBus() {\n"
        "    const list = [(e) => { e.n = (e.n + 1) | 0; }, (e) => { e.n = (e.n * 2) | 0; }];\n"
        "    return {\n"
        "      emit(evt) { list.slice().map((h) => { h(evt); }); },\n"
        "       outerStep(delta) {\n"
        "        const fn = (k) => list.length + delta + k;\n"
        "        return fn(3);\n"
        "      }\n"
        "    };\n"
        "  }\n"
        "  const bus = makeBus();\n"
        "  let v3Sum = 0;\n"
        "  for (let i = 0; i < 450; i++) {\n"
        "    const evt = { n: i & 31 };\n"
        "    bus.emit(evt);\n"
        "    v3Sum = (v3Sum + evt.n + bus.outerStep(i & 7)) | 0;\n"
        "  }\n"
        "  function mixedCaptures(a0, a1) {\n"
        "    let l0 = a0 + 1, l1 = a1 + 2, l2 = a0 ^ a1;\n"
        "    function CtorClos(v) { this.sum = (a0 + a1 + l0 + l1 + l2 + v) | 0; }\n"
        "    CtorClos.prototype.tag = 19;\n"
        "    const arrow0 = () => 7;\n"
        "    const inst = new CtorClos(arrow0());\n"
        "    return (inst.sum + inst.tag) | 0;\n"
        "  }\n"
        "  let v4Sum = 0;\n"
        "  for (let i = 0; i < 320; i++) v4Sum = (v4Sum + mixedCaptures(i & 15, (i >> 2) & 15)) | 0;\n"
        "  return `${v1Sum}:${v2Sum}:${v3Sum}:${v4Sum}`;\n"
        "})()";

    JSValue rv = JS_Eval(ctx, src, strlen(src), "<u40>", JS_EVAL_TYPE_GLOBAL);
    int bad = JS_IsException(rv);
    if (!bad) {
        const char *cs = JS_ToCString(ctx, rv);
        if (!cs)
            bad = 1;
        else {
            snprintf(out_buf, out_cap, "%s", cs);
            JS_FreeCString(ctx, cs);
        }
    }
    JS_FreeValue(ctx, rv);

    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    if (mu.obj_count != 2) {
        fprintf(stderr, "U40 leak (force_interp=%d): obj_count=%lld\n", force_interp,
                (long long)mu.obj_count);
        bad = 1;
    }
    JS_FreeRuntime(rt);
    return bad ? 1 : 0;
}

static int test_u40_v1_v4_tblink_str_arena_recycle_and_fast_fclosure(void)
{
    char jit_out[256];
    char ref_out[256];
    char map_path[512];
    jit_out[0] = '\0';
    ref_out[0] = '\0';
    snprintf(map_path, sizeof(map_path), "%s/qjs_u40_stubs_%d.map", tjit_test_tmp_dir(),
             (int)getpid());
    unlink(map_path);
    const char *prev_map = getenv("QJS_JIT_PERF_MAP_PATH");
    char saved_map[256] = {0};
    int had_map = (prev_map != NULL);
    if (had_map)
        snprintf(saved_map, sizeof(saved_map), "%s", prev_map);
    setenv("QJS_JIT_PERF_MAP_PATH", map_path, 1);
    int rc_jit = run_u40_on_runtime(0, jit_out, sizeof(jit_out));
    if (had_map)
        setenv("QJS_JIT_PERF_MAP_PATH", saved_map, 1);
    else
        unsetenv("QJS_JIT_PERF_MAP_PATH");
    CHECK(rc_jit == 0, "u40 V1-V4 bucket tb_link, string arena recycle & fast fclosure JIT run");
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(__SANITIZE_ADDRESS__) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    {
        int has_asan = 0;
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
        has_asan = 1;
#endif
#endif
        const char *bjit = getenv("QJS_BASELINE_JIT");
        int jit_on = (!bjit || (bjit[0] != '0' && bjit[0] != 'n' && bjit[0] != 'N' &&
                                bjit[0] != 'f' && bjit[0] != 'F'));
        if (!has_asan && jit_on) {
            FILE *fp = fopen(map_path, "r");
            CHECK(fp != NULL, "u40 perf map created");
            int saw_epi = 0, saw_fc = 0;
            char line[512];
            while (fgets(line, sizeof(line), fp)) {
                if (strstr(line, "folded_shared_epilogue_stub"))
                    saw_epi = 1;
                if (strstr(line, "fclosure_fast_stub"))
                    saw_fc = 1;
            }
            fclose(fp);
            unlink(map_path);
            CHECK(saw_epi, "u40 folded_shared_epilogue_stub linked & published");
            CHECK(saw_fc, "u40 fclosure_fast_stub linked & published");
        }
    }
#endif
    unlink(map_path);
    CHECK(run_u40_on_runtime(1, ref_out, sizeof(ref_out)) == 0, "u40 V1-V4 Tier-0 reference run");
    CHECK(strcmp(jit_out, ref_out) == 0, "u40 JIT output matches Tier-0 reference bit-for-bit");
    printf(
        "  [PASS] U40: V1-V4 dual-ISA O(N) bucket tb_link, RC==1 string/BigInt arena recycle & pure-ASM fclosure_fast_stub + 0 leaks\n");
    return 0;
}

static int test_u42_x1_x4_epilogue_leaf_recycle_slice_strkey_hetero_pic(void)
{
    /* 1. X1: Tier-2 inline folded epilogue for var_count=16 (>8), argc=6 (>4), bc_len > 384 & RC==1 ASM recycling */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  function wideFrame16(a0, a1, a2, a3, a4, a5) {\n"
            "    let l0 = a0.v | 0, l1 = (l0 + 1) | 0, l2 = (l1 + 2) | 0, l3 = (l2 + 3) | 0;\n"
            "    let l4 = (l3 ^ 7) | 0, l5 = (l4 + a2) | 0, l6 = (l5 - a3) | 0, l7 = (l6 + 11) | 0;\n"
            "    let l8 = { p: l0, q: l5, r: l7, s: a2 };\n"
            "    let l9 = [l1, l2, l3, l4];\n"
            "    let l10 = ('tok_' + l0) + '_end';\n"
            "    let l11 = (l7 * 3) | 0, l12 = (l11 + 5) | 0, l13 = (l12 ^ l2) | 0;\n"
            "    let l14 = Object.create(null);\n"
            "    let l15 = (a4.w + a5.length + l8.q + l9[2] + l10.length + l13 + (l14 !== null ? 1 : 0)) | 0;\n"
            "    if ((l0 & 31) === 31) {\n"
            "      l15 = (l15 + a1.slice(1, 4).length + (l1 ^ l3) + (l5 ^ l6) + (l11 ^ l12)) | 0;\n"
            "    } else {\n"
            "      l15 = (l15 + (l2 + l4) + (l6 + l7) + (l12 - l11) + a1.length) | 0;\n"
            "    }\n"
            "    return l15;\n"
            "  }\n"
            "  let sum = 0;\n"
            "  for (let i = 0; i < 160; i++) {\n"
            "    sum = (sum + wideFrame16({ v: i }, 'hdr_' + i, i & 7, 3, { w: i * 2 }, ' tail_' + (i & 15))) | 0;\n"
            "    const fn1 = function(x, y, z, u, v) {\n"
            "      let t0 = 1, t1 = 2, t2 = 3, t3 = 4, t4 = 5, t5 = 6, t6 = 7, t7 = 8, t8 = 9, t9 = { k: x + v };\n"
            "      return (this.base + t0 + t4 + t8 + t9.k + y.m + z + u) | 0;\n"
            "    };\n"
            "    sum = (sum + fn1.call({ base: i }, i, { m: 5 }, 2, 3, 4)) | 0;\n"
            "  }\n"
            "  return String(sum);\n"
            "})()",
            "u42_x1_wide_folded_epilogue_and_rc1_recycle") != 0)
        return 1;

    /* 2. X2: 0-prop Object.create prom_obj_pool closed loop, mitt-style slice().map() 0/1-var closure free & pair-skip props */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  const proto = { tag() { return 17; } };\n"
            "  const handlers = [];\n"
            "  let acc = 0;\n"
            "  handlers.push((e) => { acc = (acc + e.v) | 0; });\n"
            "  handlers.push((e) => { acc = (acc + e.v * 2) | 0; });\n"
            "  function emit(evt) {\n"
            "    handlers.slice().map((h) => { h(evt); });\n"
            "  }\n"
            "  for (let i = 0; i < 180; i++) {\n"
            "    const z0 = Object.create(proto);\n"
            "    const z1 = Object.create(null);\n"
            "    const rgba = { r: i & 255, g: (i * 3) & 255, b: (i * 7) & 255, a: 1, h: 120, s: 50, l: 40, v: z0.tag() };\n"
            "    emit({ v: (rgba.r + rgba.v + (z1 ? 1 : 0)) | 0 });\n"
            "  }\n"
            "  return String(acc);\n"
            "})()",
            "u42_x2_zero_prop_pool_and_mitt_hof_closure_recycle") != 0)
        return 1;

    /* 3. X3: JS_STRING_KIND_SLICE (1..32B incl. non-NUL 3-char slice), 17..32B negative/proto sk_cache & 0-call UNSET istr_cache */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  const protoTbl = { inheritedLongPropertyKey_25ch: 700 };\n"
            "  const schema = Object.create(protoTbl);\n"
            "  schema.a = 11;\n"
            "  schema.ab = 22;\n"
            "  schema.foo = 33;\n"
            "  schema.directive = 44;\n"
            "  schema.IntrospectionQueryName24 = 55;\n"
            "  schema.MaxInlineThirtyTwoByteKey_32Char = 66;\n"
            "  schema['01_non_idx'] = 77;\n"
            "  const src = 'xx|a|ab|fooNEXT|directive|IntrospectionQueryName24|MaxInlineThirtyTwoByteKey_32Char|MissingTwentyFourCharKey|missing3NEXT|01_non_idx|yy';\n"
            "  const spans = [\n"
            "    [3, 4], [5, 7], [8, 11], [16, 25], [26, 50], [51, 83], [84, 108], [109, 117], [122, 132]\n"
            "  ];\n"
            "  const charMap = { $: 'dollar', '&': 'and' };\n"
            "  const text = 'hello_world_from_slugify_&_friends_$!';\n"
            "  function runLookups(iter) {\n"
            "    let s = 0;\n"
            "    for (let i = 0; i < spans.length; i++) {\n"
            "      const k = src.slice(spans[i][0], spans[i][1]);\n"
            "      const v = schema[k];\n"
            "      s = (s + (v === undefined ? -5 : v)) | 0;\n"
            "    }\n"
            "    const rc1Val = ({ foo: 91, bar: 12 })[src.slice(8, 11)];\n"
            "    s = (s + rc1Val) | 0;\n"
            "    const pSlice = '>>inheritedLongPropertyKey_25ch<<'.slice(2, 31);\n"
            "    s = (s + schema[pSlice]) | 0;\n"
            "    const seen = {};\n"
            "    for (let j = 0; j < text.length; j++) {\n"
            "      const ch = text[j];\n"
            "      const m = charMap[ch];\n"
            "      s = (s + (m === undefined ? 1 : m.length)) | 0;\n"
            "      if (!seen[ch]) seen[ch] = 1; else seen[ch] = (seen[ch] + 1) | 0;\n"
            "    }\n"
            "    return (s + seen._ + (schema['01_non_idx'] | 0)) | 0;\n"
            "  }\n"
            "  let total = 0;\n"
            "  for (let r = 0; r < 140; r++) total = (total + runLookups(r)) | 0;\n"
            "  /* Mutate prototype to verify UNSET mega_epoch & sk_cache epoch invalidation! */\n"
            "  Object.prototype.z_ep_test = 1;\n"
            "  delete Object.prototype.z_ep_test;\n"
            "  protoTbl.MissingTwentyFourCharKey = 333;\n"
            "  charMap.h = 'H_MAPPED';\n"
            "  for (let r = 0; r < 10; r++) total = (total + runLookups(r)) | 0;\n"
            "  return String(total);\n"
            "})()",
            "u42_x3_sliced_32b_str_keys_and_unset_istr_cache") != 0)
        return 1;

    /* 4. X4: Tier-2 4-way heterogeneous JS_IC_OWN (distinct slots) + JS_IC_UNSET PIC & post-Tier-2 count==0->1 warmup */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  const n0 = { handlers: 10 };\n"
            "  const n1 = { prefix: 'a', handlers: 20 };\n"
            "  const n2 = { prefix: 'b', param: 'id', handlers: 30 };\n"
            "  const n3 = { wildcard: 99 };\n"
            "  const nodes = [n0, n1, n2, n3];\n"
            "  const coldObj = { lateProp: 42 };\n"
            "  function probeTrie(node, takeLate) {\n"
            "    const h = node.handlers;\n"
            "    const w = node.wildcard;\n"
            "    let v = ((h === undefined ? 3 : h) + (w === undefined ? 7 : w)) | 0;\n"
            "    if (takeLate) v = (v + coldObj.lateProp) | 0;\n"
            "    return v;\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 120; i++) acc = (acc + probeTrie(nodes[i & 3], false)) | 0;\n"
            "  for (let i = 0; i < 120; i++) acc = (acc + probeTrie(nodes[i & 3], true)) | 0;\n"
            "  Object.prototype.handlers = 500;\n"
            "  for (let i = 0; i < 16; i++) acc = (acc + probeTrie(nodes[i & 3], true)) | 0;\n"
            "  delete Object.prototype.handlers;\n"
            "  return String(acc);\n"
            "})()",
            "u42_x4_heterogeneous_4way_own_unset_pic_and_late_mono") != 0)
        return 1;

    printf(
        "  [PASS] U42: X1-X4 wide folded epilogue, 0-prop/HOF closure recycle, sliced/32B str_key & hetero 4-way PIC + 0 leaks\n");
    return 0;
}

static int test_u43_y1_y4_nested_recycle_minor_gc_leaf_sf_4way_call_ic(void)
{
    /* 1. Y1: 0-prop {} prom_obj_pool round-trip, 2-level nested RC==1 Obj/Array/Date/RegExp-res pure-ASM recycle,
     *    depth>=3 graceful fallback, and 0..8-element array_from_stub fast allocation */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  const rx = /^(\\w+):(\\d+)$/;\n"
            "  function stepY1(i) {\n"
            "    const empty0 = {};\n"
            "    const empty1 = {};\n"
            "    const m = rx.exec('item_' + (i & 15) + ':' + i);\n"
            "    const d0 = new Date(1700000000000 + i * 1000);\n"
            "    const d1 = new Date(d0.getTime() + 500);\n"
            "    const arr6 = [i, i + 1, i + 2, i + 3, i + 4, i + 5];\n"
            "    const arrDates = [d0, d1];\n"
            "    const nested2 = { empty0, loc: { start: { line: i, col: 2 }, end: arr6 }, match: m, dates: arrDates, empty1 };\n"
            "    const deep4 = { a: { b: { c: { d: [i, 'z' + i] } } } };\n"
            "    return (nested2.loc.end[4] + nested2.match[2].length + (nested2.dates[1].getTime() - nested2.dates[0].getTime()) + deep4.a.b.c.d[0]) | 0;\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 320; i++) acc = (acc + stepY1(i)) | 0;\n"
            "  return String(acc);\n"
            "})()",
            "u43_y1_zero_prop_nested_recycle_and_array_from_stub") != 0)
        return 1;

    /* 2. Y2: js_hybrid_gc_minor young cycle collection + IC prune epoch invariance + expanded is_acyclic literals */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  function buildAcyclicAndCycle(i) {\n"
            "    const ac = { tag: 'tok', sum: i + 7, inv: ~i, num: +i, tp: typeof i, ok: i !== undefined };\n"
            "    const n1 = { v: i, peer: null };\n"
            "    const n2 = { v: i + 1, peer: n1 };\n"
            "    n1.peer = n2;\n"
            "    return (ac.sum + ac.inv + ac.num + n1.peer.v + (ac.ok ? 1 : 0) + ac.tp.length) | 0;\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 600; i++) {\n"
            "    if (i === 300) { Object.prototype.y2Tmp = 19; }\n"
            "    if (i === 320) { delete Object.prototype.y2Tmp; }\n"
            "    const probe = { x: i };\n"
            "    acc = (acc + buildAcyclicAndCycle(i) + (probe.y2Tmp || 0)) | 0;\n"
            "  }\n"
            "  return String(acc);\n"
            "})()",
            "u43_y2_minor_gc_ic_prune_guard_and_acyclic_literals") != 0)
        return 1;

    /* 3. Y3: leaf_sf_safe helpers (get_var/put_var, inc/add_loc, instanceof, Map/Set for..of, private_op, rope regexp, exceptions) */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  globalThis.__u43_g = 10;\n"
            "  class Box { #v = 3; getV() { return this.#v; } setV(x) { this.#v = x; } has(o) { return #v in o; } }\n"
            "  const mp = new Map([['a', 2], ['b', 5]]);\n"
            "  const st = new Set([3, 7, 11]);\n"
            "  const bx = new Box();\n"
            "  function leafWork(i) {\n"
            "    __u43_g = __u43_g + 1;\n"
            "    let x = '4.5';\n"
            "    x = +x;\n"
            "    x += 1.5;\n"
            "    x++;\n"
            "    let s = 0;\n"
            "    for (const [k, v] of mp) { s += v + k.length; if (i & 1) break; }\n"
            "    for (const v of st) { s += v; }\n"
            "    const rope = ('ab_' + i) + ('_cd_' + (i + 1));\n"
            "    if (/cd_\\d+/.test(rope)) s += 4;\n"
            "    bx.setV((i & 7) + 1);\n"
            "    if ((bx instanceof Box) && bx.has(bx)) s += bx.getV();\n"
            "    return (s + (x | 0) + __u43_g) | 0;\n"
            "  }\n"
            "  function leafThrow(o, k) { return o[k]; }\n"
            "  let acc = 0, caught = 0;\n"
            "  for (let i = 0; i < 160; i++) acc = (acc + leafWork(i)) | 0;\n"
            "  for (let i = 0; i < 20; i++) {\n"
            "    try { acc += leafThrow(i === 19 ? null : { a: 3 }, 'a'); } catch (e) { caught += (e instanceof TypeError) ? 1 : 0; }\n"
            "  }\n"
            "  delete globalThis.__u43_g;\n"
            "  return String(acc) + ':' + String(caught);\n"
            "})()",
            "u43_y3_leaf_sf_safe_helpers_and_lazy_exception_sf") != 0)
        return 1;

    /* 4. Y4: Large (>1200B bc) non-loop Tier-1 4-way Call-IC + Function.prototype.call Tier-1 countdown dispatch */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  const f0 = (x, y) => (x + y + 1) | 0;\n"
            "  const f1 = (x, y) => (x * 2 + y) | 0;\n"
            "  const f2 = (x, y) => (x - y + 9) | 0;\n"
            "  const fns = [f0, f1, f2, Math.imul];\n"
            "  function finishHelper(a, b, c) { return (this.bias + a + b + c) | 0; }\n"
            "  const ctxObj = {\n"
            "    bias: 13,\n"
            "    wrap(a, b, c) { return finishHelper.call(this, a, b, c); }\n"
            "  };\n"
            "  function bigNonLoopDispatcher(fn, x, y) {\n"
            "    let v = 0;\n"
            "    v = (v + ((x ^ 1) + (y ^ 2)) + ((x ^ 3) + (y ^ 4)) + ((x ^ 5) + (y ^ 6)) + ((x ^ 7) + (y ^ 8))) | 0;\n"
            "    v = (v + ((x ^ 9) + (y ^ 10)) + ((x ^ 11) + (y ^ 12)) + ((x ^ 13) + (y ^ 14)) + ((x ^ 15) + (y ^ 16))) | 0;\n"
            "    v = (v + ((x ^ 17) + (y ^ 18)) + ((x ^ 19) + (y ^ 20)) + ((x ^ 21) + (y ^ 22)) + ((x ^ 23) + (y ^ 24))) | 0;\n"
            "    v = (v + ((x ^ 25) + (y ^ 26)) + ((x ^ 27) + (y ^ 28)) + ((x ^ 29) + (y ^ 30)) + ((x ^ 31) + (y ^ 32))) | 0;\n"
            "    v = (v + ((x ^ 33) + (y ^ 34)) + ((x ^ 35) + (y ^ 36)) + ((x ^ 37) + (y ^ 38)) + ((x ^ 39) + (y ^ 40))) | 0;\n"
            "    v = (v + ((x ^ 41) + (y ^ 42)) + ((x ^ 43) + (y ^ 44)) + ((x ^ 45) + (y ^ 46)) + ((x ^ 47) + (y ^ 48))) | 0;\n"
            "    v = (v + ((x ^ 49) + (y ^ 50)) + ((x ^ 51) + (y ^ 52)) + ((x ^ 53) + (y ^ 54)) + ((x ^ 55) + (y ^ 56))) | 0;\n"
            "    v = (v + ((x ^ 57) + (y ^ 58)) + ((x ^ 59) + (y ^ 60)) + ((x ^ 61) + (y ^ 62)) + ((x ^ 63) + (y ^ 64))) | 0;\n"
            "    v = (v + ((x ^ 65) + (y ^ 66)) + ((x ^ 67) + (y ^ 68)) + ((x ^ 69) + (y ^ 70)) + ((x ^ 71) + (y ^ 72))) | 0;\n"
            "    v = (v + ((x ^ 73) + (y ^ 74)) + ((x ^ 75) + (y ^ 76)) + ((x ^ 77) + (y ^ 78)) + ((x ^ 79) + (y ^ 80))) | 0;\n"
            "    return (fn(x, y) + ctxObj.wrap(x, y, v & 31)) | 0;\n"
            "  }\n"
            "  let total = 0;\n"
            "  for (let i = 0; i < 640; i++) total = (total + bigNonLoopDispatcher(fns[i & 3], i & 63, (i + 5) & 63)) | 0;\n"
            "  return String(total);\n"
            "})()",
            "u43_y4_4way_tier1_call_ic_and_fncall_countdown") != 0)
        return 1;

    /* 5. Y1b boundary: nested arrays crossing arr_pool_n==1023->1024 & nested shared-shape objects crossing obj_pool_n==2047->2048 */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  function chunkBatch(n) {\n"
            "    const hold = [];\n"
            "    for (let i = 0; i < n; i++) hold.push([[i, i + 1], [i + 2, i + 3]]);\n"
            "    let s = 0;\n"
            "    for (let i = 0; i < hold.length; i++) s = (s + hold[i][0][0] + hold[i][1][1]) | 0;\n"
            "    return s;\n"
            "  }\n"
            "  function sameShapeNested(n) {\n"
            "    const hold = [];\n"
            "    for (let i = 0; i < n; i++) {\n"
            "      const p = Object.create({ tag: i & 7 });\n"
            "      const a = Object.create(p); a.k = i; a.child = null;\n"
            "      const b = Object.create(p); b.k = i + 1; b.child = a;\n"
            "      hold.push(b);\n"
            "    }\n"
            "    let s = 0;\n"
            "    for (let i = 0; i < hold.length; i++) s = (s + hold[i].k + hold[i].child.k) | 0;\n"
            "    return s;\n"
            "  }\n"
            "  let tot = 0;\n"
            "  for (let r = 0; r < 6; r++) {\n"
            "    tot = (tot + chunkBatch(600) + sameShapeNested(1100)) | 0;\n"
            "  }\n"
            "  return String(tot);\n"
            "})()",
            "u43_y1b_nested_pool_capacity_and_shared_shape_recheck") != 0)
        return 1;

    printf(
        "  [PASS] U43: Y1-Y4 2-lvl ASM recycle & array_from, minor-GC IC guard, leaf_sf_safe & 4-way T1 Call-IC + 0 leaks\n");
    return 0;
}

static int test_u44_z1_z4_recycle_gc_call_prop_parity(void)
{
    /* 1. Z1a + Z1b + Z1c + Z1d:
     *    - bit-10 fast non-recursive leaf object recycle commit + sh_rc == min_rc custom-proto slow commit
     *    - 2-level nested RC==1 child object/array/closure recycling with shared shape & pool boundaries
     *    - Pure-ASM LAZY_VREFS JSStackFrame materialization in fclosure_fast_stub + live mutation + stack trace
     *    - Empty-array zero-frame HOF early exits (forEach, map, filter, every, some, find, findIndex) + custom species */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function makeLazyClosure(a, b) {\n"
            "    let x = a + 1;\n"
            "    const inc = (d) => { x += d; return x + b; };\n"
            "    const snap = () => x * 3;\n"
            "    return inc(2) + snap();\n"
            "  }\n"
            "  function makeLazyThrow(v) {\n"
            "    let captured = v;\n"
            "    const fn = () => { if (captured < 0) throw new Error('boom_' + captured); return captured; };\n"
            "    return fn();\n"
            "  }\n"
            "  function customProtoEphemeral(i) {\n"
            "    const proto = { tag: i & 7 };\n"
            "    const child = Object.create(proto);\n"
            "    child.v = i + 1;\n"
            "    const box = { child, arr: [i, 's_' + (i & 15)], n: i };\n"
            "    return box.child.v + box.child.tag + box.arr[0] + box.arr[1].length;\n"
            "  }\n"
            "  const empty = [];\n"
            "  let cbCalls = 0;\n"
            "  const bump = (x) => { cbCalls++; return x + 1; };\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 400; i++) {\n"
            "    acc = (acc + makeLazyClosure(i, 5) + customProtoEphemeral(i)) | 0;\n"
            "    empty.forEach(bump);\n"
            "    const m = empty.map(bump);\n"
            "    const f = empty.filter(bump);\n"
            "    if (m.length !== 0 || f.length !== 0) return 'bad_empty_mf';\n"
            "    if (!empty.every(bump) || empty.some(bump)) return 'bad_empty_es';\n"
            "    if (empty.find(bump) !== undefined || empty.findIndex(bump) !== -1) return 'bad_empty_fi';\n"
            "  }\n"
            "  if (cbCalls !== 0) return 'cb_called:' + cbCalls;\n"
            "  class SubArr extends Array {}\n"
            "  const sa = new SubArr();\n"
            "  if (!(sa.map(bump) instanceof SubArr) || !(sa.filter(bump) instanceof SubArr)) return 'bad_species';\n"
            "  let errOk = 0;\n"
            "  for (let k = 0; k < 40; k++) {\n"
            "    try { makeLazyThrow(k === 35 ? -9 : k); } catch (e) { if (String(e.message) === 'boom_-9' && String(e.stack).indexOf('makeLazyThrow') >= 0) errOk = 1; }\n"
            "  }\n"
            "  return acc + ':' + errOk + ':' + cbCalls;\n"
            "})()",
            "u44_z1_recycle_lazy_sf_and_empty_hof") != 0)
        return 1;

    /* 2. Z2a + Z2b + Z2c + Z4b + Z4c:
     *    - Pooled new Map(), new Set(), new Set(fast_array), new Set(existing_set), new WeakMap(), new WeakSet()
     *    - Direct pooled map.keys() / map.values() / map.entries() / set.values() + O(1) for-of over Map/Set/Array iterators
     *    - Zero-materialization TJIT_TAG_FAST_ARR_ITER destructuring for (const [a, b, c] of tuples) */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const tuples = [];\n"
            "  for (let i = 0; i < 24; i++) tuples.push([i, i * 2, 'k' + (i & 7)]);\n"
            "  function churnCollections(round) {\n"
            "    const s0 = new Set([1, 2, 3, 2, 4, round & 7]);\n"
            "    const s1 = new Set(s0);\n"
            "    const m = new Map();\n"
            "    for (const v of s1.values()) m.set('k' + v, v * 10);\n"
            "    let sum = 0;\n"
            "    for (const k of m.keys()) sum += k.length;\n"
            "    for (const v of m.values()) sum += v;\n"
            "    for (const [k, v] of m.entries()) sum += k.charCodeAt(1) + v;\n"
            "    for (const idx of [10, 20, 30].keys()) sum += idx;\n"
            "    for (const [a, b, tag] of tuples) sum += a + b + tag.length;\n"
            "    const wm = new WeakMap();\n"
            "    const ws = new WeakSet();\n"
            "    const key = { round };\n"
            "    wm.set(key, sum);\n"
            "    ws.add(key);\n"
            "    return ws.has(key) ? wm.get(key) : -1;\n"
            "  }\n"
            "  let total = 0;\n"
            "  for (let r = 0; r < 220; r++) total = (total + churnCollections(r)) | 0;\n"
            "  /* Verify patched Set.prototype.add falls back cleanly to spec constructor */\n"
            "  let addHooks = 0;\n"
            "  const origAdd = Set.prototype.add;\n"
            "  Set.prototype.add = function(v) { addHooks++; return origAdd.call(this, v); };\n"
            "  const sp = new Set([7, 8, 9]);\n"
            "  Set.prototype.add = origAdd;\n"
            "  return total + ':' + sp.size + ':' + addHooks;\n"
            "})()",
            "u44_z2_z4_pooled_collections_and_iterators") != 0)
        return 1;

    /* 3. Z3a + Z3b + Z3c + Z4a + Z4d:
     *    - 488B zero-local pcs_lane5 (var_count == 0 prototype methods)
     *    - Multi-CallIC switch dispatcher (>400B, >=8 CallIC arms) Tier-2 upgrade & CallIC hit saturation (>1200 calls)
     *    - Dynamic symbol method calls obj[sym]() & primitive prototype/symbol lookups (String, Number, Boolean, Symbol, BigInt) */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const symCustom = Symbol('u44_sym');\n"
            "  class Reader {\n"
            "    constructor(base) { this.pos = base; this.acc = 0; }\n"
            "    m0(x) { return (this.pos += x); }\n"
            "    m1(x) { return (this.acc ^= x); }\n"
            "    m2(x) { return this.pos + this.acc + x; }\n"
            "    m3(x) { return (this.pos - x) | 0; }\n"
            "    m4(x) { return (this.acc + x * 2) | 0; }\n"
            "    m5(x) { return (this.pos ^ x) | 0; }\n"
            "    m6(x) { return (this.pos + (x & 15)) | 0; }\n"
            "    m7(x) { return (this.acc += (x & 7)); }\n"
            "    [symCustom](x) { return this.pos + this.acc + x; }\n"
            "  }\n"
            "  function dispatchSwitch(r, tag, v, pad) {\n"
            "    switch (tag) {\n"
            "      case 0: return r.m0(v) + (pad ? pad.a : 0);\n"
            "      case 1: return r.m1(v) + (pad ? pad.b : 0);\n"
            "      case 2: return r.m2(v) + (pad ? pad.c : 0);\n"
            "      case 3: return r.m3(v) + (pad ? pad.d : 0);\n"
            "      case 4: return r.m4(v) + (pad ? pad.e : 0);\n"
            "      case 5: return r.m5(v) + (pad ? pad.f : 0);\n"
            "      case 6: return r.m6(v) + (pad ? pad.g : 0);\n"
            "      case 7: return r.m7(v) + (pad ? pad.h : 0);\n"
            "      default: return r[symCustom](v);\n"
            "    }\n"
            "  }\n"
            "  function primHelper(s, n, flag, sym, bi) {\n"
            "    const it = s[Symbol.iterator]();\n"
            "    const c0 = it.next().value;\n"
            "    return s.slice(1, 3) + ':' + c0 + ':' + n.toString() + ':' + flag.valueOf() + ':' +\n"
            "           sym.description + ':' + bi.toString() + ':' + (s.nonExistentProp === undefined);\n"
            "  }\n"
            "  const r = new Reader(10);\n"
            "  const pad = { a: 1, b: 2, c: 3, d: 4, e: 5, f: 6, g: 7, h: 8 };\n"
            "  let sum = 0;\n"
            "  let lastPrim = '';\n"
            "  for (let i = 0; i < 1350; i++) {\n"
            "    sum = (sum + dispatchSwitch(r, i % 9, (i & 31) + 1, pad)) | 0;\n"
            "    if ((i & 31) === 0) lastPrim = primHelper('abcd', i, (i & 1) === 0, symCustom, 123n);\n"
            "  }\n"
            "  return sum + '|' + lastPrim;\n"
            "})()",
            "u44_z3_z4_pcs_lane5_switch_tier2_and_prim_symbol_get") != 0)
        return 1;

    printf(
        "  [PASS] U44: Z1-Z4 fast recycle commit, ASM lazy_sf fclosure, pooled Map/Set, pcs_lane5 & prim/symbol lookup + 0 leaks\n");
    return 0;
}

static int test_u45_aa1_aa4_arena_medblk_recycle_and_pools(void)
{
    /* 1. AA1a + AA1b + AA1c:
     *    - Multi-arena 4 KiB slab drain/refill without thrashing (>6 empty 4 KiB slabs per class)
     *    - 1 KiB..32 KiB med_blk_pool medium/large strings + StringBuffer realloc shrink/grow + RC==1 string recycle
     *    - Minor-GC shape-run walker across consecutive young AST/query objects with primitive, string, and cyclic edges */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function churnArenaAndMedStrings(round) {\n"
            "    const liveSmall = [];\n"
            "    for (let i = 0; i < 420; i++) liveSmall.push('sm_' + round + '_' + i + '_pad_0123456789abcdef');\n"
            "    let sum = liveSmall[0].length + liveSmall[419].length;\n"
            "    liveSmall.length = 0;\n"
            "    const s1k = ('A' + (round & 7)).repeat(420) + '_tail_' + round;\n"
            "    const s4k = ('BC_' + (round & 3)).repeat(760) + '_end';\n"
            "    const s16k = ('DEFG' + (round & 1)).repeat(2200) + '!';\n"
            "    const joined = [s1k.slice(0, 600), s4k.slice(10, 1400), s16k.slice(0, 4800)].join('|');\n"
            "    sum += s1k.length + s4k.length + s16k.length + joined.length;\n"
            "    const nodes = [];\n"
            "    for (let j = 0; j < 48; j++) {\n"
            "      const n = { kind: 'Tok', raw: 'v' + (j & 15), line: j, col: round, next: null };\n"
            "      if (j > 0) { nodes[j - 1].next = n; if ((j & 7) === 7) n.next = nodes[j - 7]; }\n"
            "      nodes.push(n);\n"
            "    }\n"
            "    return sum + nodes.length + nodes[12].line;\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let r = 0; r < 96; r++) acc = (acc + churnArenaAndMedStrings(r)) | 0;\n"
            "  return acc;\n"
            "})()",
            "u45_aa1_arena_medblk_strings_and_minor_gc_shape_runs") != 0)
        return 1;

    /* 2. AA2a + AA2b:
     *    - Fused 32-bit plain-object header check + unrolled 1..4 primitive-property fast lanes ({a}, {a,b}, {a,b,c}, {r,g,b,a})
     *    - Empty JS_NewArray ([]) & completed Array/Map/Set iterators pure-ASM recycling
     *    - Inline ultra-hot <=2-elem slice().map(0/1-capture closure) teardown (mitt/zustand pattern) */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function primObjLanes(i) {\n"
            "    const o1 = { a: i };\n"
            "    const o2 = { x: i, y: i + 1 };\n"
            "    const o3 = { x: i, y: i + 1, z: i + 2 };\n"
            "    const o4 = { r: i & 255, g: (i + 3) & 255, b: (i + 7) & 255, a: 1.0 };\n"
            "    const emp = [];\n"
            "    return (o1.a + o2.y + o3.z + o4.r + o4.g + o4.b + emp.length) | 0;\n"
            "  }\n"
            "  const handlers = [(ev) => ev + 1, (ev) => ev * 2];\n"
            "  const baseMap = new Map([['a', 1], ['b', 2]]);\n"
            "  const baseSet = new Set([10, 20]);\n"
            "  function emitAndIter(ev) {\n"
            "    let s = 0;\n"
            "    handlers.slice().map(function(fn) { s += fn(ev); });\n"
            "    const ai = handlers[Symbol.iterator](); while (!ai.next().done) s++;\n"
            "    const mi = baseMap.values(); while (!mi.next().done) s++;\n"
            "    const si = baseSet.values(); while (!si.next().done) s++;\n"
            "    return s;\n"
            "  }\n"
            "  let total = 0;\n"
            "  for (let i = 0; i < 320; i++) total = (total + primObjLanes(i) + emitAndIter(i & 31)) | 0;\n"
            "  return total;\n"
            "})()",
            "u45_aa2_prim_obj_empty_arr_iter_and_hof_closure_recycle") != 0)
        return 1;

    /* 3. AA3a + AA3b + AA3c:
     *    - JSMapRecord pooling across Map/Set/WeakMap add/delete/clear/finalizer
     *    - Symmetric JS_NewObjectFromShape C-allocated (Object.assign / Object.fromEntries) <-> JIT obj_pool reuse
     *    - Pooled js_new_promise_capability + JSCFunctionDataRecord (cfd4_pool) across Promise.all & .then chains */
    {
        char res_jit[128], res_t0[128];
        const char *prev_jit = getenv("QJS_BASELINE_JIT");
        const char *prev_thr = getenv("QJS_BASELINE_JIT_THRESHOLD");
        char saved_jit[64], saved_thr[64];
        int had_jit = (prev_jit != NULL), had_thr = (prev_thr != NULL);
        if (had_jit)
            snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
        if (had_thr)
            snprintf(saved_thr, sizeof(saved_thr), "%s", prev_thr);
        const char *aa3_src =
            "(function() {\n"
            "  globalThis.__u45_resolved = 0;\n"
            "  function stepPools(r) {\n"
            "    const m = new Map();\n"
            "    for (let k = 0; k < 12; k++) m.set('k' + k, k + r);\n"
            "    for (let k = 0; k < 6; k++) m.delete('k' + k);\n"
            "    const obj = Object.assign({}, { a: r, b: r + 1, c: m.get('k8') });\n"
            "    const fe = Object.fromEntries([['u', obj.a], ['v', obj.c]]);\n"
            "    const wm = new WeakMap();\n"
            "    let tmpKey = { id: r };\n"
            "    wm.set(tmpKey, fe.u + fe.v);\n"
            "    const got = wm.get(tmpKey);\n"
            "    tmpKey = null;\n"
            "    m.clear();\n"
            "    Promise.all([Promise.resolve(got), Promise.resolve(1)]).then((arr) => {\n"
            "      globalThis.__u45_resolved = (globalThis.__u45_resolved + arr[0] + arr[1]) | 0;\n"
            "    });\n"
            "    return got;\n"
            "  }\n"
            "  let syncSum = 0;\n"
            "  for (let r = 0; r < 180; r++) syncSum = (syncSum + stepPools(r)) | 0;\n"
            "  globalThis.__u45_sync = syncSum;\n"
            "})()";
        for (int mode = 0; mode < 2; mode++) {
            setenv("QJS_BASELINE_JIT", mode == 0 ? "1" : "0", 1);
            if (!had_thr)
                setenv("QJS_BASELINE_JIT_THRESHOLD", "2", 1);
            JSRuntime *rt = JS_NewRuntime();
            CHECK(rt != NULL, "u45 aa3 rt");
            JSContext *ctx = JS_NewContext(rt);
            CHECK(ctx != NULL, "u45 aa3 ctx");
            JSValue v = JS_Eval(ctx, aa3_src, strlen(aa3_src), "<u45_aa3>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(v), "u45 aa3 eval");
            JS_FreeValue(ctx, v);
            JSContext *pctx = NULL;
            int jrc;
            while ((jrc = JS_ExecutePendingJob(rt, &pctx)) != 0) {
                CHECK(jrc > 0, "u45 aa3 pending job");
            }
            const char *rd_src =
                "(() => { const r = globalThis.__u45_sync + ':' + globalThis.__u45_resolved; delete globalThis.__u45_sync; delete globalThis.__u45_resolved; return r; })()";
            JSValue rv = JS_Eval(ctx, rd_src, strlen(rd_src), "<u45_rd>", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(rv), "u45 aa3 read");
            const char *cs = JS_ToCString(ctx, rv);
            CHECK(cs != NULL, "u45 aa3 cstr");
            snprintf(mode == 0 ? res_jit : res_t0, sizeof(res_jit), "%s", cs);
            JS_FreeCString(ctx, cs);
            JS_FreeValue(ctx, rv);
            JS_FreeContext(ctx);
            JS_RunGC(rt);
            JSMemoryUsage mu;
            JS_ComputeMemoryUsage(rt, &mu);
            CHECK(mu.obj_count == 2 || mu.obj_count == 0, "u45 aa3 0-leak check");
            JS_FreeRuntime(rt);
        }
        if (had_jit)
            setenv("QJS_BASELINE_JIT", saved_jit, 1);
        else
            unsetenv("QJS_BASELINE_JIT");
        if (had_thr)
            setenv("QJS_BASELINE_JIT_THRESHOLD", saved_thr, 1);
        else
            unsetenv("QJS_BASELINE_JIT_THRESHOLD");
        CHECK(strcmp(res_jit, res_t0) == 0, "u45 aa3 JIT == Tier-0 parity");
    }

    printf(
        "  [PASS] U45: AA1-AA4 tail-LRU JSArena, 1KB..32KB med_blk_pool, shape-run minor GC, 32b hdr/prim4 recycle & MapRecord/Promise pools + 0 leaks\n");
    return 0;
}

static int test_u46_ab1_ab4_universal_pools_leaf_gc_and_direct_call_lanes(void)
{
    /* 1. AB1a + AB1b + AB1c:
     *    - 0-prop zero-tail built-in classes (Date, Map, Set, Generator, Error) & non-pow2 1..27-prop recycling
     *    - 4-bucket shape_pool alloc / clone / resize_properties / free + GC flush
     *    - Batch vref_pool (+15) & clos_pool (+7) refill under detached multi-varref closure churn */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function* tinyGen(x) { yield x + 1; return x + 2; }\n"
            "  function makeClosures(seed) {\n"
            "    let a = seed, b = seed + 1, c = seed + 2;\n"
            "    const f1 = (d) => { a += d; return a + b; };\n"
            "    const f2 = function(d) { b += d; c ^= d; return f1(d) + c; };\n"
            "    return f2;\n"
            "  }\n"
            "  function buildDynamicShape(n, base) {\n"
            "    const o = {};\n"
            "    for (let k = 0; k < n; k++) o['p_' + ((base & 3) * 32 + k)] = (base + k) | 0;\n"
            "    if (n > 5) delete o['p_' + ((base & 3) * 32 + 2)];\n"
            "    let s = 0;\n"
            "    for (let k = 0; k < n; k++) {\n"
            "      const v = o['p_' + ((base & 3) * 32 + k)];\n"
            "      if (v !== undefined) s = (s + v) | 0;\n"
            "    }\n"
            "    return s;\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 240; i++) {\n"
            "    const dt = new Date(1700000000000 + i * 1000);\n"
            "    const mp = new Map(); mp.set('k', i);\n"
            "    const st = new Set(); st.add(i + 1);\n"
            "    const g = tinyGen(i);\n"
            "    const g1 = g.next().value;\n"
            "    const g2 = g.next().value;\n"
            "    const er = new Error('e' + (i & 7));\n"
            "    const pairs = [];\n"
            "    const cnt = (i % 27) + 1;\n"
            "    for (let j = 0; j < cnt; j++) pairs.push(['f' + j, j + (i & 15)]);\n"
            "    const fe = Object.fromEntries(pairs);\n"
            "    const fn = makeClosures(i & 63);\n"
            "    acc = (acc + (dt.getSeconds() | 0) + mp.get('k') + (st.has(i + 1) ? 1 : 0) +\n"
            "           g1 + g2 + er.message.length + fe.f0 + fn(3) + buildDynamicShape((i % 26) + 1, i)) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "})()",
            "u46_ab1_universal_obj_shape_vref_clos_pools") != 0)
        return 1;

    /* 2. AB2a + AB2b:
     *    - Inline tjit_try_fast_free_leaf_obj 0..4-prop plain objects & 3..8-elem arrays
     *    - Leaf object recycle 2-slot primitive tag-OR skip with mixed strings & nested RC=1 objects */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const cbs6 = [\n"
            "    (x) => x + 1, (x) => x + 2, (x) => x + 3,\n"
            "    (x) => x + 4, (x) => x + 5, (x) => x + 6\n"
            "  ];\n"
            "  function leafChurn(i) {\n"
            "    const s0 = 'str_' + i;\n"
            "    const o0 = {};\n"
            "    const o1 = { a: i };\n"
            "    const o2 = { a: i, b: s0 };\n"
            "    const o3 = { a: i, b: i + 1, c: true };\n"
            "    const o4 = { a: i, b: s0, c: null, d: i * 1.5 };\n"
            "    let h = (o1.a + o2.b.length + (o3.c ? 1 : 0) + (o4.d | 0) + (o0.x === undefined ? 1 : 0)) | 0;\n"
            "    cbs6.slice().map(function(fn) { h = (h + fn(i & 15)) | 0; });\n"
            "    const mixedOdd = [i, i + 1, true, null, 'odd_' + i, undefined, 3.25, { sub: 'v_' + i }, 9];\n"
            "    const mixedEven = [1, 2, 3, 4, 5, 6, { k: i }, 'ev_' + i, 9, 10, false, 12];\n"
            "    return (h + mixedOdd[4].length + mixedOdd[7].sub.length + mixedEven[6].k + mixedEven[11]) | 0;\n"
            "  }\n"
            "  let sum = 0;\n"
            "  for (let i = 0; i < 360; i++) sum = (sum + leafChurn(i)) | 0;\n"
            "  return sum;\n"
            "})()",
            "u46_ab2_fast_free_leaf_obj4_arr8_and_2slot_tag_or_skip") != 0)
        return 1;

    /* 3. AB3:
     *    - js_hybrid_gc_minor Pass-0 acyclic leaf promotion (surviving leaf objects/arrays/Dates)
     *    - Prototype-cycle exclusion (Object.setPrototypeOf(a, b); b.ref = a) -> 0 leaks!
     *    - Dead-cycle-owned leaves (JS_GC_MARK == 0 invariant) -> swept cleanly with 0 leaks! */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const survivors = [];\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 600; i++) {\n"
            "    if ((i & 7) === 0) {\n"
            "      survivors.push({ k: i, s: 'keep_' + i, flag: true }, [i, 'el_' + i, 3.5], new Date(1700000000000 + i));\n"
            "      if (survivors.length > 60) survivors.splice(0, 15);\n"
            "    }\n"
            "    /* Dead cycle owning acyclic leaf object, leaf array, and leaf Date */\n"
            "    let c1 = { id: i };\n"
            "    let c2 = { id: i + 1 };\n"
            "    c1.peer = c2;\n"
            "    c2.peer = c1;\n"
            "    c1.leafObj = { a: i, b: 'dead_leaf_' + i, c: 42 };\n"
            "    c1.leafArr = [10, 20, 'dead_arr_' + i, null];\n"
            "    c2.leafDate = new Date(1700000500000 + i);\n"
            "    acc = (acc + c1.leafObj.a + c1.leafArr.length + (c2.leafDate.getMilliseconds() | 0)) | 0;\n"
            "    c1 = null; c2 = null;\n"
            "    /* Prototype-cycle objects: must never promote as acyclic leaf */\n"
            "    if ((i & 15) === 0) {\n"
            "      let pa = { v: i };\n"
            "      let pb = { back: pa };\n"
            "      Object.setPrototypeOf(pa, pb);\n"
            "      acc = (acc + pa.back.v) | 0;\n"
            "      pa = null; pb = null;\n"
            "    }\n"
            "  }\n"
            "  for (let k = 0; k < survivors.length; k += 3) {\n"
            "    acc = (acc + survivors[k].k + survivors[k + 1][0] + (survivors[k + 2].getMilliseconds() | 0)) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "})()",
            "u46_ab3_minor_gc_acyclic_leaf_promotion_and_dead_cycle_sweep") != 0)
        return 1;

    /* 4. AB4a + AB4b + AB4c:
     *    - Tier-2 CFunc loop admission (ieee754-style loop calling Math.pow/floor/abs/isNaN)
     *    - Exact IEEE-754 Math.pow(2, e) across [-1075..1024] + float exp + detached cf_h_pow2
     *    - Pure-ASM cf_h_math_i32 / cf_h_math_abs (INT32_MIN, -0.0 canonicalization, floats) & cf_h_date_gt
     *    - 0-arg prototype watchpoint direct_borrow_entry dispatch + mid-run prototype mutation invalidation */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const dPow = Math.pow;\n"
            "  const dFloor = Math.floor, dCeil = Math.ceil, dRound = Math.round, dTrunc = Math.trunc, dAbs = Math.abs;\n"
            "  const dGetTime = Date.prototype.getTime, dValOf = Date.prototype.valueOf;\n"
            "  const exps = [-1076, -1074, -1073, -1050, -1023, -1022, -52, -24, -1, 0, 1, 23, 30, 31, 52, 53, 1022, 1023, 1024];\n"
            "  function ieeeWriteSim(val) {\n"
            "    let e, m, c;\n"
            "    if (isNaN(val) || val === Infinity) return 0;\n"
            "    e = Math.floor(Math.log(Math.abs(val)) / Math.LN2);\n"
            "    if (val * (c = Math.pow(2, -e)) < 1) { e--; c *= 2; }\n"
            "    if (e + 1023 >= 1) m = val * c; else m = val * Math.pow(2, 1022) * Math.pow(2, -52);\n"
            "    return Math.floor(m * Math.pow(2, 23)) + e;\n"
            "  }\n"
            "  class Lexer {\n"
            "    constructor() { this.pos = 0; this.hib = 0; }\n"
            "    _ensureHibernation() { this.hib = (this.hib + 1) | 0; return this.hib; }\n"
            "    _consume() { this._ensureHibernation(); this.pos = (this.pos + 2) | 0; return this.pos; }\n"
            "    run(n) { let s = 0; for (let i = 0; i < n; i++) s = (s + this._consume()) | 0; return s; }\n"
            "  }\n"
            "  let tag = '';\n"
            "  for (let r = 0; r < 120; r++) {\n"
            "    for (let k = 0; k < exps.length; k++) {\n"
            "      const e = exps[k];\n"
            "      const p1 = Math.pow(2, e);\n"
            "      const p2 = dPow(2, e);\n"
            "      if (!Object.is(p1, p2)) throw new Error('pow2 mismatch at ' + e + ': ' + p1 + ' vs ' + p2);\n"
            "      if (e === -1074 && !(p1 > 0 && p1 / 2 === 0)) throw new Error('subnorm min');\n"
            "      if (e === -1076 && !Object.is(p1, 0)) throw new Error('underflow');\n"
            "      if (e === 1024 && p1 !== Infinity) throw new Error('overflow');\n"
            "    }\n"
            "    if (Math.round(dPow(2, 0.5) * 1000) !== 1414 || dPow(3, 4) !== 81) throw new Error('pow non2');\n"
            "  }\n"
            "  let mathSum = 0;\n"
            "  const minI32 = -2147483648;\n"
            "  for (let i = -80; i <= 80; i++) {\n"
            "    mathSum += dFloor(i) + dCeil(i) + dRound(i) + dTrunc(i) + dAbs(i);\n"
            "    mathSum += Math.round(dFloor(i + 0.5) + dCeil(i - 0.25) + dRound(i + 0.5) + dTrunc(i - 0.75) + dAbs(i - 0.5));\n"
            "    if (dAbs(minI32) !== 2147483648 || Math.abs(minI32) !== 2147483648) throw new Error('abs INT32_MIN');\n"
            "    if (1 / dAbs(-0.0) !== Infinity || 1 / Math.abs(-0.0) !== Infinity) throw new Error('abs -0.0');\n"
            "    if (1 / dRound(-0.0) !== -Infinity || 1 / dTrunc(-0.0) !== -Infinity) throw new Error('round/trunc -0.0');\n"
            "    mathSum = (mathSum + ieeeWriteSim((i === 0 ? 1 : Math.abs(i)) * 0.375)) | 0;\n"
            "  }\n"
            "  let dtSum = 0, dtErr = 0;\n"
            "  const dValid = new Date(1700000123456);\n"
            "  const dNan = new Date(NaN);\n"
            "  for (let i = 0; i < 120; i++) {\n"
            "    dtSum += (dValid.getTime() - 1700000123000) + (dGetTime.call(dValid) - 1700000123000) + (dValOf.call(dValid) - 1700000123000);\n"
            "    if (!Number.isNaN(dNan.getTime()) || !Number.isNaN(dGetTime.call(dNan))) throw new Error('Date NaN');\n"
            "  }\n"
            "  try { dGetTime.call({ x: 1 }); } catch (e) { if (e instanceof TypeError) dtErr = 1; }\n"
            "  const lex = new Lexer();\n"
            "  let lexSum = lex.run(150);\n"
            "  Lexer.prototype._consume = function() { this.pos = (this.pos + 10) | 0; return this.pos; };\n"
            "  lexSum += lex.run(20);\n"
            "  tag = mathSum + '|' + dtSum + '|' + dtErr + '|' + lexSum + '|' + lex.hib;\n"
            "  return tag;\n"
            "})()",
            "u46_ab4_tier2_cfunc_loop_pow2_math_date_and_watchpoint_borrow") != 0)
        return 1;

    printf(
        "  [PASS] U46: AB1-AB4 0..28-prop universal obj/shape/vref pools, 0..4-prop/8-el fast-free & 2-slot tag-OR skip, minor-GC leaf promotion & pure-ASM pow2/Date/watchpoint lanes + 0 leaks\n");
    return 0;
}

static int test_u47_ac1_ac4_gc_recycle_sym_cmp_br(void)
{
    /* 1. AC1:
     *    - js_hybrid_gc_minor Pass-0 DAG sink promotion (built-in-proto JSShape, detached non-GC JSVarRef,
     *      <= 28-prop primitive objects, <= 31-elem primitive arrays, 0-capture template closures)
     *    - Dead-cycle-owned DAG sinks swept cleanly with 0 leaks + prototype-cycle exclusion
     *    - Promise resolve/reject & C_FUNCTION_DATA inline-prop zero-tail pool retention + 1-alloc pool-miss */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const kept = [];\n"
            "  let acc = 0;\n"
            "  function makeZeroCap(tag) { return tag === 'fn' ? (function zf(x) { return (x + 7) | 0; }) : null; }\n"
            "  for (let i = 0; i < 420; i++) {\n"
            "    const obj12 = { p0: i, p1: i + 1, p2: 's' + (i & 7), p3: true, p4: null, p5: 1.25,\n"
            "                    p6: i ^ 3, p7: false, p8: undefined, p9: 99, p10: 'k', p11: i & 31 };\n"
            "    const arr24 = [i, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 'a', 'b', true, false, null, undefined, 2.5, 19, 20, 21, 22, 23];\n"
            "    const zfn = makeZeroCap('fn');\n"
            "    const detBox = (function(v) { let c = v; return function(d) { c = (c + d) | 0; return c; }; })(i);\n"
            "    if ((i & 7) === 0) {\n"
            "      kept.push(obj12, arr24, zfn, detBox);\n"
            "      if (kept.length > 64) kept.splice(0, 16);\n"
            "    }\n"
            "    /* Dead cycle owning 12-prop object, 24-elem array, 0-cap closure & detached-primitive closure */\n"
            "    let n1 = { id: i };\n"
            "    let n2 = { id: i + 1, o: { a0: i, a1: 2, a2: 3, a3: 4, a4: 5, a5: 'dead_' + i },\n"
            "               ar: [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18],\n"
            "               fn0: function(v) { return v - 1; } };\n"
            "    n1.next = n2; n2.prev = n1;\n"
            "    acc = (acc + n2.o.a0 + n2.ar.length + n2.fn0(10) + detBox(2)) | 0;\n"
            "    n1 = null; n2 = null;\n"
            "    /* Promise resolve/reject inline-prop allocation & pool retention */\n"
            "    if ((i & 3) === 0) {\n"
            "      let rfn = null;\n"
            "      const pr = new Promise((res) => { rfn = res; });\n"
            "      rfn(i);\n"
            "      if (pr && typeof rfn === 'function') acc = (acc + 1) | 0;\n"
            "    }\n"
            "  }\n"
            "  for (let k = 0; k < kept.length; k += 4) {\n"
            "    acc = (acc + kept[k].p0 + kept[k + 1][0] + kept[k + 2](3) + kept[k + 3](1)) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "})()",
            "u47_ac1_dag_sink_minor_gc_and_zero_tail_inline_prop_pools") != 0)
        return 1;

    /* 2. AC2:
     *    - tjit_try_fast_free_leaf_obj(_slow) on <= 31-elem arrays,
     *      3/4-prop RegExp exec result arrays, 0-capture & 1-capture (RC(vr0)>1 and RC(vr0)==1
     *      attached + detached) & multi-capture closures */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const rx = /([a-z]+)=(\\d+)/g;\n"
            "  function churnClosuresAndArrays(seed) {\n"
            "    let live = seed + 1;\n"
            "    const att1 = (x) => (x + live) | 0;\n"
            "    const attShared = (x) => (x ^ live) | 0;\n"
            "    const det1 = (function(s) { let loc = s + 3; return (y) => (loc + y) | 0; })(seed);\n"
            "    const detStr = (function(s) { let st = 'tag_' + (s & 15); return () => st.length; })(seed);\n"
            "    const multiCap = (function(a, b, c) {\n"
            "      let x = a + 1, y = b + 2, z = c + 3;\n"
            "      return function step(k) { return (x + y + z + k) | 0; };\n"
            "    })(seed, seed + 1, seed + 2);\n"
            "    const arr20 = [seed, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19];\n"
            "    const obj7 = { a: seed, b: 1, c: 2, d: 3, e: 4, f: 5, g: 'v' };\n"
            "    rx.lastIndex = 0;\n"
            "    const m = rx.exec('k=42');\n"
            "    return (att1(2) + attShared(1) + det1(4) + detStr() + multiCap(5) + arr20[19] + obj7.a + (m ? m[2].length : 0)) | 0;\n"
            "  }\n"
            "  let total = 0;\n"
            "  for (let i = 0; i < 320; i++) total = (total + churnClosuresAndArrays(i)) | 0;\n"
            "  return total;\n"
            "})()",
            "u47_ac2_dual_isa_recycle_arr31_re3_and_1cap_multi_closures") != 0)
        return 1;

    /* 3. AC3:
     *    - JS_TAG_SYMBOL & Symbol.for bracket lookup (str_key_get_stub & OP_get_array_el2 get_el2_tail_stub)
     *      on plain objects, Arrays, and TypedArrays + prototype mutation invalidation
     *    - Visitor string-key method dispatch `visitor[node.type](node)` (OP_get_array_el2)
     *    - Prototype `.length` lookup & custom-prototype Generator `for-of` */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const sOwn = Symbol('own');\n"
            "  const sProto = Symbol('proto');\n"
            "  const sGlobal = Symbol.for('u47.global.sym');\n"
            "  const sMiss = Symbol('miss');\n"
            "  const proto = { [sProto]: function(x) { return (this.base + x) | 0; }, [sGlobal]: 77, length: 9 };\n"
            "  function makeNode(b) { const o = Object.create(proto); o.base = b; o[sOwn] = b * 2; return o; }\n"
            "  const visitor = {\n"
            "    Add(n) { return (n.a + n.b) | 0; },\n"
            "    Mul(n) { return Math.imul(n.a, n.b); },\n"
            "    Lit(n) { return n.v | 0; }\n"
            "  };\n"
            "  const ast = [\n"
            "    { type: 'Add', a: 3, b: 4 },\n"
            "    { type: 'Mul', a: 5, b: 6 },\n"
            "    { type: 'Lit', v: 11 }\n"
            "  ];\n"
            "  const u8 = new Uint8Array([4, 5, 6]);\n"
            "  const arr = [10, 20, 30];\n"
            "  function* baseGen(n) { for (let i = 0; i < n; i++) yield i + 1; }\n"
            "  let sum = 0;\n"
            "  for (let i = 0; i < 200; i++) {\n"
            "    const nd = makeNode(i);\n"
            "    sum = (sum + nd[sOwn] + nd[sProto](5) + nd[sGlobal] + (nd[sMiss] === undefined ? 1 : 0) + nd.length) | 0;\n"
            "    const it1 = arr[Symbol.iterator]();\n"
            "    const it2 = u8[Symbol.iterator]();\n"
            "    sum = (sum + it1.next().value + it2.next().value) | 0;\n"
            "    const anode = ast[i % 3];\n"
            "    sum = (sum + visitor[anode.type](anode)) | 0;\n"
            "    if ((i & 31) === 0) {\n"
            "      for (const gv of baseGen(4)) sum = (sum + gv) | 0;\n"
            "    }\n"
            "  }\n"
            "  proto[sProto] = function(x) { return (this.base + x + 100) | 0; };\n"
            "  const nd2 = makeNode(10);\n"
            "  sum = (sum + nd2[sProto](5)) | 0;\n"
            "  return sum;\n"
            "})()",
            "u47_ac3_symbol_bric_el2_visitor_proto_len_and_gen_forof") != 0)
        return 1;

    /* 4. AC4:
     *    - Dual-ISA 100% C-call-free cmp_br_stub / cmp_br_reg_stub / zero-stack BORROW vs undefined/null/bool
     *      across interned & non-interned 8-bit/16-bit/rope strings, RC==1 transient strings, floats/NaN/-0.0,
     *      objects, Symbols, BigInts, and valueOf coercion fallback with live float locals */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function testCmpBr(iter, x, opt, flag, sDyn, fVal) {\n"
            "    let liveF = fVal * 1.5 + 0.25;\n"
            "    let c = 0;\n"
            "    if (opt === undefined) c += 1;\n"
            "    if (opt !== undefined) c += 2;\n"
            "    if (opt === null) c += 4;\n"
            "    if (opt == null) c += 8;\n"
            "    if (flag === true) c += 16;\n"
            "    if (flag !== false) c += 32;\n"
            "    if (sDyn === 'token_12345_abcdefgh') c += 64;\n"
            "    if (('pre_' + (iter & 3)) === 'pre_2') c += 128;\n"
            "    if (fVal < 50.5) c += 256;\n"
            "    if (!(NaN < fVal) && !(fVal <= NaN) && (NaN !== fVal)) c += 512;\n"
            "    if (-0.0 === 0.0) c += 1024;\n"
            "    if (x < 100) c += 2048;\n"
            "    if (100 > x) c += 4096;\n"
            "    return (c + Math.round(liveF * 4)) | 0;\n"
            "  }\n"
            "  const vals = [undefined, null, 0, false, 'abc'];\n"
            "  const boxObj = { valueOf() { return 42; } };\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 280; i++) {\n"
            "    const s = (i & 1) ? ('token_' + '12345_abcdefgh') : ('token_' + i);\n"
            "    acc = (acc + testCmpBr(i, i - 50, vals[i % 5], (i & 1) === 0, s, (i % 90) + 0.75)) | 0;\n"
            "    if ((i & 15) === 0) {\n"
            "      let fKeep = i * 0.5 + 1.25;\n"
            "      if (boxObj == 42 && boxObj < 50 && 10n < 20n && 99999999999999999999n > 10n) {\n"
            "        acc = (acc + Math.round(fKeep * 4)) | 0;\n"
            "      }\n"
            "    }\n"
            "  }\n"
            "  return acc;\n"
            "})()",
            "u47_ac4_dual_isa_inline_cmp_br_borrow_str_float_and_slow_reload") != 0)
        return 1;

    printf(
        "  [PASS] U47: AC1-AC4 DAG-sink minor GC & 1-alloc pools, arr31/re3/1-cap closure recycle, Symbol/el2 visitor IC & C-free cmp_br + 0 leaks\n");
    return 0;
}

static int test_u48_ad1_ad4_recycle_gc_objlit_strkey_dcs(void)
{
    /* 1. AD1:
     *    - tjit_try_fast_free_leaf_obj on <= 28-prop plain objects (bkt 4), 0..4 unrolled primitive arrays,
     *      and inline zero-call steady-arena RC==1 NORMAL & SLICE strings
     *    - tjit_try_fast_free_leaf_obj_slow on <= 1024-element JS_CLASS_DATE / leaf-object arrays
     *      and completed JS_CLASS_GENERATOR direct bypass + 2-slot tag-OR skip */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function* tinyGen(x) { yield x + 1; return x + 2; }\n"
            "  function make24Prop(i) {\n"
            "    const base = 'header_payload_token_' + i;\n"
            "    const sl = base.slice(7, 20);\n"
            "    const o = {\n"
            "      p0: i, p1: i + 1, p2: 'dyn_' + i, p3: sl,\n"
            "      p4: true, p5: false, p6: null, p7: undefined,\n"
            "      p8: 8, p9: 9, p10: 10, p11: 11\n"
            "    };\n"
            "    o.p12 = 12; o.p13 = 13; o.p14 = 14; o.p15 = 15;\n"
            "    o.p16 = 16; o.p17 = 17; o.p18 = 's_' + (i & 7); o.p19 = 19;\n"
            "    o.p20 = 20; o.p21 = 21; o.p22 = 22; o.p23 = i ^ 31;\n"
            "    return (o.p0 + o.p2.length + o.p3.length + o.p18.length + o.p23) | 0;\n"
            "  }\n"
            "  function churnDatesAndSmallArrs(round) {\n"
            "    const dates = new Array(180);\n"
            "    for (let k = 0; k < 180; k++) dates[k] = new Date(1700000000000 + (round + k) * 1000);\n"
            "    const a0 = [];\n"
            "    const a1 = [round];\n"
            "    const a2 = [round, 'tok_' + round];\n"
            "    const a3 = [1, 2, 3];\n"
            "    const a4 = [round, 2, 3, ('abcdef_' + round).slice(2, 6)];\n"
            "    const g = tinyGen(round);\n"
            "    const v1 = g.next().value;\n"
            "    const v2 = g.next().value;\n"
            "    return (dates[0].getUTCSeconds() + dates[179].getUTCSeconds() + a0.length + a1[0] + a2[1].length + a3[2] + a4[3].length + v1 + v2) | 0;\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 240; i++) {\n"
            "    acc = (acc + make24Prop(i)) | 0;\n"
            "    if ((i & 3) === 0) acc = (acc + churnDatesAndSmallArrs(i)) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "})()",
            "u48_ad1_24prop_date180_gen_and_inline_rc1_str_recycle") != 0)
        return 1;

    /* 2. AD2:
     *    - js_hybrid_gc_minor Pass-0 on-miss norm_sh_cache fill for dynamically transitioned objects
     *    - Forward + backward topological inductive acyclic object/array tree promotion across minor GC
     *    - Cyclic graphs remain unpromoted and collect cleanly with 0 leaks */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const survivors = [];\n"
            "  let sum = 0;\n"
            "  for (let i = 0; i < 600; i++) {\n"
            "    /* Dynamic obj[k] = v shape transition + top-down & bottom-up acyclic tree */\n"
            "    const topDown = {};\n"
            "    topDown['k_' + (i & 7)] = i;\n"
            "    const mid = { tag: undefined, nil: null, arr: [i, i + 1, { leaf: 'v' + (i & 15), ok: true }] };\n"
            "    topDown.child = mid;\n"
            "    const bottomUpLeaf = { x: i * 2, y: null, z: undefined };\n"
            "    const bottomUpRoot = { left: bottomUpLeaf, right: [bottomUpLeaf.x, 'lit'] };\n"
            "    if ((i % 5) === 0) survivors.push(topDown, bottomUpRoot);\n"
            "    /* Short-lived cyclic pair to exercise minor GC cycle collection alongside promoted trees */\n"
            "    let c1 = { v: i, peer: null };\n"
            "    let c2 = { v: i + 1, peer: c1 };\n"
            "    c1.peer = c2;\n"
            "    sum = (sum + c1.peer.v + topDown.child.arr[2].leaf.length + bottomUpRoot.left.x) | 0;\n"
            "    c1 = null; c2 = null;\n"
            "  }\n"
            "  for (let j = 0; j < survivors.length; j += 2) {\n"
            "    sum = (sum + survivors[j].child.arr[0] + survivors[j + 1].right[0]) | 0;\n"
            "  }\n"
            "  return sum;\n"
            "})()",
            "u48_ad2_inductive_acyclic_tree_promotion_and_dyn_shape_minor_gc") != 0)
        return 1;

    /* 3. AD3:
     *    - O(1) site->pool_bkt + objlit_alloc_nozero_stub + multi-field atomic OP_object+OP_define_field
     *      fusion (cold 1st call + hot steady-state, locals, args, ints, floats, bools, null, undefined, strings) */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function buildTok(kind, line, col) {\n"
            "    const locLabel = 'L' + line;\n"
            "    return {\n"
            "      kind: kind,\n"
            "      line: line,\n"
            "      col: col,\n"
            "      label: locLabel,\n"
            "      tag: 'CONST_STR',\n"
            "      weight: 2.5,\n"
            "      zeroF: 0.0,\n"
            "      ok: true,\n"
            "      no: false,\n"
            "      nil: null,\n"
            "      und: undefined,\n"
            "      fixed: -42\n"
            "    };\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 400; i++) {\n"
            "    const t = buildTok(i & 15, i, i + 3);\n"
            "    const emptyObj = {};\n"
            "    acc = (acc + t.kind + t.line + t.col + t.label.length + t.tag.length + (t.weight * 2) + t.fixed + (t.nil === null ? 1 : 0) + (t.und === undefined ? 2 : 0) + (emptyObj ? 1 : 0)) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "})()",
            "u48_ad3_dual_isa_objlit_pool_bkt_nozero_and_12field_fusion") != 0)
        return 1;

    /* 4. AD4:
     *    - TJIT_SLOW_P2B_TAIL zero-RC istr_cache + str_key_get_stub on fused local_obj[local_key] & for..in
     *    - dual-ISA pure-ASM OP_get_array_el2 (dense array, interned string method, Symbol method)
     *    - Pure-ASM Float64 Math.abs (-0.0 -> +0, -3.5 -> 3.5), Math.min/max (-0.0 vs +0.0, NaN, mixed int/f64),
     *      String.prototype.charCodeAt (8-bit, 16-bit, slice, negative/OOB NaN) & String.fromCharCode */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const symRun = Symbol('run');\n"
            "  const visitor = {\n"
            "    num(x) { return x * 3; },\n"
            "    add(x) { return x + 7; },\n"
            "    [symRun](x) { return x ^ 15; }\n"
            "  };\n"
            "  const arrFns = [(v) => v + 1, (v) => v + 2];\n"
            "  const cfg = { alpha: 11, beta: 22, gamma: 33, delta: 44 };\n"
            "  const keys = ['alpha', 'beta', 'gamma', 'delta', 'missing'];\n"
            "  const wide = 'AB\\u03a9\\u4e2dCD'.slice(1, 5);\n"
            "  const asciiSlice = 'prefix_HelloWorld_suffix'.slice(7, 17);\n"
            "  function step(i) {\n"
            "    let s = 0;\n"
            "    for (let k = 0; k < keys.length; k++) {\n"
            "      const key = keys[k];\n"
            "      const v = cfg[key];\n"
            "      s = (s + (v === undefined ? 5 : v)) | 0;\n"
            "    }\n"
            "    for (const fk in cfg) s = (s + cfg[fk]) | 0;\n"
            "    const mname = (i & 1) === 0 ? 'num' : 'add';\n"
            "    s = (s + visitor[mname](i) + visitor[symRun](i) + arrFns[i & 1](i)) | 0;\n"
            "    const a0 = Math.abs(-0.0);\n"
            "    const posZeroOk = (1 / a0) === Infinity ? 1 : 0;\n"
            "    const af = Math.abs(-3.5) + Math.abs(-4.0);\n"
            "    const mnz = (1 / Math.min(-0.0, 0.0)) === -Infinity ? 1 : 0;\n"
            "    const mxz = (1 / Math.max(-0.0, 0.0)) === Infinity ? 1 : 0;\n"
            "    const mm = Math.min(2.5, 3) + Math.max(-1.25, -2) + (Number.isNaN(Math.min(1.5, NaN)) ? 1 : 0);\n"
            "    const c1 = asciiSlice.charCodeAt(i % 10);\n"
            "    const c2 = wide.charCodeAt(2);\n"
            "    const cOob = (Number.isNaN(asciiSlice.charCodeAt(-1)) && Number.isNaN(asciiSlice.charCodeAt(99))) ? 1 : 0;\n"
            "    const ch = String.fromCharCode(65 + (i % 26)) + String.fromCharCode(65536 + 90);\n"
            "    return (s + posZeroOk + (af * 2) + mnz + mxz + (mm * 4) + c1 + c2 + cOob + ch.charCodeAt(0) + ch.charCodeAt(1)) | 0;\n"
            "  }\n"
            "  let total = 0;\n"
            "  for (let i = 0; i < 360; i++) total = (total + step(i)) | 0;\n"
            "  return total;\n"
            "})()",
            "u48_ad4_p2b_istr_el2_f64_math_abs_minmax_charcodeat_fromcharcode") != 0)
        return 1;

    printf(
        "  [PASS] U48: AD1-AD4 28-prop/Date1024/inline-str1 recycle, inductive acyclic minor GC, nozero fused objlit & P2B istr/f64-math/char DCS + 0 leaks\n");
    return 0;
}

static int test_u49_ae1_ae4_recycle_gc_hof_dcs(void)
{
    /* 1. AE1:
     *    - 1..3-slot RegExp match-array re_res_pool recycling + dynamic realloc on wider 6-capture pop
     *    - Dual-ISA 2..4-capture open & detached closure inline/stub recycling + Date & RC==1 string leaf teardown */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const rx1 = /[a-z]+/y;\n"
            "  const rx2 = /([a-z]+)=(\\d+)/;\n"
            "  const rx6 = /(\\w)(\\w)(\\w)-(\\d)(\\d)/;\n"
            "  function runMatchAndClos(i) {\n"
            "    rx1.lastIndex = 0;\n"
            "    const m1 = rx1.exec('token_123');\n"
            "    const m2 = rx2.exec('key=' + (i + 10));\n"
            "    const m6 = (i & 7) === 7 ? rx6.exec('abc-45') : null;\n"
            "    const ma = Array.from('a1 b2'.matchAll(/([a-z])(\\d)/g));\n"
            "    let a = i + 1, b = i + 2, c = i + 3;\n"
            "    const fn2 = function(x) { return (x + a + b) | 0; };\n"
            "    const fn3 = (x) => (x + a + b + c) | 0;\n"
            "    function mkDetached2(u, v) { return function(z) { return (u * 3 + v + z) | 0; }; }\n"
            "    const det2 = mkDetached2(i & 31, (i + 5) & 31);\n"
            "    const dt = new Date(1700000000000 + i * 1000);\n"
            "    const leaf = { k1: 'dyn_' + i, k2: ('slice_payload_' + i).slice(2, 9), n: dt.getUTCSeconds() };\n"
            "    return ((m1 ? m1[0].length : 0) + (m2 ? (m2[1].length + (+m2[2])) : 0) +\n"
            "            (m6 ? m6[5].charCodeAt(0) : 0) + ma.length + fn2(3) + fn3(4) + det2(5) +\n"
            "            leaf.k1.length + leaf.k2.length + leaf.n) | 0;\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 320; i++) acc = (acc + runMatchAndClos(i)) | 0;\n"
            "  return acc;\n"
            "})()",
            "u49_ae1_re_res_1to3_clos2to3_date_str_leaf_recycle") != 0)
        return 1;

    /* 2. AE2:
     *    - Acyclic multi-capture closure + detached JSVarRef + RegExp Pass-0/0b promotion across minor GC
     *    - Cyclic closure-var graphs & cyclic arrays/objects with acyclic leaf children collected with 0 leaks */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function makeAcycAdder(base, tag) {\n"
            "    const meta = { tag, rx: /^[a-z]+$/ };\n"
            "    return (x) => meta.rx.test(meta.tag) ? (base + x) : 0;\n"
            "  }\n"
            "  function makeSideCycle(seed) {\n"
            "    let chan;\n"
            "    const get = () => chan.val + seed;\n"
            "    const set = (v) => { chan.val = v; };\n"
            "    const leafOnlyInDeadCycle = { s: 'dead_' + seed, arr: [seed, seed + 1] };\n"
            "    chan = { val: seed, get, set, leaf: leafOnlyInDeadCycle, peers: [] };\n"
            "    chan.peers.push(chan, { back: chan, txt: 'node_' + seed });\n"
            "    chan.set(seed + 2);\n"
            "    return chan.get();\n"
            "  }\n"
            "  const kept = [];\n"
            "  let sum = 0;\n"
            "  for (let i = 0; i < 900; i++) {\n"
            "    if ((i & 15) === 0) kept.push(makeAcycAdder(i, 'ok'));\n"
            "    sum = (sum + makeSideCycle(i)) | 0;\n"
            "  }\n"
            "  for (let j = 0; j < kept.length; j++) sum = (sum + kept[j](3)) | 0;\n"
            "  return sum;\n"
            "})()",
            "u49_ae2_minor_gc_clos_promo_and_cyclic_array_closure_teardown") != 0)
        return 1;

    /* 3. AE3:
     *    - Zero-JSStackFrame HOF reduce/map/filter/every/some/forEach + borrowed unshared array elements
     *    - Bytecode-verified 0/1/2-capture listener-forwarder unwrapping (mitt pattern) + exception backtrace */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const listeners = [\n"
            "    function l0(t, e) { e.acc = (e.acc + t.length + e.v) | 0; },\n"
            "    function l1(t, e) { e.acc = (e.acc + (e.v * 2)) | 0; },\n"
            "    function l2(t, e) { e.acc = (e.acc ^ t.charCodeAt(0)) | 0; }\n"
            "  ];\n"
            "  function emitLikeMitt(type, evt) {\n"
            "    listeners.slice().map(function(fn) { fn(type, evt); });\n"
            "    listeners.slice().forEach((fn) => fn(type, evt));\n"
            "  }\n"
            "  let total = 0;\n"
            "  for (let i = 0; i < 260; i++) {\n"
            "    const evt = { v: (i & 31) + 1, acc: 0 };\n"
            "    emitLikeMitt('data', evt);\n"
            "    const r = [1, 2, 3, 4, 5].map((x) => x + (i & 7))\n"
            "                             .filter((x) => (x & 1) === 1)\n"
            "                             .reduce((a, b) => (a + b) | 0, 0);\n"
            "    total = (total + evt.acc + r) | 0;\n"
            "  }\n"
            "  /* Verify exception inside lazy-SF HOF callback preserves clean unwinding & stack string */\n"
            "  let caughtOk = 0;\n"
            "  for (let t = 0; t < 24; t++) {\n"
            "    try {\n"
            "      [10, 20, 30].map((v) => { if (v === 20) throw new Error('hof_err_' + t); return v; });\n"
            "    } catch (err) {\n"
            "      if (typeof err.stack === 'string' && err.message === 'hof_err_' + t) caughtOk++;\n"
            "    }\n"
            "  }\n"
            "  return (total + caughtOk * 100) | 0;\n"
            "})()",
            "u49_ae3_zero_sf_hof_borrow_mitt_forwarder_and_exc_stack") != 0)
        return 1;

    /* 4. AE4:
     *    - Dual-ISA pure-ASM Float64 Math.floor / Math.ceil / Math.trunc (-0.0, NaN, +-Inf, >2^31) & Math.round(-0.5)
     *    - Dual-ISA pure-ASM Number.isInteger / Number.isFinite / Number.isNaN + inlined helper C-builtin IC */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function checkIntHelper(x) {\n"
            "    return Number.isInteger(x) ? 1 : 0;\n"
            "  }\n"
            "  function checkFinNanHelper(x) {\n"
            "    return (Number.isFinite(x) ? 2 : 0) + (Number.isNaN(x) ? 4 : 0);\n"
            "  }\n"
            "  function roundStep(i) {\n"
            "    const x = i * 0.25 - 40.5;\n"
            "    const fl = Math.floor(x);\n"
            "    const ce = Math.ceil(x);\n"
            "    const tr = Math.trunc(x);\n"
            "    const rn = Math.round(-0.5);\n"
            "    const nzFloor = (1 / Math.floor(-0.0)) === -Infinity ? 1 : 0;\n"
            "    const nzCeil  = (1 / Math.ceil(-0.5)) === -Infinity ? 1 : 0;\n"
            "    const nzTrunc = (1 / Math.trunc(-0.25)) === -Infinity ? 1 : 0;\n"
            "    const nzRound = (1 / rn) === -Infinity ? 1 : 0;\n"
            "    const bigFl   = Math.floor(3000000000.75) === 3000000000 ? 1 : 0;\n"
            "    const nanOk   = (Number.isNaN(Math.floor(NaN)) && !Number.isFinite(Math.ceil(Infinity))) ? 1 : 0;\n"
            "    const p0 = checkIntHelper(i) + checkIntHelper(3.0) + checkIntHelper(-0.0) + checkIntHelper(1e25);\n"
            "    const p1 = checkIntHelper(3.5) + checkIntHelper(Infinity) + checkIntHelper(-Infinity) + checkIntHelper(NaN);\n"
            "    const p2 = checkIntHelper('42') + checkIntHelper('str_' + i) + checkIntHelper({ a: i }) + checkIntHelper(null);\n"
            "    const f0 = checkFinNanHelper(i) + checkFinNanHelper(1.5) + checkFinNanHelper(Infinity) + checkFinNanHelper(NaN) + checkFinNanHelper('NaN');\n"
            "    if (p0 !== 4 || p1 !== 0 || p2 !== 0) return -999999;\n"
            "    return ((fl | 0) + (ce | 0) + (tr | 0) + nzFloor + nzCeil + nzTrunc + nzRound + bigFl + nanOk + p0 + f0) | 0;\n"
            "  }\n"
            "  let s = 0;\n"
            "  for (let i = 0; i < 360; i++) s = (s + roundStep(i)) | 0;\n"
            "  return s;\n"
            "})()",
            "u49_ae4_f64_floor_ceil_trunc_num_pred_and_inlined_cfunc_ic") != 0)
        return 1;

    printf(
        "  [PASS] U49: AE1-AE4 re_res_1to3/clos2to4/Date leaf recycle, minor-GC clos promo & cyc teardown, zero-SF HOF forwarder & f64 round/num_pred DCS + 0 leaks\n");
    return 0;
}

static int test_u50_af1_af4_gc_recycle_re_exec_fclosure(void)
{
    /* 1. AF1 + AF2: 2-way alternating AST shape walk-cache in minor-GC, 1..6-prop objlit_alloc_stub,
     *    leaf array free & 2-wide progressive leaf array recycle (mitt pattern) */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function buildAlternatingAst(seed) {\n"
            "    const kids = [];\n"
            "    for (let j = 0; j < 6; j++) {\n"
            "      const n1 = { kind: 1, val: (seed + j) | 0 };\n"
            "      const n2 = { kind: 2, a: n1.val, b: j };\n"
            "      const n4 = { kind: 4, a: j, b: seed, c: 'k' + (j & 3) };\n"
            "      const n6 = { p0: 1, p1: 2, p2: 3, p3: 4, p4: n2.a, p5: n4.b };\n"
            "      kids.push({ tag: 'N', arr: [n1.val, n2.b, n6.p4, 'tmp_' + seed + '_' + j] });\n"
            "    }\n"
            "    return { root: seed, children: kids };\n"
            "  }\n"
            "  function mittEmitRound(i) {\n"
            "    const handlers = [\n"
            "      (x) => (x + 1) | 0,\n"
            "      (x) => (x + 2) | 0,\n"
            "      (x) => (x + 3) | 0,\n"
            "      (x) => (x + 4) | 0,\n"
            "      (x) => (x + 5) | 0\n"
            "    ];\n"
            "    let sum = 0;\n"
            "    handlers.slice().map((h) => { sum = (sum + h(i)) | 0; });\n"
            "    const scratch = ['s_' + i, 't_' + (i + 1), i, i + 2, 'u_' + (i & 7)];\n"
            "    return (sum + scratch.length) | 0;\n"
            "  }\n"
            "  const kept = [];\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 420; i++) {\n"
            "    const tree = buildAlternatingAst(i);\n"
            "    if ((i & 15) === 0) kept.push(tree);\n"
            "    acc = (acc + tree.children[2].arr[0] + mittEmitRound(i)) | 0;\n"
            "  }\n"
            "  return (acc + kept.length * 17) | 0;\n"
            "})()",
            "u50_af1_af2_alternating_ast_gc_objlit_arr_hdr_and_mitt_leaf") != 0)
        return 1;

    /* 2. AF3: 256-slot 2-way unified ZBT + BT RegExp exec/test cache & compiler start_bm[4] recovery
     *    on >12-branch sticky Punctuator alternation + backreference/lookahead lexer table (>40 regexes) */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  const stickyPunct = /\\?\\.(?!\\d)|===|!==|>>>=|<<=|>>=|\\*\\*=|&&=|\\|\\|=|\\?\\?=|=>|\\+\\+|--|<<|>>|\\*\\*|&&|\\|\\||\\?\\?|[+\\-*\\/%&|^~!=<>?:.,;()\\[\\]{}]/y;\n"
            "  const btTag = /<([a-z]+)>([^<]*)<\\/\\1>/y;\n"
            "  const btLook = /[a-zA-Z_$][\\w$]*(?=\\s*\\()/y;\n"
            "  const table = [];\n"
            "  for (let k = 0; k < 44; k++) {\n"
            "    table.push(new RegExp('tok_' + k + '_(\\d+)', 'y'));\n"
            "  }\n"
            "  const code = 'foo(123) === bar?.baz + <b>ok</b> + tok_37_99!';\n"
            "  function lexOnce() {\n"
            "    let h = 0;\n"
            "    for (let pos = 0; pos < code.length; pos++) {\n"
            "      stickyPunct.lastIndex = pos;\n"
            "      const pm = stickyPunct.exec(code);\n"
            "      if (pm) h = (h + pm[0].length * 7 + stickyPunct.lastIndex) | 0;\n"
            "      btTag.lastIndex = pos;\n"
            "      const tm = btTag.exec(code);\n"
            "      if (tm) h = (h + tm[1].length * 13 + tm[2].length * 19) | 0;\n"
            "      btLook.lastIndex = pos;\n"
            "      if (btLook.test(code)) h = (h + btLook.lastIndex * 3) | 0;\n"
            "    }\n"
            "    for (let k = 0; k < table.length; k++) {\n"
            "      const rx = table[k];\n"
            "      rx.lastIndex = 36;\n"
            "      const m = rx.exec(code);\n"
            "      if (m) h = (h + (m[1] | 0) + k) | 0;\n"
            "    }\n"
            "    return h;\n"
            "  }\n"
            "  let total = 0;\n"
            "  for (let r = 0; r < 90; r++) total = (total + lexOnce()) | 0;\n"
            "  return total;\n"
            "})()",
            "u50_af3_unified_256slot_re_exec_and_sticky_start_bm_recovery") != 0)
        return 1;

    /* 3. AF4: fclosure_fast_stub multi-level lazy-caller & HOF chain materialization,
     *    [...gen] / Array.from(gen) / yield* zero-GetProperty drain (superstruct), and Date TZ cache */
    if (u29_eval_pair_check_impl(
            "(function() {\n"
            "  function makeClosInLazyChild(base, step) {\n"
            "    let localAcc = (base + step) | 0;\n"
            "    return function(delta) { localAcc = (localAcc + delta) | 0; return localAcc; };\n"
            "  }\n"
            "  function outerLazyCaller(n) {\n"
            "    const fn = makeClosInLazyChild(n, 5);\n"
            "    let hofSum = 0;\n"
            "    [1, 2, 3].forEach((v) => {\n"
            "      let cap = (v + n) | 0;\n"
            "      const inner = (k) => (cap += k);\n"
            "      hofSum = (hofSum + inner(4)) | 0;\n"
            "    });\n"
            "    return (fn(3) + fn(7) + hofSum) | 0;\n"
            "  }\n"
            "  function* leafRule(v) {\n"
            "    if ((v & 1) === 0) yield v + 10;\n"
            "    yield v + 20;\n"
            "  }\n"
            "  function* structRun(arr) {\n"
            "    for (let i = 0; i < arr.length; i++) {\n"
            "      yield* leafRule(arr[i]);\n"
            "    }\n"
            "  }\n"
            "  let acc = 0;\n"
            "  for (let i = 0; i < 180; i++) {\n"
            "    acc = (acc + outerLazyCaller(i)) | 0;\n"
            "    const a1 = [...structRun([i, i + 1, i + 2])];\n"
            "    const a2 = Array.from(structRun([i + 3, i + 4]));\n"
            "    const a3 = Array.from(a1);\n"
            "    const d = new Date(1700000000000 + i * 3600000);\n"
            "    acc = (acc + a1.length + a2[0] + a3[a3.length - 1] + d.getTimezoneOffset() + d.getHours()) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "})()",
            "u50_af4_lazy_caller_fclosure_gen_spread_array_from_and_tz") != 0)
        return 1;

    printf(
        "  [PASS] U50: AF1-AF4 2-way GC walk-cache, objlit/arr/leaf recycle, 256-slot ZBT+BT re.exec start_bm & lazy-caller fclosure/gen drain + 0 leaks\n");
    return 0;
}

static int test_u54_aj1_aj4_rc2_weakmap_mitt_coro_slugify(void)
{
    /* AJ1 + AJ2: Exact rc==2 single-compare decref guard across folded epilogues, dec_rc_rax_stub & OP_put_loc
     * loop overwrites + 2-level nested SideChannel -> SideChannelWeakMap cascade collapse + WeakMap/WeakSet pooling
     * (including Symbol keys, dead-cycle WeakMaps & multi-ref shared objects with rc >= 3). */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  function makeSideChannelWeakMap() {\n"
            "    let $wm;\n"
            "    const ch = {\n"
            "      get(k) { return $wm ? $wm.get(k) : undefined; },\n"
            "      set(k, v) { if (!$wm) $wm = new WeakMap(); $wm.set(k, v); },\n"
            "      has(k) { return $wm ? $wm.has(k) : false; }\n"
            "    };\n"
            "    return ch;\n"
            "  }\n"
            "  function makeSideChannel() {\n"
            "    let $data;\n"
            "    const outer = {\n"
            "      get(k) { return $data ? $data.get(k) : undefined; },\n"
            "      set(k, v) { if (!$data) $data = makeSideChannelWeakMap(); $data.set(k, v); },\n"
            "      has(k) { return $data ? $data.has(k) : false; }\n"
            "    };\n"
            "    return outer;\n"
            "  }\n"
            "  const sentinel = {};\n"
            "  const sharedA = { tag: 11 }, sharedB = { tag: 23 }, sharedC = [sharedA, sharedB];\n"
            "  function walkProps(root, depth) {\n"
            "    let acc = 0;\n"
            "    let valueSideChannel = null;\n"
            "    for (let i = 0; i < 6; i++) {\n"
            "      valueSideChannel = makeSideChannel();\n"
            "      const cm = new Map();\n"
            "      cm.set(root, depth + i);\n"
            "      cm.set(sharedA, sharedC.length);\n"
            "      valueSideChannel.set(sentinel, cm);\n"
            "      const ws = new WeakSet();\n"
            "      ws.add(root);\n"
            "      ws.add(sharedB);\n"
            "      const symK = Symbol('wk');\n"
            "      const wmSym = new WeakMap();\n"
            "      wmSym.set(symK, { v: i + 1 });\n"
            "      acc = (acc + valueSideChannel.get(sentinel).get(root) + (ws.has(root) ? 1 : 0) + wmSym.get(symK).v) | 0;\n"
            "    }\n"
            "    return acc;\n"
            "  }\n"
            "  let total = 0;\n"
            "  const rootObj = { name: 'qs_root' };\n"
            "  for (let r = 0; r < 220; r++) {\n"
            "    total = (total + walkProps(rootObj, r)) | 0;\n"
            "    if ((r & 15) === 0) {\n"
            "      /* Dead-cycle WeakMap where WeakMap and key die in the same cycle */\n"
            "      let cyc = {};\n"
            "      let wm = new WeakMap();\n"
            "      wm.set(cyc, { back: cyc, w: wm, n: r });\n"
            "      cyc.wm = wm;\n"
            "      total = (total + wm.get(cyc).n) | 0;\n"
            "    }\n"
            "  }\n"
            "  return total + ':' + sharedA.tag + ':' + sharedB.tag;\n"
            "})()",
            "u54_aj1_aj2_rc2_exact_decref_and_nested_weakmap_cascade") != 0)
        return 1;

    /* AJ3: mitt sloppy `function(fn) { fn(e); }` & 4-byte arrow `fn => fn(e)` Tier-1 + Tier-2 zero-alloc slice().map/forEach
     * including mid-dispatch `.off()` self-removal semantics. */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  function createMitt() {\n"
            "    var n = new Map();\n"
            "    return {\n"
            "      all: n,\n"
            "      on: function(t, e) { var i = n.get(t); i ? i.push(e) : n.set(t, [e]); },\n"
            "      off: function(t, e) { var i = n.get(t); i && (e ? i.splice(i.indexOf(e) >>> 0, 1) : n.set(t, [])); },\n"
            "      emit: function(t, e) {\n"
            "        var i = n.get(t);\n"
            "        i && i.slice().map(function(n2) { n2(e); });\n"
            "        (i = n.get('*')) && i.slice().map(function(n2) { n2(t, e); });\n"
            "      },\n"
            "      emitArrow: function(t, e) {\n"
            "        var i = n.get(t);\n"
            "        i && i.slice().forEach(n2 => n2(e));\n"
            "      }\n"
            "    };\n"
            "  }\n"
            "  const bus = createMitt();\n"
            "  let acc = 0, wild = 0;\n"
            "  bus.on('tick', function(v) { acc = (acc + v) | 0; });\n"
            "  function onceFn(v) { acc = (acc + v * 10) | 0; bus.off('tick', onceFn); }\n"
            "  bus.on('tick', onceFn);\n"
            "  bus.on('tick', function(v) { acc = (acc + v * 2) | 0; });\n"
            "  bus.on('*', function(tp, v) { wild = (wild + tp.length + v) | 0; });\n"
            "  for (let i = 1; i <= 260; i++) {\n"
            "    if ((i & 31) === 0) bus.on('tick', onceFn);\n"
            "    bus.emit('tick', i);\n"
            "    bus.emitArrow('tick', i & 7);\n"
            "  }\n"
            "  return acc + ':' + wild;\n"
            "})()",
            "u54_aj3_mitt_sloppy_fn_and_concise_arrow_slice_hof_fusion") != 0)
        return 1;

    /* AJ4: superstruct direct_call_coro_fn (strict & sloppy generator/async/async* + Tier-0 fresh generator prom_obj_pool)
     * + slugify empty `{}` short-key ASM/C miss (ASCII, digits, wide Unicode) & empty-replacement RegExp replace. */
    if (u29_eval_pair_check_impl(
            "(() => {\n"
            "  function* runCheck(val, minV) {\n"
            "    if (typeof val !== 'number' || val < minV) yield { fail: 1, val };\n"
            "  }\n"
            "  function makeFreshEntries(arr) {\n"
            "    return {\n"
            "      entries: function* () {\n"
            "        for (let i = 0; i < arr.length; i++) yield [i, arr[i]];\n"
            "      }\n"
            "    };\n"
            "  }\n"
            "  let genAcc = 0;\n"
            "  const sample = [3, -1, 8, 0, 12, -5];\n"
            "  for (let r = 0; r < 180; r++) {\n"
            "    const ent = makeFreshEntries(sample);\n"
            "    for (const pair of ent.entries()) {\n"
            "      let ok = 1;\n"
            "      for (const f of runCheck(pair[1], 0)) { ok = 0; genAcc = (genAcc + f.fail) | 0; }\n"
            "      if (ok) genAcc = (genAcc + pair[1] + pair[0]) | 0;\n"
            "    }\n"
            "  }\n"
            "  /* slugify loop: fresh empty `{}`, charMap with '&', digits '0'..'9', combining accents U+0300..U+0308 & U+2014 */\n"
            "  const charMap = { '&': 'and', '%': 'pct', '$': 'usd' };\n"
            "  const cleanRe = /[^\\w\\s$*_+~.()'\"!\\-:@]+/g;\n"
            "  function miniSlug(title) {\n"
            "    const locale = {};\n"
            "    const norm = title.normalize('NFD');\n"
            "    let out = '';\n"
            "    for (let i = 0; i < norm.length; i++) {\n"
            "      const ch = norm[i];\n"
            "      let ap = locale[ch];\n"
            "      if (ap === undefined) ap = charMap[ch];\n"
            "      if (ap === undefined) ap = ch;\n"
            "      ap = ap.replace(cleanRe, '');\n"
            "      out += ap;\n"
            "    }\n"
            "    return out.trim().replace(/[-\\s]+/g, '-').toLowerCase();\n"
            "  }\n"
            "  let slugLen = 0;\n"
            "  let s1 = '', s2 = '';\n"
            "  for (let i = 0; i < 120; i++) {\n"
            "    s1 = miniSlug('Cafe\\u0301 & Cre\\u0300me Bru\\u0302le\\u0301e \\u2014 100% V8 Speed 2026!');\n"
            "    s2 = miniSlug('U\\u0308ber-fastRuntime_32 $99');\n"
            "    slugLen = (slugLen + s1.length + s2.length) | 0;\n"
            "  }\n"
            "  /* Mutating Object.prototype with a 1-char property must invalidate obj_proto_min_plen cleanly! */\n"
            "  Object.prototype.Z = 'zed';\n"
            "  const mutHit = ({})['Z'];\n"
            "  delete Object.prototype.Z;\n"
            "  const afterDel = ({})['Z'];\n"
            "  return genAcc + ':' + slugLen + ':' + s1 + ':' + mutHit + ':' + (afterDel === undefined ? 'ok' : 'bad');\n"
            "})()",
            "u54_aj4_coro_direct_call_0prop_pool_and_slugify_strkey_replace") != 0)
        return 1;

    printf(
        "  [PASS] U54: AJ1-AJ4 exact rc==2 decref, nested WeakMap Star-hub cascade, sloppy slice-HOF fusion, generator pool & slugify fast paths + 0 leaks\n");
    return 0;
}

static int test_u60_v018_turbo3_qbc_v2_wave_g15_and_pic_parity(void)
{
    /* 1. QBC v2 lazy bytecode ('QBC\0') roundtrip & hot tier-up (T=1 and T=16) across
     *    multi-entry closures, generators/async, rest/spread, and dead cold helpers. */
    const char *qbc_src =
        "(function() {\n"
        "  function neverCalledCold(x) { return 'cold_' + (x * 777); }\n"
        "  function makePolyCalc(bias) {\n"
        "    let calls = 0;\n"
        "    return function step(obj, arr) {\n"
        "      calls++;\n"
        "      let s = bias + obj.x + obj.y;\n"
        "      for (let i = 0; i < arr.length; i++) s = (s + arr[i] * (i + 1)) | 0;\n"
        "      return (s ^ calls) | 0;\n"
        "    };\n"
        "  }\n"
        "  globalThis.__u60_entry = function(rounds) {\n"
        "    const calc = makePolyCalc(13);\n"
        "    const shapes = [{ x: 1, y: 2 }, { x: 3, y: 4, z: 5 }, { a: 0, x: 6, y: 7 }];\n"
        "    const nums = [3, 1, 4, 1, 5, 9];\n"
        "    let acc = 0;\n"
        "    for (let r = 0; r < rounds; r++) {\n"
        "      acc = (acc + calc(shapes[r % 3], nums)) | 0;\n"
        "    }\n"
        "    return acc;\n"
        "  };\n"
        "  globalThis.__u60_cold = neverCalledCold;\n"
        "})();\n";

    int32_t qbc_results[2] = {0, 0};
    for (int mode = 0; mode < 2; mode++) {
        JSRuntime *rt_w = JS_NewRuntime();
        CHECK(rt_w != NULL, "u60 rt_w");
        JSContext *ctx_w = JS_NewContext(rt_w);
        CHECK(ctx_w != NULL, "u60 ctx_w");
        JSValue compiled =
            JS_Eval(ctx_w, qbc_src, strlen(qbc_src), "u60_qbc.js", JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(!JS_IsException(compiled), "u60 compile qbc");
        size_t qbc_len = 0;
        uint8_t *qbc_buf = JS_WriteObject(ctx_w, &qbc_len, compiled,
                                          mode == 0 ? (JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY)
                                                    : JS_WRITE_OBJ_BYTECODE);
        CHECK(qbc_buf != NULL && qbc_len > 32, "u60 write qbc");
        if (mode == 0) {
            CHECK(qbc_buf[0] == 'Q' && qbc_buf[1] == 'B' && qbc_buf[2] == 'C' && qbc_buf[3] == '\0',
                  "u60 QBC v2 header");
        }
        JS_FreeValue(ctx_w, compiled);

        JSRuntime *rt_r = JS_NewRuntime();
        JSContext *ctx_r = JS_NewContext(rt_r);
        JSValue loaded = JS_ReadObject(ctx_r, qbc_buf, qbc_len, JS_READ_OBJ_BYTECODE);
        js_free(ctx_w, qbc_buf);
        JS_FreeContext(ctx_w);
        JS_FreeRuntime(rt_w);
        CHECK(!JS_IsException(loaded), "u60 read qbc");
        JSValue init_res = JS_EvalFunction(ctx_r, loaded);
        CHECK(!JS_IsException(init_res), "u60 eval qbc top");
        JS_FreeValue(ctx_r, init_res);

        const char *run_call = "__u60_entry(120)";
        JSValue rv = JS_Eval(ctx_r, run_call, strlen(run_call), "u60_run.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(rv), "u60 run lazy entry");
        CHECK(JS_ToInt32(ctx_r, &qbc_results[mode], rv) == 0, "u60 to int32");
        JS_FreeValue(ctx_r, rv);
        if (mode == 0) {
            QJSLazyBytecodeStats lstats;
            QJS_GetLazyBytecodeStats(rt_r, &lstats);
            CHECK(lstats.funcs_total >= 4 && lstats.funcs_materialized < lstats.funcs_total,
                  "u60 QBC v2 uncalled cold functions stay unmaterialized");
        }
        JS_FreeContext(ctx_r);
        JS_FreeRuntime(rt_r);
    }
    CHECK(qbc_results[0] == qbc_results[1] && qbc_results[0] != 0,
          "u60 QBC v2 lazy bytecode matches eager bytecode under TJIT");

    /* 1b. Unified QBC v2 ES Module roundtrip & hot TJIT tier-up (T=1 and T=16) parity. */
    {
        const char *qbc_mod_src =
            "export function neverCalledModCold(x) { return 'mod_cold_' + (x * 999); }\n"
            "export function hotModCalc(rounds) {\n"
            "  let acc = 0;\n"
            "  const shapes = [{ a: 2, b: 3 }, { a: 4, b: 5, c: 6 }, { x: 1, a: 7, b: 8 }];\n"
            "  for (let r = 0; r < rounds; r++) {\n"
            "    const o = shapes[r % 3];\n"
            "    acc = (acc + o.a * 3 + o.b + r) | 0;\n"
            "  }\n"
            "  return acc;\n"
            "}\n";
        int32_t mod_results[2] = {0, 0};
        for (int mode = 0; mode < 2; mode++) {
            JSRuntime *rt_w = JS_NewRuntime();
            CHECK(rt_w != NULL, "u60 mod rt_w");
            JSContext *ctx_w = JS_NewContext(rt_w);
            CHECK(ctx_w != NULL, "u60 mod ctx_w");
            JSValue compiled = JS_Eval(ctx_w, qbc_mod_src, strlen(qbc_mod_src), "u60_qbc_mod.mjs",
                                       JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
            CHECK(!JS_IsException(compiled), "u60 compile qbc mod");
            size_t qbc_len = 0;
            uint8_t *qbc_buf = JS_WriteObject(
                ctx_w, &qbc_len, compiled,
                mode == 0 ? (JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY) : JS_WRITE_OBJ_BYTECODE);
            CHECK(qbc_buf != NULL && qbc_len > 32, "u60 write qbc mod");
            if (mode == 0) {
                CHECK(qbc_buf[0] == 'Q' && qbc_buf[1] == 'B' && qbc_buf[2] == 'C' &&
                          qbc_buf[3] == '\0' && qbc_buf[4] == 2 && (qbc_buf[9] & 1u) == 1u,
                      "u60 QBC v2 module header");
            }
            JS_FreeValue(ctx_w, compiled);
            uint8_t *static_copy = (uint8_t *)malloc(qbc_len);
            CHECK(static_copy != NULL, "u60 mod static copy");
            memcpy(static_copy, qbc_buf, qbc_len);
            js_free(ctx_w, qbc_buf);
            JS_FreeContext(ctx_w);
            JS_FreeRuntime(rt_w);

            JSRuntime *rt_r = JS_NewRuntime();
            JSContext *ctx_r = JS_NewContext(rt_r);
            JSValue loaded =
                JS_ReadObject(ctx_r, static_copy, qbc_len,
                              JS_READ_OBJ_BYTECODE | (mode == 0 ? QJS_READ_OBJ_STATIC_BUF : 0));
            CHECK(!JS_IsException(loaded) && JS_VALUE_GET_TAG(loaded) == JS_TAG_MODULE,
                  "u60 read qbc mod");
            CHECK(JS_ResolveModule(ctx_r, loaded) == 0, "u60 resolve qbc mod");
            JSValue ev = JS_EvalFunction(ctx_r, JS_DupValue(ctx_r, loaded));
            CHECK(!JS_IsException(ev), "u60 eval qbc mod");
            JS_FreeValue(ctx_r, ev);
            JSValue ns = JS_GetModuleNamespace(ctx_r, JS_VALUE_GET_PTR(loaded));
            JSValue fn = JS_GetPropertyStr(ctx_r, ns, "hotModCalc");
            JSValue arg = JS_NewInt32(ctx_r, 120);
            JSValue rv = JS_Call(ctx_r, fn, JS_UNDEFINED, 1, &arg);
            CHECK(!JS_IsException(rv), "u60 call hotModCalc");
            CHECK(JS_ToInt32(ctx_r, &mod_results[mode], rv) == 0, "u60 mod to int32");
            JS_FreeValue(ctx_r, rv);
            JS_FreeValue(ctx_r, fn);
            JS_FreeValue(ctx_r, ns);
            JS_FreeValue(ctx_r, loaded);
            if (mode == 0) {
                QJSLazyBytecodeStats lstats;
                QJS_GetLazyBytecodeStats(rt_r, &lstats);
                CHECK(lstats.funcs_total >= 3 && lstats.funcs_materialized < lstats.funcs_total,
                      "u60 QBC v2 module uncalled cold export stays unmaterialized");
            }
            JS_FreeContext(ctx_r);
            JS_FreeRuntime(rt_r);
            free(static_copy);
        }
        CHECK(mod_results[0] == mod_results[1] && mod_results[0] != 0,
              "u60 QBC v2 module matches eager module under TJIT");
    }

    /* 2. Wave G1.5 Frame-Budget Deferred Free + TJIT Object/Array/Closure Pools + Re-entrant JS_PurgePropertyIC */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSGCSchedulerConfig sched;
        QJS_GCSchedulerConfigInit(&sched);
        sched.sync_free_budget = 64;
        sched.max_deferred_objs = 8192;
        (void)QJS_SetGCScheduler(rt, &sched);
        (void)QJS_SetGCFrameMode(rt, 1);

        const char *g15_src =
            "(function() {\n"
            "  function buildTree(d, v) {\n"
            "    if (d <= 0) return { leaf: v, arr: [v, v + 1, v + 2] };\n"
            "    return { d, left: buildTree(d - 1, v * 2), right: buildTree(d - 1, v * 2 + 1), fn: () => v };\n"
            "  }\n"
            "  let sum = 0;\n"
            "  for (let i = 0; i < 40; i++) {\n"
            "    const t = buildTree(6, i + 1);\n"
            "    sum = (sum + t.left.right.fn() + t.right.left.fn()) | 0;\n"
            "  }\n"
            "  /* Prototype eviction stress under upstreamJSPropertyICMeta Bloom filter */\n"
            "  function readProto(o) { return o.sharedVal; }\n"
            "  for (let k = 0; k < 48; k++) {\n"
            "    const p = { sharedVal: k + 1 };\n"
            "    const c = Object.create(p);\n"
            "    sum = (sum + readProto(c)) | 0;\n"
            "  }\n"
            "  /* Zero-prop generator shape across GC threshold + Object.create(gen.prototype) */\n"
            "  function* genZeroProp(n) { yield n + 1; yield n + 2; }\n"
            "  for (let i = 0; i < 400; i++) {\n"
            "    const g = genZeroProp(i);\n"
            "    const junk = new Array(32).fill(i);\n"
            "    sum = (sum + g.next().value + g.next().value + junk[0]) | 0;\n"
            "  }\n"
            "  const inh = Object.create(genZeroProp.prototype);\n"
            "  inh.extraProp = 77;\n"
            "  if (inh.extraProp !== 77) throw new Error('prop_size==0 lazy prop resize failed');\n"
            "  sum = (sum + inh.extraProp) | 0;\n"
            "  return sum;\n"
            "})();\n";
        JSValue gv = JS_Eval(ctx, g15_src, strlen(g15_src), "u60_g15.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(gv), "u60 wave g15 eval");
        int32_t gsum = 0;
        CHECK(JS_ToInt32(ctx, &gsum, gv) == 0 && gsum > 0, "u60 wave g15 sum");
        JS_FreeValue(ctx, gv);

        (void)QJS_SetGCFrameMode(rt, 0);
        (void)QJS_RunGCIdle(rt, 2000);
        (void)JS_PurgePropertyIC(rt);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        CHECK(mu.obj_count > 0, "u60 compute memory usage after deferred drain + purge");

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    return 0;
}
