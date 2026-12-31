/* QuickJS-Turbo TJIT Unit Tests: Part 1 (U1..U31) */
static int test_u1_tier_up_and_call_ic(void)
{
    const char *src =
        "function f1(a, b, c) { return (a | 0) + (b === undefined ? 10 : b) + (c === undefined ? 100 : c); }\n"
        "function f2(a, b) { 'use strict'; return (this === undefined ? 1 : 0) + a - (b || 0); }\n"
        "function f3(a) { return typeof this === 'object' ? a * 2 : -999; }\n"
        "function f4(a, b) { arguments[0] = a + 5; return arguments[0] + (b || 0); }\n"
        "function f5(a) { return a ^ 7; }\n"
        "const fns = [f1, f2, f3, f4, f5];\n"
        "function dispatch(fn, x) { return fn(x); }\n"
        "function overCall(fn, x) { return fn(x, x + 1, x + 2, 'extra_' + x, { k: x }); }\n"
        "let acc = 0;\n"
        "for (let r = 0; r < 80; r++) {\n"
        "  acc += dispatch(fns[r % 2], r);      /* 2-way poly */\n"
        "  acc += dispatch(fns[r % 4], r);      /* 4-way poly */\n"
        "  acc += dispatch(fns[r % 5], r);      /* 5-way megamorphic */\n"
        "  acc += overCall(f1, r);\n"
        "  acc += f1.apply(null, [r]);\n"
        "}\n"
        "acc;\n";
    return run_js_expect_i32("u1_call_ic", src, 66700);
}

static int test_u2_pic_and_epoch_eviction(void)
{
    const char *src =
        "function Base() {}\n"
        "Base.prototype.shared = 10;\n"
        "function makeShape(kind, v) {\n"
        "  const o = new Base();\n"
        "  if (kind === 0) { o.a = v; }\n"
        "  else if (kind === 1) { o.b = 1; o.a = v; }\n"
        "  else if (kind === 2) { o.c = 1; o.b = 2; o.a = v; }\n"
        "  else if (kind === 3) { o.d = 1; o.a = v; }\n"
        "  else if (kind === 4) { o.e = 1; o.a = v; }\n"
        "  else { o.f = 1; o.g = 2; o.a = v; }\n"
        "  return o;\n"
        "}\n"
        "function readHot(o, k) { return o.a + o.shared + (o[k] || 0); }\n"
        "let sum = 0;\n"
        "for (let i = 0; i < 120; i++) {\n"
        "  if (i === 60) Base.prototype.shared = 100; /* prototype epoch invalidation mid-run! */\n"
        "  const o = makeShape(i % 6, i);\n"
        "  if (i % 15 === 0) { o.tmp = 9; delete o.tmp; } /* dictionary mode transition! */\n"
        "  sum += readHot(o, i % 2 === 0 ? 'a' : 'missingKey');\n"
        "}\n"
        "sum;\n";
    return run_js_expect_i32("u2_pic_epoch", src, 17370);
}

static int test_u3_dual_gear_overflow_and_ta_licm(void)
{
    const char *src = "function overflowLoop(limit, step) {\n"
                      "  let s = 0x7fffff00;\n"
                      "  for (let i = 0; i < limit; i++) s = s + step;\n"
                      "  return s - 0x7fffff00;\n"
                      "}\n"
                      "function negZeroCheck(x) {\n"
                      "  let z = x * 0;\n"
                      "  return (1 / z === -Infinity) ? 1 : 0;\n"
                      "}\n"
                      "function taAndDv(n) {\n"
                      "  const i32 = new Int32Array(n);\n"
                      "  const f64 = new Float64Array(n);\n"
                      "  const ab = new ArrayBuffer(16);\n"
                      "  const dv = new DataView(ab);\n"
                      "  dv.setUint32(0, 0x12345678, false);\n"
                      "  dv.setUint32(4, 0x12345678, true);\n"
                      "  const dyn = [1, 2, 3];\n"
                      "  for (let i = 0; i < n; i++) {\n"
                      "    i32[i] = i * 3 - 5;\n"
                      "    f64[i] = i32[i] * 0.5;\n"
                      "    if (i < 20) dyn.push(i);\n"
                      "  }\n"
                      "  let acc = 0;\n"
                      "  for (let i = 0; i < n; i++) acc += (f64[i] * 2) | 0;\n"
                      "  const be = dv.getUint32(0, false);\n"
                      "  const le = dv.getUint32(4, true);\n"
                      "  return acc + dyn.length + (be === le ? 100 : 0);\n"
                      "}\n"
                      "let ok = 0;\n"
                      "for (let k = 0; k < 40; k++) {\n"
                      "  if (overflowLoop(100, 10) === 1000) ok++;\n"
                      "  ok += negZeroCheck(-3);\n"
                      "}\n"
                      "ok + taAndDv(64);\n";
    return run_js_expect_i32("u3_gear_overflow_ta", src, 5987);
}

static int test_u4_bailout_gosub_catch_fast_iter(void)
{
    const char *src =
        "let closedCount = 0;\n"
        "const ArrIterProto = Object.getPrototypeOf([][Symbol.iterator]());\n"
        "function nestedTryForOf(arr, stopAt) {\n"
        "  let total = 0, fin = 0;\n"
        "  try {\n"
        "    for (const v of arr) {\n"
        "      try {\n"
        "        if (v === stopAt) throw new Error('stop_' + v);\n"
        "        total += v;\n"
        "      } finally {\n"
        "        fin += 1;\n"
        "      }\n"
        "    }\n"
        "  } catch (e) {\n"
        "    if (String(e.message).startsWith('stop_')) total += 1000;\n"
        "  }\n"
        "  return total * 10 + fin;\n"
        "}\n"
        "const data = [1, 2, 3, 4, 5, 6, 7, 8];\n"
        "let res = 0;\n"
        "for (let i = 0; i < 40; i++) res += nestedTryForOf(data, i % 2 === 0 ? 5 : 99);\n"
        "/* Now install a custom return() on ArrayIteratorPrototype to verify materialization! */\n"
        "ArrIterProto.return = function() { closedCount++; return { value: undefined, done: true }; };\n"
        "for (let i = 0; i < 10; i++) res += nestedTryForOf(data, 4);\n"
        "delete ArrIterProto.return;\n"
        "res + closedCount * 100;\n";
    return run_js_expect_i32("u4_bailout_gosub_iter", src, 315730);
}

static int test_u5_inliner_sro_and_stacktrace(void)
{
    const char *src =
        "function stepA(x) { return { lo: x + 1, hi: x * 2 }; }\n"
        "function stepB(x) { return { lo: x + 3, hi: x * 3 }; }\n"
        "function runSro(fn, n) {\n"
        "  let s = 0;\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    const { lo, hi } = fn(i);\n"
        "    s += lo + hi;\n"
        "  }\n"
        "  return s;\n"
        "}\n"
        "function inlinedBoom(v) {\n"
        "  if (v === 37) throw new TypeError('inl_boom');\n"
        "  return v + 1;\n"
        "}\n"
        "function callerWithInline(n) {\n"
        "  let s = 0;\n"
        "  for (let i = 0; i < n; i++) s += inlinedBoom(i);\n"
        "  return s;\n"
        "}\n"
        "let total = 0;\n"
        "for (let k = 0; k < 30; k++) {\n"
        "  total += runSro(k % 2 === 0 ? stepA : stepB, 20);\n"
        "  total += callerWithInline(20);\n"
        "}\n"
        "let caughtStackOk = 0;\n"
        "try {\n"
        "  callerWithInline(50);\n"
        "} catch (e) {\n"
        "  if (e instanceof TypeError && String(e.stack).includes('callerWithInline')) caughtStackOk = 777;\n"
        "}\n"
        "total + caughtStackOk;\n";
    return run_js_expect_i32("u5_inliner_sro", src, 27207);
}

static int test_u6_coroutines_and_map_iter(void)
{
    const char *src = "function* genSeq(n) {\n"
                      "  try {\n"
                      "    for (let i = 0; i < n; i++) yield i * 2;\n"
                      "  } finally {\n"
                      "    globalThis.__genFin = (globalThis.__genFin || 0) + 1;\n"
                      "  }\n"
                      "}\n"
                      "async function* asyncSeq(n) {\n"
                      "  for (let i = 1; i <= n; i++) {\n"
                      "    const v = await Promise.resolve(i);\n"
                      "    yield v * 3;\n"
                      "  }\n"
                      "}\n"
                      "async function consumeAll() {\n"
                      "  let s = 0;\n"
                      "  for (let r = 0; r < 25; r++) {\n"
                      "    for (const x of genSeq(6)) {\n"
                      "      s += x;\n"
                      "      if (x === 6) break; /* triggers generator .return() & finally! */\n"
                      "    }\n"
                      "    for await (const y of asyncSeq(4)) s += y;\n"
                      "    const m = new Map([['a', 1], ['b', 2], ['c', 3]]);\n"
                      "    for (const [k, v] of m) s += k.length + v;\n"
                      "  }\n"
                      "  globalThis.__asyncOut = s + globalThis.__genFin;\n"
                      "}\n"
                      "globalThis.__genFin = 0;\n"
                      "globalThis.__asyncOut = 0;\n"
                      "consumeAll();\n"
                      "0;\n";

    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue v = JS_Eval(ctx, src, strlen(src), "u6_coro", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(v), "eval u6_coro");
    JS_FreeValue(ctx, v);
    for (;;) {
        JSContext *ctx1 = NULL;
        int jrc = JS_ExecutePendingJob(rt, &ctx1);
        if (jrc == 0)
            break;
        CHECK(jrc > 0, "u6 pending job");
    }
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue out = JS_GetPropertyStr(ctx, g, "__asyncOut");
    int32_t out_i32 = 0;
    CHECK(JS_ToInt32(ctx, &out_i32, out) == 0 && out_i32 == (25 * (12 + 30 + 9)) + 25,
          "u6 async + gen + map exact result (1300)");
    JS_FreeValue(ctx, out);
    JS_FreeValue(ctx, g);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}

static int test_u7_json_and_regexp_parity(void)
{
    const char *src =
        "let score = 0;\n"
        "for (let i = 0; i < 40; i++) {\n"
        "  const obj = { id: i, name: 'item_\"' + i + '\"_\\u00e9', tags: [1, true, null, 'ok'] };\n"
        "  const s = JSON.stringify(obj);\n"
        "  const p = JSON.parse(s);\n"
        "  if (p.id === i && p.tags.length === 4 && p.name.endsWith('\\u00e9')) score++;\n"
        "  const rev = JSON.parse(s, (k, v) => (k === 'id' ? v + 10 : v));\n"
        "  if (rev.id === i + 10) score++;\n"
        "  const m = /item_\"(\\d+)\"_/u.exec(p.name);\n"
        "  if (m && Number(m[1]) === i) score++;\n"
        "}\n"
        "score;\n";
    return run_js_expect_i32("u7_json_regexp", src, 120);
}

static int test_u8_perf_map_emission(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    if (!jit_env || jit_env[0] != '1')
        return 0;

    char map_path[512];
    snprintf(map_path, sizeof(map_path), "%s/qjs_tjit_unit_perf_%d.map", tjit_test_tmp_dir(),
             (int)getpid());
    unlink(map_path);
    setenv("QJS_JIT_PERF_MAP_PATH", map_path, 1);

    int rc = run_js_expect_i32(
        "u8_perf_map.js",
        "function perfLeaf(x) { return (x + 1) | 0; }\n"
        "function perfTargetFn(fn, n) { let s = 0; for (let i = 0; i < n; i++) s = (s + fn(i)) | 0; return s; }\n"
        "let total = 0; for (let k = 0; k < 200; k++) total += perfTargetFn(perfLeaf, 8);\n"
        "total;\n",
        9500);
    unsetenv("QJS_JIT_PERF_MAP_PATH");
    CHECK(rc == 0, "u8 perfTargetFn result");

    FILE *fp = fopen(map_path, "r");
    CHECK(fp != NULL, "perf map file created");
    char line[512];
    int saw_t1 = 0, saw_t2 = 0;
    while (fgets(line, sizeof(line), fp)) {
        unsigned long long addr = 0, sz = 0;
        char sym[256] = {0};
        if (sscanf(line, "%llx %llx %255s", &addr, &sz, sym) == 3 && addr != 0 && sz != 0) {
            if (strstr(sym, "tjit_T1:perfTargetFn@") != NULL)
                saw_t1 = 1;
            if (strstr(sym, "tjit_T2:perfTargetFn@") != NULL)
                saw_t2 = 1;
        }
    }
    fclose(fp);
    unlink(map_path);
#if defined(__x86_64__) || defined(_M_X64)
    CHECK(saw_t1 && saw_t2, "perf map recorded both Tier-1 and Tier-2 symbols for perfTargetFn");
#else
    (void)saw_t2;
    CHECK(saw_t1, "perf map recorded Tier-1 symbol for perfTargetFn");
#endif
    return 0;
}

extern uint32_t lre_rjit_debug_compiled_count(int cbuf_type);
extern uint32_t lre_rjit_debug_zero_bt_count(int cbuf_type);

static int test_u10_nibble8_rjit_parity(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    const int jit_on = !(jit_env && (jit_env[0] == '0' || jit_env[0] == 'n' || jit_env[0] == 'N'));
    const char *src =
        "const gU10Re = [\n"
        "  /\\s+([A-Za-z0-9_]+)=(\\d+)/g,\n"
        "  /^\\s+|\\s+$/gm,\n"
        "  /[()[\\]{};,:]+/g,\n"
        "  /(GET|POST|PUT|DELETE|PATCH|HEAD) \\/([a-z0-9/_-]+)/g,\n"
        "  /\\b(WARN|ERROR|FATAL):(\\d+)/g,\n"
        "  /authorization:\\s*bearer\\s+([A-Za-z0-9._-]+)/gi,\n"
        "  /[0-9a-f]{4}-[0-9a-f]{4}/gi,\n"
        "  /[\\xc0-\\xd6\\xd8-\\xf6\\xf8-\\xff]{3,12}/g,\n"
        "  /[\\x09\\x1b !09@AZa~\\x85\\x9a\\xa0\\xb5\\xc9\\xd8\\xe9\\xff](\\d+)/g\n"
        "];\n"
        "function collectExec(re, s, fn) {\n"
        "  re.lastIndex = 0;\n"
        "  const out = [];\n"
        "  let m;\n"
        "  while ((m = re.exec(s)) !== null) out.push(fn(m));\n"
        "  return out;\n"
        "}\n"
        "function runU10Nibble8() {\n"
        "  let acc = 0;\n"
        "  const [reWs8, reTrimMl, rePunct, reHttp, reLogWb, reBearer, reHex, reLatin1, reMerged12] = gU10Re;\n"
        "  /* 1. 8-bit \\s (0x09..0x0D, 0x20, 0xA0 Latin-1 NBSP) across all 0..31 byte alignments + multiline CFG */\n"
        "  for (let pad = 0; pad < 32; pad++) {\n"
        "    const s = 'x'.repeat(pad) + '\\talpha=11 \\x0bbeta=22\\x0c\\x0dgamma=33\\xa0delta=44';\n"
        "    const hits = collectExec(reWs8, s, m => (+m[2]));\n"
        "    if (hits.length !== 4 || hits[0] + hits[1] + hits[2] + hits[3] !== 110) return -201;\n"
        "    const trimmed = ('  \\xa0lineA\\t \\n\\tlineB\\xa0  ').replace(reTrimMl, '');\n"
        "    if (trimmed !== 'lineA\\nlineB') return -202;\n"
        "    acc += 110 + pad;\n"
        "  }\n"
        "  /* 2. 9-byte non-contiguous ASCII punctuation/delimiter class across 3 high-nibble rows */\n"
        "  for (let pad = 0; pad < 24; pad++) {\n"
        "    const s = 'ident'.repeat(4) + '_'.repeat(pad) + '(arg1,arg2){stmt1;arr[0]:val}';\n"
        "    const p = s.match(rePunct);\n"
        "    if (!p || p.join('|') !== '(|,|){|;|[|]:|}') return -203;\n"
        "    acc += p.length;\n"
        "  }\n"
        "  /* 3. Multi-branch HTTP verb alternation + word-boundary-prefixed alternation (CFG start-set walk) */\n"
        "  for (let pad = 0; pad < 24; pad++) {\n"
        "    const hStr = '200_ok_keepalive_'.repeat(3) + 'z'.repeat(pad) + 'GET /api/v1 | POST /auth/login | DELETE /item/9';\n"
        "    const hm = collectExec(reHttp, hStr, m => m[1] + ':' + m[2]);\n"
        "    if (hm.length !== 3 || hm[0] !== 'GET:api/v1' || hm[2] !== 'DELETE:item/9') return -204;\n"
        "    const lStr = 'INFO:1|DEBUG:2|PREWARN:99|' + 'q'.repeat(pad) + '|WARN:10|ERROR:25|FATAL:40';\n"
        "    const lm = collectExec(reLogWb, lStr, m => +m[2]);\n"
        "    if (lm.length !== 3 || lm[0] + lm[1] + lm[2] !== 75) return -205;\n"
        "    acc += 75 + hm.length;\n"
        "  }\n"
        "  /* 4. Gear-2 pair_ci_ch (POR/ORR 0x20) & Gear-3 2-range case-insensitive hex (PSUBB+PSUBUSB / SUB+CMHS) */\n"
        "  for (let pad = 0; pad < 24; pad++) {\n"
        "    const hdr = 'x-trace-id: none\\r\\n'.repeat(3) + ' '.repeat(pad) + 'AuThOrIzAtIoN: \\xa0BeArEr tok_987\\r\\n';\n"
        "    const bm = collectExec(reBearer, hdr, m => m[1]);\n"
        "    if (bm.length !== 1 || bm[0] !== 'tok_987') return -206;\n"
        "    const hx = ('zzzz_GGGG_'.repeat(4) + '_'.repeat(pad) + 'a1B2-9f0E_end_Dead-Beef').match(reHex);\n"
        "    if (!hx || hx.length !== 2 || hx[0] !== 'a1B2-9f0E' || hx[1] !== 'Dead-Beef') return -207;\n"
        "    acc += 19;\n"
        "  }\n"
        "  /* 5. Pure 8-bit Latin-1 accented words (0xC0..0xFF) & 12-row merged Latin-1+ASCII nibble_exact==0 filter */\n"
        "  const decoy12 = '\\x08\\x1a\"18A[b}\\x84\\x99\\xa1\\xb4\\xc8\\xd7\\xe8\\xfe'.repeat(3);\n"
        "  for (let pad = 0; pad < 22; pad++) {\n"
        "    const latStr = 'plain_ascii_text_'.repeat(3) + '.'.repeat(pad) + ' word_\\xc9\\xe9\\xf1\\xfc_mid_\\xd777_\\xe0\\xe8\\xec ';\n"
        "    const lw = collectExec(reLatin1, latStr, m => m[0].length);\n"
        "    if (lw.length !== 2 || lw[0] !== 4 || lw[1] !== 3) return -208;\n"
        "    const mStr = decoy12 + 'k'.repeat(pad) + '\\x1b12' + decoy12 + '\\xb534' + decoy12 + '\\xff56';\n"
        "    const mh = collectExec(reMerged12, mStr, m => +m[1]);\n"
        "    const mhAll = Array.from(mStr.matchAll(reMerged12), m => +m[1]);\n"
        "    if (mh.length !== 3 || mh[0] !== 12 || mh[1] !== 34 || mh[2] !== 56 || mhAll.length !== 3) return -209;\n"
        "    acc += mh[0] + mh[1] + mh[2] + lw[0];\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "runU10Nibble8();\n";

    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u10_nibble8_rjit.js", src, 0, &jit_val) == 0, "u10 nibble8 JIT eval");
    CHECK(jit_val > 0, "u10 nibble8 positive checksum");
    if (jit_on) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        uint32_t c0_before = lre_rjit_debug_compiled_count(0);
        JSValue v = JS_Eval(ctx, src, strlen(src), "u10_nibble8_live.js", JS_EVAL_TYPE_GLOBAL);
        int32_t live_val = 0;
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &live_val, v) == 0 && live_val == jit_val,
              "u10 nibble8 live eval parity");
        JS_FreeValue(ctx, v);
        uint32_t c0_after = lre_rjit_debug_compiled_count(0);
        CHECK(c0_after >= c0_before + 8 || c0_after >= 8,
              "u10 expected >= 8 native 8-bit RJIT compilations");
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    CHECK(eval_i32_once("u10_nibble8_rjit_ref.js", src, 1, &interp_val) == 0,
          "u10 nibble8 Tier-0 ref eval");
    CHECK(jit_val == interp_val, "u10 nibble8 native RJIT matches Tier-0 interpreter checksum");
    return 0;
}

#include <assert.h>
/* U11: 8-bit & 16-bit 16B/Cycle SIMD Inner Single-Atom Greedy Quantifier (X+ and X*, Tail & Mid-Pattern Backtracking) */
static int test_u11_simd_greedy_quant_rjit_parity(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    const int jit_on = !(jit_env && (jit_env[0] == '0' || jit_env[0] == 'n' || jit_env[0] == 'N'));
    const char *src =
        "const gU11Re = [\n"
        "  /* 8-bit tail + multi-capture greedy quantifiers */\n"
        "  /((\\s+))/g,\n"
        "  /((\\w+))/g,\n"
        "  /([0-9a-f]+)/gi,\n"
        "  /([^\\r\\n]+)/g,\n"
        "  /([^\"\\\\\\r\\n]+)/g,\n"
        "  /([()[\\]{};,:]+)/g,\n"
        "  /* 8-bit mid-pattern greedy X+ and X* reverse backtracking */\n"
        "  /\\w+_tail_\\d+/g,\n"
        "  /[0-9a-f]+beef/gi,\n"
        "  /^\\s*([A-Za-z_][\\w]*)[ \\t\\xa0]*:[ \\t\\xa0]*([^\\r\\n]*)$/gm,\n"
        "  /a*a+b/g,\n"
        "  /* 16-bit UCS-2 & UTF-16 /u & /v greedy quantifiers (tail + mid-pattern + astral surrogates) */\n"
        "  /\\s+/g,\n"
        "  /\\s+/gu,\n"
        "  /([\\w]+)\\s*=\\s*([0-9a-f]+)/giu,\n"
        "  /([^\\r\\n]+)/gu,\n"
        "  /(.+)/gu,\n"
        "  /([\\u4e00-\\u9fff]+)[\\u4e00-\\u9fff]/gu,\n"
        "  /[\\u{1F600}-\\u{1F64F}]+\\u{1F600}/gu,\n"
        "  /[\\w]+/giu\n"
        "];\n"
        "function collectAll(re, s, fn) {\n"
        "  re.lastIndex = 0;\n"
        "  const out = [];\n"
        "  let m;\n"
        "  while ((m = re.exec(s)) !== null) out.push(fn(m));\n"
        "  return out;\n"
        "}\n"
        "function runU11GreedyQuant() {\n"
        "  let acc = 0;\n"
        "  const [\n"
        "    reWs8, reWord8, reHex8, reLine8, reJsonStr8, rePunct8,\n"
        "    reBtWord8, reBtHex8, reKvStar8, reStarPlus8,\n"
        "    reWs16, reWs16U, reKv16U, reLine16U, reDot16U, reBtCjk16U, reBtAstralU, reWordFoldU\n"
        "  ] = gU11Re;\n"
        "\n"
        "  /* 1. 8-bit long runs (0..67 chars) across all 0..31 alignments + multi-capture is_tail */\n"
        "  for (let len = 1; len <= 53; len += 4) {\n"
        "    const pad = len & 31;\n"
        "    const wsStr = 'x'.repeat(pad) + ' \\t\\x0b\\x0c\\xa0'.repeat(len).slice(0, len) + 'Z';\n"
        "    const wm = collectAll(reWs8, wsStr, m => m[2].length);\n"
        "    if (wm.length !== 1 || wm[0] !== len) return -301;\n"
        "    const idStr = '!'.repeat(pad) + 'Abc_09_XyZ_78_'.repeat(5).slice(0, len) + '!';\n"
        "    const im = collectAll(reWord8, idStr, m => m[1].length);\n"
        "    if (im.length !== 1 || im[0] !== len) return -302;\n"
        "    const hxStr = 'g'.repeat(pad) + '0123456789aBcDeF'.repeat(5).slice(0, len) + 'z';\n"
        "    const hm = collectAll(reHex8, hxStr, m => m[1].length);\n"
        "    if (hm.length !== 1 || hm[0] !== len) return -303;\n"
        "    const lnStr = 'L'.repeat(len) + '\\r\\n' + 'M'.repeat(len + 3) + '\\n' + 'N'.repeat(pad + 1);\n"
        "    const lm = collectAll(reLine8, lnStr, m => m[1].length);\n"
        "    if (lm.length !== 3 || lm[0] !== len || lm[1] !== len + 3 || lm[2] !== pad + 1) return -304;\n"
        "    const jsStr = '\"' + 'a'.repeat(len) + '\\\\\"' + 'b'.repeat(len + 2) + '\\n' + 'c'.repeat(17);\n"
        "    const jm = collectAll(reJsonStr8, jsStr, m => m[1].length);\n"
        "    if (jm.length !== 3 || jm[0] !== len || jm[1] !== len + 2 || jm[2] !== 17) return -305;\n"
        "    const pnStr = 'w'.repeat(pad + 1) + '([{}]);,:([{}]);,:([{}]);,:'.slice(0, (len % 25) + 2) + 'w';\n"
        "    const pm = collectAll(rePunct8, pnStr, m => m[1].length);\n"
        "    if (pm.length !== 1 || pm[0] !== (len % 25) + 2) return -306;\n"
        "    acc += wm[0] + im[0] + hm[0] + lm[1] + jm[0] + pm[0];\n"
        "  }\n"
        "\n"
        "  /* 2. 8-bit mid-pattern greedy X+ & X* reverse backtracking across >= 32B vector boundaries */\n"
        "  for (let pad = 0; pad < 24; pad++) {\n"
        "    const bt1 = '-'.repeat(pad) + 'prefix_word_run_1234567890_abcdef_tail_9876!';\n"
        "    const m1 = bt1.match(reBtWord8);\n"
        "    if (!m1 || m1[0] !== 'prefix_word_run_1234567890_abcdef_tail_9876') return -307;\n"
        "    const bt2 = 'z'.repeat(pad) + '0123456789abcdef0123456789abcdefDEADbEeF_stop';\n"
        "    const m2 = bt2.match(reBtHex8);\n"
        "    if (!m2 || m2[0].length !== 40) return -308;\n"
        "    const cfg = '   \\t\\xa0  key_one_long_identifier_01   :   ' + 'v'.repeat(35 + pad) + '\\r\\n' +\n"
        "                'empty_val:\\n' +\n"
        "                '\\t\\t   k2 : ' + 'w'.repeat(19) + '';\n"
        "    const kv = collectAll(reKvStar8, cfg, m => m[1] + '=' + m[2].length);\n"
        "    if (kv.length !== 3 || kv[0] !== 'key_one_long_identifier_01=' + (35 + pad) ||\n"
        "        kv[1] !== 'empty_val=0' || kv[2] !== 'k2=19') return -309;\n"
        "    const sp = ('x'.repeat(pad) + 'a'.repeat(37) + 'b_' + 'a'.repeat(1) + 'b').match(reStarPlus8);\n"
        "    if (!sp || sp.length !== 2 || sp[0].length !== 38 || sp[1].length !== 2) return -310;\n"
        "    acc += m1[0].length + m2[0].length + kv.length + sp[0].length;\n"
        "  }\n"
        "\n"
        "  /* 3. 16-bit wide strings: Unicode \\s+ (ASCII + NBSP + U+3000 + exotic U+2003/U+2028/U+FEFF),\n"
        "   *    \\w+ / [0-9a-f]+/iu, [^\\r\\n]+ & .+ with astral surrogate pairs & U+2028/U+2029,\n"
        "   *    CJK mid-pattern backtracking, and astral surrogate mid-pattern safety! */\n"
        "  for (let pad = 0; pad < 20; pad++) {\n"
        "    const wsWide = '\\u4e2d'.repeat(pad + 1) +\n"
        "                   ' \\t\\u3000\\u00a0'.repeat(11) + '\\u2003\\u2028\\ufeff  \\u3000' +\n"
        "                   '\\u6587';\n"
        "    const w1 = collectAll(reWs16, wsWide, m => m[0].length);\n"
        "    const w2 = collectAll(reWs16U, wsWide, m => m[0].length);\n"
        "    if (w1.length !== 1 || w1[0] !== 50 || w2.length !== 1 || w2[0] !== 50) return -311;\n"
        "\n"
        "    const kvWide = '\\u4e00'.repeat(pad + 1) + ' ' +\n"
        "                   'long_wide_ident_name_2026_xyz' + ' \\u3000\\t '.repeat(6) + '=' +\n"
        "                   ' \\u00a0'.repeat(9) + '0123456789abcdefABCDEF9876543210cafe' + '\\u4e8c';\n"
        "    const km = collectAll(reKv16U, kvWide, m => m[1].length + ':' + m[2].length);\n"
        "    if (km.length !== 1 || km[0] !== '29:36') return -312;\n"
        "\n"
        "    const astralLine = '\\u{1F600}'.repeat(10) + '\\u4e2d\\u6587'.repeat(9) + 'abc'.repeat(7);\n"
        "    const multiWide = astralLine + '\\r\\n' + astralLine + '\\u2028' + 'Z'.repeat(21 + pad);\n"
        "    const l16 = collectAll(reLine16U, multiWide, m => m[1].length);\n"
        "    const d16 = collectAll(reDot16U, multiWide, m => m[1].length);\n"
        "    /* Note: [^\\r\\n]+ consumes U+2028 whereas .+ stops at U+2028! */\n"
        "    if (l16.length !== 2 || l16[0] !== astralLine.length ||\n"
        "        l16[1] !== astralLine.length + 1 + 21 + pad) return -313;\n"
        "    if (d16.length !== 3 || d16[0] !== astralLine.length ||\n"
        "        d16[1] !== astralLine.length || d16[2] !== 21 + pad) return -314;\n"
        "\n"
        "    const cjkRun = 'a'.repeat(pad) + '\\u4e2d\\u534e\\u4eba\\u6c11'.repeat(9) + '\\u9fff!';\n"
        "    const cm = collectAll(reBtCjk16U, cjkRun, m => m[1].length);\n"
        "    if (cm.length !== 1 || cm[0] !== 36) return -315;\n"
        "\n"
        "    const emojiRun = 'x'.repeat(pad) + '\\u{1F601}\\u{1F602}'.repeat(10) + '\\u{1F600}!';\n"
        "    const em = collectAll(reBtAstralU, emojiRun, m => m[0].length);\n"
        "    if (em.length !== 1 || em[0] !== 42) return -316;\n"
        "\n"
        "    const foldWord = '!'.repeat(pad) + 'abc_\\u017f_DEF_\\u212a_0123456789_xyz'.repeat(2) + '!';\n"
        "    const fm = collectAll(reWordFoldU, foldWord, m => m[0].length);\n"
        "    if (fm.length !== 1 || fm[0] !== 52) return -317;\n"
        "\n"
        "    acc += w1[0] + l16[0] + d16[2] + cm[0] + em[0] + fm[0];\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "runU11GreedyQuant();\n";

    assert(src != NULL);
    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u11_greedy_quant_rjit.js", src, 0, &jit_val) == 0,
          "u11 greedy quant JIT eval");
    CHECK(jit_val > 0, "u11 greedy quant positive checksum");
    if (jit_on) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        uint32_t c0_before = lre_rjit_debug_compiled_count(0);
        JSValue v = JS_Eval(ctx, src, strlen(src), "u11_greedy_quant_live.js", JS_EVAL_TYPE_GLOBAL);
        int32_t live_val = 0;
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &live_val, v) == 0 && live_val == jit_val,
              "u11 greedy quant live eval parity");
        JS_FreeValue(ctx, v);
        uint32_t c0_after = lre_rjit_debug_compiled_count(0);
        CHECK(c0_after >= c0_before + 8 || c0_after >= 8,
              "u11 expected >= 8 native 8-bit RJIT compilations");
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    CHECK(eval_i32_once("u11_greedy_quant_ref.js", src, 1, &interp_val) == 0,
          "u11 greedy quant Tier-0 ref eval");
    CHECK(jit_val == interp_val,
          "u11 greedy quant native RJIT matches Tier-0 interpreter checksum");
    return 0;
}

/* U12: 8-bit & 16-bit Clamped 16B/Cycle SIMD Bounded Single-Atom Greedy Quantifiers ({m}, {m,n}, {0,n}, {m,}) */
static int test_u12_bounded_simd_quant_rjit_parity(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    const int jit_on = !(jit_env && (jit_env[0] == '0' || jit_env[0] == 'n' || jit_env[0] == 'N'));
    const char *src =
        "const gU12Re = [\n"
        "  /* 8-bit {m,n}, {m}, {0,n}, {m,}, UUID sub-16B vec_clamped, auto-possessive & overlapping backtracking */\n"
        "  /([0-9a-f]{8,64})/gi,\n"
        "  /(\\w{4,32})/g,\n"
        "  /[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}/gi,\n"
        "  /([0-9a-f]{8,48}):([\\w]{0,24})=([^\\r\\n]{4,60})/gi,\n"
        "  /[0-9a-f]{4,24}deadbeef/gi,\n"
        "  /([0-9a-f]{4,12}-){2,4}[0-9a-f]{6,16}/gi,\n"
        "  /[0-9a-f]{10,}/gi,\n"
        "  /a{1000000,2000000}/g,\n"
        "  /* 16-bit UCS-2 & UTF-16 /u & /v bounded quantifiers + Unicode whitespace C-helper + astral /u safety */\n"
        "  /([\\w]{4,32})\\s*=\\s*([0-9a-f]{8,64})/giu,\n"
        "  /([\\u4e00-\\u9fff]{4,28})/gu,\n"
        "  /(\\s{3,26})/gu,\n"
        "  /([\\u4e00-\\u9fff]{3,20})[\\u4e00-\\u9fff]{2}/gu,\n"
        "  /(.{2,5})/gu,\n"
        "  /([^\\r\\n]{2,4})/gu,\n"
        "  /([^\\r\\n]{6,22})/g\n"
        "];\n"
        "function u12All(re, s, fn) {\n"
        "  re.lastIndex = 0;\n"
        "  const out = [];\n"
        "  let m;\n"
        "  while ((m = re.exec(s)) !== null) out.push(fn(m));\n"
        "  return out;\n"
        "}\n"
        "function runU12BoundedQuant() {\n"
        "  let acc = 0;\n"
        "  const [\n"
        "    reHex64, reWord32, reUuid, reKvBounded, reBtHex, reNested, reMin10, reHuge,\n"
        "    reWideKvU, reCjk28U, reWs26U, reBtCjkU, reAstralDotU, reAstralNotNlU, reUcs2NotNl\n"
        "  ] = gU12Re;\n"
        "\n"
        "  /* 1. 8-bit exact cap clamping & min-rejection across lengths 1..85 and alignments 0..31 */\n"
        "  const hexAlphabet = '0123456789aBcDeF';\n"
        "  for (let len = 3; len <= 83; len += 4) {\n"
        "    const pad = len & 31;\n"
        "    let tok = '';\n"
        "    for (let i = 0; i < len; i++) tok += hexAlphabet[(i + len) & 15];\n"
        "    const s = 'z'.repeat(pad) + tok + 'z';\n"
        "    const hm = u12All(reHex64, s, m => m[1].length);\n"
        "    if (len < 8) {\n"
        "      if (hm.length !== 0) return -401;\n"
        "    } else if (len <= 64) {\n"
        "      if (hm.length !== 1 || hm[0] !== len) return -402;\n"
        "    } else {\n"
        "      const rem = len - 64;\n"
        "      const expCnt = rem >= 8 ? 2 : 1;\n"
        "      if (hm.length !== expCnt || hm[0] !== 64 || (expCnt === 2 && hm[1] !== rem)) return -403;\n"
        "    }\n"
        "    const wm = u12All(reWord32, '!'.repeat(pad) + 'W_9a'.repeat(24).slice(0, len) + '!', m => m[1].length);\n"
        "    if (len < 4) {\n"
        "      if (wm.length !== 0) return -404;\n"
        "    } else if (wm[0] !== (len > 32 ? 32 : len)) {\n"
        "      return -405;\n"
        "    }\n"
        "    const m10 = u12All(reMin10, s, m => m[0].length);\n"
        "    if ((len < 10 && m10.length !== 0) || (len >= 10 && (m10.length !== 1 || m10[0] !== len))) return -406;\n"
        "    acc += hm.reduce((a, b) => a + b, 0) + wm.reduce((a, b) => a + b, 0) + (m10[0] || 0);\n"
        "  }\n"
        "\n"
        "  /* 2. 8-bit UUID sub-16B clamped SIMD, {0,24}, auto-possessive, overlapping backtrack, nested & huge */\n"
        "  for (let pad = 0; pad < 24; pad++) {\n"
        "    const uText = 'x'.repeat(pad) + 'id=550e8400-e29b-41d4-a716-446655440000;bad=550e840-e29b-41d4-a716-446655440000;id2=F47AC10B-58CC-4372-A567-0E02B2C3D479!';\n"
        "    const um = u12All(reUuid, uText, m => m[0]);\n"
        "    if (um.length !== 2 || um[0].length !== 36 || um[1].length !== 36) return -407;\n"
        "\n"
        "    const kv1 = '0123456789abcdef0123456789abcdef:=payload_value_line_0123456789\\n';\n"
        "    const kv2 = 'deadbeefcafe1234:opt_key_0123456789abcdef999=short_val';\n"
        "    const km1 = u12All(reKvBounded, kv1, m => m[1].length + '/' + m[2].length + '/' + m[3].length);\n"
        "    const km2 = u12All(reKvBounded, kv2, m => m[1].length + '/' + m[2].length + '/' + m[3].length);\n"
        "    if (km1[0] !== '32/0/29' || km2.length !== 0) return -408;\n"
        "    const kv3 = 'deadbeefcafe1234:opt_key_24_chars_exact00=' + 'V'.repeat(75);\n"
        "    const km3 = u12All(reKvBounded, kv3, m => m[1].length + '/' + m[2].length + '/' + m[3].length);\n"
        "    if (km3[0] !== '16/24/60') return -409;\n"
        "\n"
        "    /* Overlapping mid-pattern bounded backtracking: cap 24 stops before or inside deadbeef! */\n"
        "    const btA = 'g'.repeat(pad) + '0123456789abcdefdeadbeef_end';\n"
        "    const btB = 'g'.repeat(pad) + '0123456789abcdef0123456789deadbeef_end';\n"
        "    const ma = u12All(reBtHex, btA, m => m[0].length + '@' + m.index);\n"
        "    const mb = u12All(reBtHex, btB, m => m[0].length + '@' + m.index);\n"
        "    if (ma[0] !== '24@' + pad || mb[0] !== '32@' + (pad + 2)) return -410;\n"
        "\n"
        "    /* Nested outer bounded loop preserving outer loop register while fusing inner bounded loop */\n"
        "    const nm = u12All(reNested, 'z'.repeat(pad) + 'abcd12-ef0199-8877aabbccdd!', m => m[0].length);\n"
        "    if (nm.length !== 1 || nm[0] !== 26) return -411;\n"
        "\n"
        "    if (reHuge.test('a'.repeat(64))) return -412;\n"
        "    acc += um.length + nm[0] + pad;\n"
        "  }\n"
        "\n"
        "  /* 3. 16-bit wide bounded quantifiers: auto-possessive \\w{4,32} + [0-9a-f]{8,64}, CJK {4,28},\n"
        "   *    Unicode \\s{3,26} (exercising non-ASCII space C helper + stack-saved scan_end!),\n"
        "   *    mid-pattern CJK backtracking, and /u astral emoji code-point counting! */\n"
        "  for (let pad = 0; pad < 18; pad++) {\n"
        "    const wkv = '\\u4e2d'.repeat(pad + 1) + ' ' +\n"
        "                'wide_key_\\u017f_\\u212a_0123456789_extra_tail'.slice(0, 28) +\n"
        "                ' \\u3000\\t = \\u00a0 ' + '0123456789abcdefABCDEF'.repeat(4) + '!';\n"
        "    const wkm = u12All(reWideKvU, wkv, m => m[1].length + ':' + m[2].length);\n"
        "    if (wkm.length !== 1 || wkm[0] !== '28:64') return -413;\n"
        "\n"
        "    const cjkStr = 'a'.repeat(pad) + '\\u4e2d\\u534e\\u4eba\\u6c11\\u5171\\u548c\\u56fd'.repeat(5) + '_\\u77ed\\u8bcd_\\u6d4b\\u8bd5\\u901a\\u8fc7';\n"
        "    const cm = u12All(reCjk28U, cjkStr, m => m[1].length);\n"
        "    if (cm.join(',') !== '28,7,4') return -414;\n"
        "\n"
        "    const ws16 = '\\u6587'.repeat(pad + 1) + '\\u3000\\u2003 \\t\\u00a0\\ufeff'.repeat(6) + '\\u5b57';\n"
        "    const wsm = u12All(reWs26U, ws16, m => m[1].length);\n"
        "    if (wsm.join(',') !== '26,10') return -415;\n"
        "\n"
        "    const btCjk = 'x'.repeat(pad) + '\\u4e00\\u4e8c\\u4e09'.repeat(9) + '!';\n"
        "    const bcm = u12All(reBtCjkU, btCjk, m => m[1].length + '/' + m[0].length);\n"
        "    if (bcm.join(',') !== '20/22,3/5') return -416;\n"
        "\n"
        "    /* Astral emoji /u code-point counting vs UCS-2 code-unit counting! */\n"
        "    const sixEmoji = '\\u{1F680}\\u{1F600}\\u{1F525}\\u{2728}\\u{1F3AF}\\u{1F389}';\n"
        "    const dm = u12All(reAstralDotU, sixEmoji, m => Array.from(m[1]).length + ':' + m[1].length);\n"
        "    if (dm.length !== 1 || dm[0] !== '5:9') return -417;\n"
        "    const nm2 = u12All(reAstralNotNlU, '\\u{1F680}\\u{1F600}\\u{1F525}\\u{1F3AF}\\u{1F389}', m => Array.from(m[1]).length + ':' + m[1].length);\n"
        "    if (nm2.length !== 1 || nm2[0] !== '4:8') return -418;\n"
        "    const ucs2m = u12All(reUcs2NotNl, '\\u{1F680}'.repeat(14), m => m[1].length);\n"
        "    if (ucs2m.join(',') !== '22,6') return -419;\n"
        "\n"
        "    acc += cm[0] + wsm[0] + ucs2m[0];\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "runU12BoundedQuant();\n";

    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u12_bounded_quant_rjit.js", src, 0, &jit_val) == 0,
          "u12 bounded quant JIT eval");
    CHECK(jit_val > 0, "u12 bounded quant positive checksum");
    if (jit_on) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        uint32_t c0_before = lre_rjit_debug_compiled_count(0);
        JSValue v =
            JS_Eval(ctx, src, strlen(src), "u12_bounded_quant_live.js", JS_EVAL_TYPE_GLOBAL);
        int32_t live_val = 0;
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &live_val, v) == 0 && live_val == jit_val,
              "u12 bounded quant live eval parity");
        JS_FreeValue(ctx, v);
        uint32_t c0_after = lre_rjit_debug_compiled_count(0);
        CHECK(c0_after >= c0_before + 6 || c0_after >= 6,
              "u12 expected >= 6 native 8-bit RJIT compilations");
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    CHECK(eval_i32_once("u12_bounded_quant_ref.js", src, 1, &interp_val) == 0,
          "u12 bounded quant Tier-0 ref eval");
    CHECK(jit_val == interp_val,
          "u12 bounded quant native RJIT matches Tier-0 interpreter checksum");
    return 0;
}

/* U13: 8-bit & 16-bit Lookahead-Terminator-Guided 16B/Cycle SIMD Lazy Single-Atom Quantifiers (.*?, [\s\S]*?, \w+?, {m,n}?) */
static int test_u13_lazy_simd_quant_rjit_parity(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    const int jit_on = !(jit_env && (jit_env[0] == '0' || jit_env[0] == 'n' || jit_env[0] == 'N'));
    const char *src =
        "const gU13Re = [\n"
        "  /* 8-bit lazy unbounded & bounded quantifiers */\n"
        "  /\"(.*?)\"/g,\n"
        "  /\\/\\*[\\s\\S]*?\\*\\//g,\n"
        "  /(\\w+?)(?:_end|;|:)/g,\n"
        "  /\\{\\{\\s*(.*?)\\s*\\}\\}/g,\n"
        "  /\"(.{0,24}?)\"\\s*:\\s*\"(.{2,28}?)\"/g,\n"
        "  /\\[([\\s\\S]{4,36}?)\\]/g,\n"
        "  /* 16-bit UCS-2 & UTF-16 /u lazy quantifiers + astral surrogate-pair safety */\n"
        "  /\\u3010(.*?)\\u3011\\u540e\\u7f00/gu,\n"
        "  /\\u300c([\\s\\S]*?)\\u300d/gu,\n"
        "  /([\\w]+?)(?:_\\u5c3e|[\\uff1a\\uff1b])/giu,\n"
        "  /([\\u4e00-\\u9fff]{2,22}?)(?:\\u901a\\u8fc7|\\u5b8c\\u6210)/gu,\n"
        "  /.*?\\uDE00/gu,\n"
        "  /.*?\\u{1F680}/gu\n"
        "];\n"
        "function u13All(re, s, fn) {\n"
        "  re.lastIndex = 0;\n"
        "  const out = [];\n"
        "  let m;\n"
        "  while ((m = re.exec(s)) !== null) out.push(fn(m));\n"
        "  return out;\n"
        "}\n"
        "function runU13LazyQuant() {\n"
        "  let acc = 0;\n"
        "  const [\n"
        "    reQuote8, reBlock8, reWord8, reMustache8, reBoundedPair8, reBoundedAny8,\n"
        "    reBrk16U, reCorner16U, reWord16U, reCjkBounded16U, reLoneLoU, reEmojiTermU\n"
        "  ] = gU13Re;\n"
        "\n"
        "  /* 1. 8-bit quoted strings (empty, multi-quote, unclosed quote interrupted by newline) */\n"
        "  for (let pad = 0; pad < 26; pad++) {\n"
        "    const qText = 'x'.repeat(pad) + '\"\" and \"' + 'a'.repeat(19 + pad) + '\" + \"unclosed_line\\n\"real_after_nl\"!';\n"
        "    const qm = u13All(reQuote8, qText, m => m[1].length);\n"
        "    if (qm.length !== 3 || qm[0] !== 0 || qm[1] !== 19 + pad || qm[2] !== 13) return -501;\n"
        "\n"
        "    /* Multi-line C block comments with internal *, ***, /, and CRLF */\n"
        "    const cText = 'code_' + 'y'.repeat(pad) + '/* first * star *** line1\\r\\nline2 / still inside */' +\n"
        "                  ' mid /***/ end /*' + 'z'.repeat(35) + '*/';\n"
        "    const cm = u13All(reBlock8, cText, m => m[0].length);\n"
        "    if (cm.length !== 3 || cm[1] !== 5 || cm[2] !== 39) return -502;\n"
        "\n"
        "    /* Overlapping '_' in \\w+? vs disjoint ':' / ';' */\n"
        "    const wText = ' '.repeat(pad) + 'alpha_beta_gamma_end delta_key: epsilon_long_name_0123456789;';\n"
        "    const wm = u13All(reWord8, wText, m => m[1]);\n"
        "    if (wm.join(',') !== 'alpha_beta_gamma,delta_key,epsilon_long_name_0123456789') return -503;\n"
        "\n"
        "    /* Multi-branch S_T = \\s U {'}'} in mustache template */\n"
        "    const tText = 'p'.repeat(pad) + '{{  first_var_name_long  }} text {{tight_var}} {{ a } b }}';\n"
        "    const tm = u13All(reMustache8, tText, m => m[1]);\n"
        "    if (tm.join('|') !== 'first_var_name_long|tight_var|a } b') return -504;\n"
        "\n"
        "    /* Sequential bounded lazy quantifiers testing stack sentinel re-entrancy & cap rejection! */\n"
        "    const bpText = '\"' + 'k'.repeat(30) + '\":\"valid_val\", \"good_key_12345\" : \"' + 'v'.repeat(25) + '\"\\n\"k2\":\"x\"\\n\"\" : \"zero_key_ok\"';\n"
        "    const bpm = u13All(reBoundedPair8, bpText, m => m[1].length + ':' + m[2].length);\n"
        "    if (bpm.join('|') !== '17:25|0:11') return -505;\n"
        "\n"
        "    const baText = '[' + 'q'.repeat(50) + '] [abcd\\r\\nefgh_0123456789_xyz] [123]';\n"
        "    const bam = u13All(reBoundedAny8, baText, m => m[1].length);\n"
        "    if (bam.length !== 1 || bam[0] !== 25) return -506;\n"
        "    acc += qm[1] + cm[0] + wm.length + bpm.length + bam[0];\n"
        "  }\n"
        "\n"
        "  /* 2. 16-bit UTF-16 lazy quantifiers: false-terminator backtrack over CJK+Emoji, U+2028 line break,\n"
        "   *    /iu folds, bounded CJK lazy, and lone low-surrogate /u boundary protection! */\n"
        "  for (let pad = 0; pad < 18; pad++) {\n"
        "    const sBrk = '\\u4e2d'.repeat(pad) +\n"
        "                 '\\u3010\\u5047\\u{1F680}\\u3011\\u4e0d\\u5339\\u914d_' +\n"
        "                 '\\u3010\\u8de8\\u884c\\u2028\\u65ad\\u5f00\\u3011\\u540e\\u7f00_' +\n"
        "                 '\\u3010\\u771f\\u8f7d\\u8377\\u{1F680}\\u{1F600}' + '\\u6587'.repeat(18) + '\\u3011\\u540e\\u7f00';\n"
        "    const bm16 = u13All(reBrk16U, sBrk, m => m[1].length);\n"
        "    /* Notice: first match starts at 1st 【 and crosses 】不匹配_【? NO! U+2028 stops .*, so only 3rd 【...】后缀 matches! */\n"
        "    if (bm16.length !== 1 || bm16[0] !== 3 + 4 + 18) return -507;\n"
        "\n"
        "    const sCor = 'a'.repeat(pad) + '\\u300c\\u7b2c\\u4e00\\u884c\\u2028\\u7b2c\\u4e8c\\u884c\\u{1F525}\\u300d_\\u300c\\u77ed\\u300d';\n"
        "    const cm16 = u13All(reCorner16U, sCor, m => m[1].length);\n"
        "    if (cm16.join(',') !== '9,1') return -508;\n"
        "\n"
        "    const sW16 = ' '.repeat(pad) + 'id_\\u017f_\\u212a_01_\\u5c3e key_two\\uff1a third_item_long_name\\uff1b';\n"
        "    const wm16 = u13All(reWord16U, sW16, m => m[1].length);\n"
        "    if (wm16.join(',') !== '9,7,20') return -509;\n"
        "\n"
        "    const sCjkB = '\\u6d4b'.repeat(28) + '\\u901a\\u8fc7_' + '\\u7f16\\u8bd1\\u6821\\u9a8c\\u901a\\u8fc7_' + '\\u597d\\u5b8c\\u6210';\n"
        "    const cbm16 = u13All(reCjkBounded16U, sCjkB, m => m[1].length);\n"
        "    /* 1st: last 22 of 28 '测' + '通过' -> 22; 2nd: '编译校验' (4) + '通过' -> 4; 3rd: '好' (1 < 2) skipped! */\n"
        "    if (cbm16.join(',') !== '22,4') return -510;\n"
        "\n"
        "    /* Lone low surrogate \\uDE00 MUST NOT match inside \\u{1F600} = \\uD83D\\uDE00 in /u mode! */\n"
        "    const surrStr = '\\u4e00'.repeat(pad) + '\\u{1F600}\\u{1F680}\\u4e2d\\uDE00\\u5c3e';\n"
        "    const lm = u13All(reLoneLoU, surrStr, m => m[0].length);\n"
        "    const em = u13All(reEmojiTermU, surrStr, m => m[0].length);\n"
        "    if (lm.length !== 1 || lm[0] !== pad + 6) return -511;\n"
        "    if (em.length !== 1 || em[0] !== pad + 4) return -512;\n"
        "    /* Astral code-point count safety for /u bounded lazy {2,3}?: 3 emojis = 3 code points = 6 UTF-16 units! */\n"
        "    const astRe = /\\u300c([\\s\\S]{2,3}?)\\u300d/gu;\n"
        "    const astM = u13All(astRe, '\\u300c\\u{1F680}\\u{1F525}\\u{1F600}\\u300d\\u300c\\u{1F680}\\u{1F525}\\u{1F600}\\u{1F389}\\u300d', m => m[1].length);\n"
        "    if (astM.join(',') !== '6') return -513;\n"
        "\n"
        "    acc += bm16[0] + cm16[0] + cbm16[0] + lm[0] + em[0];\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "runU13LazyQuant();\n";

    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u13_lazy_quant_rjit.js", src, 0, &jit_val) == 0,
          "u13 lazy quant JIT eval");
    CHECK(jit_val > 0, "u13 lazy quant positive checksum");
    if (jit_on) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        uint32_t c0_before = lre_rjit_debug_compiled_count(0);
        JSValue v = JS_Eval(ctx, src, strlen(src), "u13_lazy_quant_live.js", JS_EVAL_TYPE_GLOBAL);
        int32_t live_val = 0;
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &live_val, v) == 0 && live_val == jit_val,
              "u13 lazy quant live eval parity");
        JS_FreeValue(ctx, v);
        uint32_t c0_after = lre_rjit_debug_compiled_count(0);
        CHECK(c0_after >= c0_before + 5 || c0_after >= 5,
              "u13 expected >= 5 native 8-bit RJIT compilations");
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    CHECK(eval_i32_once("u13_lazy_quant_ref.js", src, 1, &interp_val) == 0,
          "u13 lazy quant Tier-0 ref eval");
    CHECK(jit_val == interp_val, "u13 lazy quant native RJIT matches Tier-0 interpreter checksum");
    return 0;
}

/* U14: 8-bit & 16-bit First+Last Dual-Character SIMD Vector Anchor Substring Scanner Parity */
static int test_u14_first_last_simd_anchor_rjit_parity(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    const int jit_on = !(jit_env && (jit_env[0] == '0' || jit_env[0] == 'n' || jit_env[0] == 'N'));
    const char *src =
        "const gU14Re = [\n"
        "  /* 1-6: 8-bit long literal prefixes, /i folded prefixes, fixed/optional/bounded/diamond anchors */\n"
        "  /Authorization: Bearer ([A-Za-z0-9._-]+)/g,\n"
        "  /Content-Type:\\s*application\\/json;\\s*charset=([a-z0-9-]+)/gi,\n"
        "  /([0-9a-f]{8})::TRACE_SPAN::(\\w+)/gi,\n"
        "  /https?:\\/\\/api\\.internal\\.service\\/v2\\/ingest\\/(\\d+)/gi,\n"
        "  /([a-z0-9._-]{1,20})@corp\\.internal\\.example\\.com/gi,\n"
        "  /(?:WARN|ERROR|FATAL): \\[CLUSTER_AUTH\\] (\\w+)/g,\n"
        "  /* 7-12: 16-bit UTF-16 /u wide prefixes, /giu folds ('s'/'k' Kelvin/long-s), fixed/Emoji anchors */\n"
        "  /\\u3010\\u7cfb\\u7edf\\u544a\\u8b66\\u3011\\u8282\\u70b9\\u72b6\\u6001\\u5f02\\u5e38\\uff1a(\\w+)/gu,\n"
        "  /Bearer\\s+([A-Za-z0-9_]+)::\\u6388\\u6743\\u4ee4\\u724c\\u6709\\u6548/giu,\n"
        "  /\\u3010([0-9]{4})\\u3011\\u6838\\u5fc3\\u94fe\\u8def\\u8d85\\u65f6\\uff1a(\\w+)/gu,\n"
        "  /(.{1,6})\\u3010\\u951a\\u70b9\\u547d\\u4e2d\\u3011(\\d+)/gu,\n"
        "  /system_status::(\\w+)/giu,\n"
        "  /kelvin_check::(\\w+)/giu\n"
        "];\n"
        "function u14All(re, s, fn) {\n"
        "  re.lastIndex = 0;\n"
        "  const out = [];\n"
        "  let m;\n"
        "  while ((m = re.exec(s)) !== null) out.push(fn(m));\n"
        "  return out;\n"
        "}\n"
        "function runU14SimdAnchor() {\n"
        "  let acc = 0;\n"
        "  const [\n"
        "    reAuth8, reCt8, reTrace8, reUrl8, reMail8, reDiam8,\n"
        "    reAlert16, reBearer16, reFixed16, reAstWin16, reLongS16, reKelvin16\n"
        "  ] = gU14Re;\n"
        "\n"
        "  for (let pad = 0; pad < 24; pad++) {\n"
        "    /* Same-chunk false first+last decoys ('Ax00000000000: Bearer ...' matches 'A' at +0 and ' ' at +21!) */\n"
        "    const s1 = 'z'.repeat(pad) + 'Axxxxxxxxxxxx: Fake01 A00000000000000000000  ' +\n"
        "               'Authorization: Bearer tok_alpha_01 ' +\n"
        "               'Authorization: BadHeader Authorization: Bearer jwt.beta-02!';\n"
        "    const m1 = u14All(reAuth8, s1, m => m[1]);\n"
        "    if (m1.join(',') !== 'tok_alpha_01,jwt.beta-02') return -601;\n"
        "\n"
        "    const s2 = ' '.repeat(pad) + 'content-type: text/html; cOnTeNt-TyPe:  Application/JSON; CHARSET=utf-8; ' +\n"
        "               'CONTENT-TYPE: application/json; charset=iso-8859-1';\n"
        "    const m2 = u14All(reCt8, s2, m => m[1].toLowerCase());\n"
        "    if (m2.join(',') !== 'utf-8,iso-8859-1') return -602;\n"
        "\n"
        "    /* Fixed-offset D=8 anchor with invalid prefix decoy 'zzzzzzzz::TRACE_SPAN::bad' */\n"
        "    const s3 = 'x'.repeat(pad) + 'zzzzzzzz::TRACE_SPAN::bad 1234::TRACE_SPAN::short ' +\n"
        "               'deadBEEF::TRACE_SPAN::span_one 001122334455::TRACE_SPAN::span_two';\n"
        "    const m3 = u14All(reTrace8, s3, m => m[1] + ':' + m[2]);\n"
        "    if (m3.join(',') !== 'deadBEEF:span_one,22334455:span_two') return -603;\n"
        "\n"
        "    /* Optional s? + 31-byte URL path anchor rejecting dense http://other.host decoys */\n"
        "    const s4 = 'p'.repeat(pad) + 'http://other.host/v2/ingest/0 https://api.internal.service/v1/ingest/1 ' +\n"
        "               'http://api.internal.service/v2/ingest/42 https://api.internal.service/v2/ingest/99';\n"
        "    const m4 = u14All(reUrl8, s4, m => m[1]);\n"
        "    if (m4.join(',') !== '42,99') return -604;\n"
        "\n"
        "    /* Bounded [1, 20] variable-offset anchor: match near index 0 (< max_off=20) & >20-char trim! */\n"
        "    const s5 = (pad === 0 ? '' : ' '.repeat(pad)) + 'a@corp.internal.example.com ' +\n"
        "               '   @@@corp.internal.example.com ' +\n"
        "               'verylongusername_0123456789@corp.internal.example.com';\n"
        "    const m5 = u14All(reMail8, s5, m => m[1]);\n"
        "    if (m5.length !== 2 || m5[0] !== 'a' || m5[1].length !== 20 || m5[1] !== 'gusername_0123456789') return -605;\n"
        "\n"
        "    /* 3-arm alternation diamond (?:WARN|ERROR|FATAL) + ': [CLUSTER_AUTH] ' */\n"
        "    const s6 = 'd'.repeat(pad) + 'INFO: [CLUSTER_AUTH] skip WARN: [CLUSTER_AUTH] w1 ' +\n"
        "               'ERROR: [OTHER] skip FATAL: [CLUSTER_AUTH] f2';\n"
        "    const m6 = u14All(reDiam8, s6, m => m[1]);\n"
        "    if (m6.join(',') !== 'w1,f2') return -606;\n"
        "\n"
        "    acc += m1.length + m2.length + m3.length + m4.length + m5[1].length + m6.length;\n"
        "  }\n"
        "\n"
        "  for (let pad = 0; pad < 18; pad++) {\n"
        "    /* 16-bit CJK 13-unit prefix with same-chunk false first+last decoys ('【系统XXXX状态异常：bad') */\n"
        "    const w1 = '\\u4e2d'.repeat(pad) +\n"
        "               '\\u3010\\u7cfb\\u7edfXXXX\\u72b6\\u6001\\u5f02\\u5e38\\uff1abad ' +\n"
        "               '\\u3010\\u7cfb\\u7edf\\u544a\\u8b66\\u3011\\u8282\\u70b9\\u72b6\\u6001\\u5f02\\u5e38\\uff1anode_07 ' +\n"
        "               '\\u3010\\u7cfb\\u7edf\\u544a\\u8b66\\u3011\\u8282\\u70b9\\u72b6\\u6001\\u5f02\\u5e38\\uff1anode_99';\n"
        "    const wm1 = u14All(reAlert16, w1, m => m[1]);\n"
        "    if (wm1.join(',') !== 'node_07,node_99') return -607;\n"
        "\n"
        "    const w2 = ' '.repeat(pad) + 'bEaReR  tok_wide_1::\\u6388\\u6743\\u4ee4\\u724c\\u6709\\u6548 ' +\n"
        "               'BEARER tok_wide_2::\\u6388\\u6743\\u4ee4\\u724c\\u5931\\u6548 ' +\n"
        "               'bearer tok_wide_3::\\u6388\\u6743\\u4ee4\\u724c\\u6709\\u6548';\n"
        "    const wm2 = u14All(reBearer16, w2, m => m[1]);\n"
        "    if (wm2.join(',') !== 'tok_wide_1,tok_wide_3') return -608;\n"
        "\n"
        "    /* 16-bit fixed-offset D=6 wide anchor + astral Emoji decoy right before anchor! */\n"
        "    const w3 = '\\u{1F680}'.repeat(pad) + '\\u3010abcd\\u3011\\u6838\\u5fc3\\u94fe\\u8def\\u8d85\\u65f6\\uff1abad ' +\n"
        "               '\\u30102048\\u3011\\u6838\\u5fc3\\u94fe\\u8def\\u8d85\\u65f6\\uff1arpc_gw';\n"
        "    const wm3 = u14All(reFixed16, w3, m => m[1] + ':' + m[2]);\n"
        "    if (wm3.join(',') !== '2048:rpc_gw') return -609;\n"
        "\n"
        "    /* 16-bit /u variable-offset [1, 6] code-point prefix with astral Emoji (6 emojis = 12 UTF-16 units!) */\n"
        "    const w4 = '\\u4e00'.repeat(pad) + '\\u{1F680}\\u{1F525}\\u{1F600}\\u{1F389}\\u{1F4A1}\\u{2728}\\u3010\\u951a\\u70b9\\u547d\\u4e2d\\u301177';\n"
        "    const wm4 = u14All(reAstWin16, w4, m => m[1].length + ':' + m[2]);\n"
        "    /* When pad==0: 6 emojis = 6 code points = 12 UTF-16 units! When pad>0: 5 '一'/emojis + emojis -> 6 code points! */\n"
        "    if (wm4.length !== 1 || !wm4[0].endsWith(':77')) return -610;\n"
        "    if (pad === 0 && wm4[0] !== '11:77') return -611;\n"
        "\n"
        "    /* /iu Unicode U+017F (ſ) and U+212A (K) 3-way fold parity! */\n"
        "    const w5 = 'x'.repeat(pad) + ' \\u017fy\\u017ftem_\\u017ftatu\\u017f::ok_s \\u212aelvin_chec\\u212a::ok_k';\n"
        "    const wm5 = u14All(reLongS16, w5, m => m[1]);\n"
        "    const wm6 = u14All(reKelvin16, w5, m => m[1]);\n"
        "    if (wm5.join(',') !== 'ok_s' || wm6.join(',') !== 'ok_k') return -612;\n"
        "\n"
        "    acc += wm1.length + wm2.length + wm3.length + wm4.length + wm5.length + wm6.length;\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "runU14SimdAnchor();\n";

    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u14_simd_anchor_rjit.js", src, 0, &jit_val) == 0,
          "u14 simd anchor JIT eval");
    CHECK(jit_val > 0, "u14 simd anchor positive checksum");
    if (jit_on) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        uint32_t c0_before = lre_rjit_debug_compiled_count(0);
        JSValue v = JS_Eval(ctx, src, strlen(src), "u14_simd_anchor_live.js", JS_EVAL_TYPE_GLOBAL);
        int32_t live_val = 0;
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &live_val, v) == 0 && live_val == jit_val,
              "u14 simd anchor live eval parity");
        JS_FreeValue(ctx, v);
        uint32_t c0_after = lre_rjit_debug_compiled_count(0);
        CHECK(c0_after >= c0_before + 5 || c0_after >= 5,
              "u14 expected >= 5 native 8-bit RJIT compilations");
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    CHECK(eval_i32_once("u14_simd_anchor_ref.js", src, 1, &interp_val) == 0,
          "u14 simd anchor Tier-0 ref eval");
    CHECK(jit_val == interp_val, "u14 simd anchor native RJIT matches Tier-0 interpreter checksum");
    return 0;
}

/* U15: 8-bit & 16-bit Teddy Dual-Position Nibble Fingerprint SIMD Multi-Pattern Alternation Parity */
static int test_u15_teddy_dual_nibble_simd_rjit_parity(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    const int jit_on = !(jit_env && (jit_env[0] == '0' || jit_env[0] == 'n' || jit_env[0] == 'N'));
    const char *src =
        "const gU15Re = [\n"
        "  /* 1-6: 8-bit multi-branch HTTP verbs, log levels, >8-branch JS keywords, /gi SQL, fixed-D4 months */\n"
        "  /\\b(GET|POST|PUT|DELETE|PATCH|HEAD|OPTIONS)\\b/g,\n"
        "  /(?:ERROR|WARN|INFO|FATAL|DEBUG):\\s*(\\w+)/g,\n"
        "  /\\[(?:ERROR|WARN|INFO|FATAL)\\]\\s*(\\w+)/g,\n"
        "  /\\b(import|export|return|function|class|const|async|await|yield|throw|catch|finally)\\b/g,\n"
        "  /\\b(select|insert|update|delete|create|upsert)\\s+(\\w+)/gi,\n"
        "  /([0-9]{4})-(JAN|FEB|MAR|APR|MAY|JUN)/g,\n"
        "  /* 7-12: 16-bit UTF-16 /gu & /giu CJK 6-way events, wide log tags, /giu 's'/'k' folds, fixed-D4 wide */\n"
        "  /(\\u7cfb\\u7edf\\u544a\\u8b66|\\u8282\\u70b9\\u79bb\\u7ebf|\\u94fe\\u8def\\u8d85\\u65f6|\\u9274\\u6743\\u5931\\u8d25|\\u78c1\\u76d8\\u6ee1\\u8f7d|\\u5185\\u5b58\\u6ea2\\u51fa)\\uff1a(\\w+)/gu,\n"
        "  /\\u3010(\\u9519\\u8bef|\\u8b66\\u544a|\\u4e25\\u91cd|\\u81f4\\u547d)\\u3011(\\w+)/gu,\n"
        "  /\\b(select|insert|kelvin|status)\\s+(\\w+)/giu,\n"
        "  /([0-9]{4})\\u5e74(\\u6625\\u5b63|\\u590f\\u5b63|\\u79cb\\u5b63|\\u51ac\\u5b63)/gu,\n"
        "  /\\[(?:SELECT|INSERT|UPDATE|DELETE)\\]\\s+(\\w+)/giu\n"
        "];\n"
        "function u15All(re, s, fn) {\n"
        "  re.lastIndex = 0;\n"
        "  const out = [];\n"
        "  let m;\n"
        "  while ((m = re.exec(s)) !== null) out.push(fn(m));\n"
        "  return out;\n"
        "}\n"
        "function runU15Teddy() {\n"
        "  let acc = 0;\n"
        "  const [\n"
        "    reHttp8, reLog8, reBrkLog8, reKw12_8, reSqlCi8, reDateD4_8,\n"
        "    reCjk6_16, reWideTag16, reSqlCiu16, reYearD4_16, reBrkSqlCiu16\n"
        "  ] = gU15Re;\n"
        "\n"
        "  for (let pad = 0; pad < 24; pad++) {\n"
        "    /* Cross-bucket decoys (GXS, PXL, DXT, GETTER) + exact tail boundary match 'PUT' at cbuf_end! */\n"
        "    const s1 = 'x'.repeat(pad) + ' GXS PXL DXT GETTER POSTAL GET /v1 POST /v2 DELETE /v3 OPTIONS /v4 PUT';\n"
        "    const m1 = u15All(reHttp8, s1, m => m[1]);\n"
        "    if (m1.join(',') !== 'GET,POST,DELETE,OPTIONS,PUT') return -701;\n"
        "\n"
        "    const s2 = ' '.repeat(pad) + 'ERR_NO_COLON INFO_FAKE: skip WARN: disk_hi ERROR: net_down FATAL: oom_kill';\n"
        "    const m2 = u15All(reLog8, s2, m => m[1]);\n"
        "    if (m2.join(',') !== 'disk_hi,net_down,oom_kill') return -702;\n"
        "\n"
        "    /* Shared '[' at pos 0 forcing Teddy optimal (pos0, pos1) selection inside '[ERROR]'..'[FATAL]'! */\n"
        "    const s3 = '['.repeat(pad) + '[TRACE] skip [ERROR] e1 [DEBUG] skip [INFO] i2 [FATAL] f3';\n"
        "    const m3 = u15All(reBrkLog8, s3, m => m[1]);\n"
        "    if (m3.join(',') !== 'e1,i2,f3') return -703;\n"
        "\n"
        "    /* 12-branch > 8-bucket greedy shared-char bucket packing! */\n"
        "    const s4 = 'a'.repeat(pad) + ' important exported returned async fn() { const x = await import(m); try { return x; } catch (e) { throw e; } finally {} }';\n"
        "    const m4 = u15All(reKw12_8, s4, m => m[1]);\n"
        "    if (m4.join(',') !== 'async,const,await,import,return,catch,throw,finally') return -704;\n"
        "\n"
        "    const s5 = 's'.repeat(pad) + ' sElEcT u1 InSeRt t2 dElEtE r3 UpSeRt k4';\n"
        "    const m5 = u15All(reSqlCi8, s5, m => m[1].toLowerCase() + ':' + m[2]);\n"
        "    if (m5.join(',') !== 'select:u1,insert:t2,delete:r3,upsert:k4') return -705;\n"
        "\n"
        "    const s6 = '9'.repeat(pad) + ' abcd-JAN 2026-OCT 2026-JAN 2027-APR 2028-JUN';\n"
        "    const m6 = u15All(reDateD4_8, s6, m => m[1] + ':' + m[2]);\n"
        "    if (m6.join(',') !== '2026:JAN,2027:APR,2028:JUN') return -706;\n"
        "\n"
        "    acc += m1.length + m2.length + m3.length + m4.length + m5.length + m6.length;\n"
        "  }\n"
        "\n"
        "  for (let pad = 0; pad < 18; pad++) {\n"
        "    /* 16-bit 6-branch > 4-bucket CJK Teddy with dense '系统日志'/'节点正常'/'链路稳定' false prefixes! */\n"
        "    const w1 = '\\u4e2d'.repeat(pad) +\n"
        "               '\\u7cfb\\u7edf\\u65e5\\u5fd7\\uff1askip \\u8282\\u70b9\\u6b63\\u5e38\\uff1askip \\u94fe\\u8def\\u7a33\\u5b9a\\uff1askip ' +\n"
        "               '\\u7cfb\\u7edf\\u544a\\u8b66\\uff1aa1 \\u94fe\\u8def\\u8d85\\u65f6\\uff1ab2 \\u5185\\u5b58\\u6ea2\\u51fa\\uff1ac3';\n"
        "    const wm1 = u15All(reCjk6_16, w1, m => m[2]);\n"
        "    if (wm1.join(',') !== 'a1,b2,c3') return -707;\n"
        "\n"
        "    const w2 = '\\u3010'.repeat(pad) + '\\u3010\\u8c03\\u8bd5\\u3011d0 \\u3010\\u9519\\u8bef\\u3011e1 \\u3010\\u4fe1\\u606f\\u3011i0 \\u3010\\u81f4\\u547d\\u3011f2';\n"
        "    const wm2 = u15All(reWideTag16, w2, m => m[2]);\n"
        "    if (wm2.join(',') !== 'e1,f2') return -708;\n"
        "\n"
        "    /* 16-bit /giu Teddy with U+017F (ſ) in 'ſelect' / 'ſtatuſ' and U+212A (K) in 'Kelvin'! */\n"
        "    const w3 = ' '.repeat(pad) + ' \\u017felect col1 in\\u017fert tbl2 \\u212aelvin deg3 \\u017ftatu\\u017f ok4';\n"
        "    const wm3 = u15All(reSqlCiu16, w3, m => m[2]);\n"
        "    if (wm3.join(',') !== 'col1,tbl2,deg3,ok4') return -709;\n"
        "\n"
        "    /* 16-bit fixed-D4 + astral Emoji surrogate guard right before 4-digit year! */\n"
        "    const w4 = '\\u{1F680}'.repeat(pad) + 'abcd\\u5e74\\u6625\\u5b63 2026\\u5e74\\u6625\\u5b63 2027\\u5e74\\u51ac\\u5b63';\n"
        "    const wm4 = u15All(reYearD4_16, w4, m => m[1] + ':' + m[2].length);\n"
        "    if (wm4.join(',') !== '2026:2,2027:2') return -710;\n"
        "\n"
        "    const ws5 = '\\u3010'.repeat(pad) + '[SESSION_OK] [\\u017feLeCt] t_usr [in\\u017fert] t_ord [dElEtE] t_tmp';\n"
        "    const wm5 = u15All(reBrkSqlCiu16, ws5, m => m[1]);\n"
        "    if (wm5.join(',') !== 't_usr,t_ord,t_tmp') return -711;\n"
        "\n"
        "    acc += wm1.length + wm2.length + wm3.length + wm4.length + wm5.length;\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "runU15Teddy();\n";

    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u15_teddy_rjit.js", src, 0, &jit_val) == 0, "u15 teddy JIT eval");
    CHECK(jit_val > 0, "u15 teddy positive checksum");
    if (jit_on) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        uint32_t c0_before = lre_rjit_debug_compiled_count(0);
        JSValue v = JS_Eval(ctx, src, strlen(src), "u15_teddy_live.js", JS_EVAL_TYPE_GLOBAL);
        int32_t live_val = 0;
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &live_val, v) == 0 && live_val == jit_val,
              "u15 teddy live eval parity");
        JS_FreeValue(ctx, v);
        uint32_t c0_after = lre_rjit_debug_compiled_count(0);
        CHECK(c0_after >= c0_before + 5 || c0_after >= 5,
              "u15 expected >= 5 native 8-bit RJIT compilations");
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    CHECK(eval_i32_once("u15_teddy_ref.js", src, 1, &interp_val) == 0, "u15 teddy Tier-0 ref eval");
    CHECK(jit_val == interp_val, "u15 teddy native RJIT matches Tier-0 interpreter checksum");
    return 0;
}

static int test_u16_zero_backtrack_reg_direct_rjit_parity(void)
{
    const char *jit_env = getenv("QJS_BASELINE_JIT");
    const int jit_on = !(jit_env && (jit_env[0] == '0' || jit_env[0] == 'n' || jit_env[0] == 'N'));
    const char *zbt_dis = getenv("QJS_RJIT_DISABLE_ZERO_BT");
    const int zbt_on = !(zbt_dis && zbt_dis[0] == '1');
    const char *bnd_dis = getenv("QJS_RJIT_DISABLE_BOUNDED_SIMD_QUANT");
    const int bnd_on = !(bnd_dis && bnd_dis[0] == '1');
    const char *sq_dis = getenv("QJS_RJIT_DISABLE_SIMD_QUANT");
    const int sq_on = !(sq_dis && sq_dis[0] == '1');

    const char *src =
        "var gU16Re = null;\n"
        "function u16All(re, str, fmt) {\n"
        "  re.lastIndex = 0;\n"
        "  const out = [];\n"
        "  let m;\n"
        "  while ((m = re.exec(str)) !== null) {\n"
        "    out.push(fmt(m));\n"
        "    if (m[0].length === 0) re.lastIndex++;\n"
        "  }\n"
        "  return out;\n"
        "}\n"
        "function runU16ZeroBt() {\n"
        "  let acc = 0;\n"
        "  gU16Re = [\n"
        "    /(\\d{4})-(\\d{2})-(\\d{2})T(\\d{2}):(\\d{2}):(\\d{2})Z/g,\n"
        "    /https?:\\/\\/([A-Za-z0-9.-]+):(\\d+)\\/([A-Za-z0-9_/-]+)\\?id=(\\w+)/g,\n"
        "    /\\[(?:ERROR|WARN|INFO|FATAL)\\]\\s+(\\w+):\\s+code=(\\d+)\\s+msg=([^\\r\\n]+)/g,\n"
        "    /(?:GET|POST|PUT|DELETE)\\s+(\\/\\S+)\\s+HTTP\\/(\\d\\.\\d)/gi,\n"
        "    /^([a-z_]+)=(\\d+):([^\\r\\n]+)$/gm,\n"
        "    /(?:[0-9a-f]{2}:){5}([0-9a-f]{2})/gi,\n"
        "    /\\u3010(\\d{4})-(\\d{2})-(\\d{2})\\u3011(\\w+)\\uff1a([^\\r\\n]+)/gu,\n"
        "    /\\u3010(?:\\u7cfb\\u7edf\\u544a\\u8b66|\\u8282\\u70b9\\u79bb\\u7ebf|\\u94fe\\u8def\\u8d85\\u65f6|\\u9274\\u6743\\u5931\\u8d25|\\u78c1\\u76d8\\u6ee1\\u8f7d|\\u5185\\u5b58\\u6ea2\\u51fa)\\u3011\\u8282\\u70b9=(\\w+)\\s+\\u8017\\u65f6=(\\d+)ms\\s+\\u8be6\\u60c5=([^\\r\\n]+)/gu,\n"
        "    /https?:\\/\\/([\\w.-]+)\\/([\\u4e00-\\u9fff]+)\\/?/gu,\n"
        "    /(?:GET|GETS)\\s+(\\w+)/g,\n"
        "    /(\\w+)=\\1/g\n"
        "  ];\n"
        "  const [reIso8, reUrl8, reLog8, reHttp8, reLine8, reMac8, reCjkIso16, reCjk6_16, reCjkUrl16, reAmb8, reBr8] = gU16Re;\n"
        "\n"
        "  for (let pad = 0; pad < 20; pad++) {\n"
        "    const s1 = 'x'.repeat(pad) + ' 2026-12-XX 2026-12-10T06:55:NO 2026-12-10T06:58:42Z mid 2027-01-05T23:59:09Z 2028-09-09T11:22:BAD';\n"
        "    const m1 = u16All(reIso8, s1, m => m.slice(1).join('/'));\n"
        "    if (m1.join(',') !== '2026/12/10/06/58/42,2027/01/05/23/59/09') return -801;\n"
        "    if (reIso8.exec('2026-12-10T06:58:BAD') !== null) return -802;\n"
        "\n"
        "    const s2 = ' '.repeat(pad) + 'http://bad_no_port/a?id=1 https://api.qjs.dev:8443/v2/items_list?id=tok_99 http://edge.node:80/health?id=ok1';\n"
        "    const m2 = u16All(reUrl8, s2, m => m[1] + '#' + m[2] + '#' + m[3] + '#' + m[4]);\n"
        "    if (m2.join(',') !== 'api.qjs.dev#8443#v2/items_list#tok_99,edge.node#80#health#ok1') return -803;\n"
        "\n"
        "    const s3 = '['.repeat(pad) + '[DEBUG] skip: code=0 msg=no\\n[ERROR] auth_svc: code=401 msg=token expired\\r\\n[INFO] gw_02: code=200 msg=ready';\n"
        "    const m3 = u16All(reLog8, s3, m => m[1] + ':' + m[2] + ':' + m[3]);\n"
        "    if (m3.join('|') !== 'auth_svc:401:token expired|gw_02:200:ready') return -804;\n"
        "\n"
        "    const s4 = 'p'.repeat(pad) + ' PATCH /skip HTTP/1.1 pUt /u/1 HTTP/1.1 PoSt /p/2 HTTP/2.0 dElEtE /d/3 HTTP/1.0';\n"
        "    const m4 = u16All(reHttp8, s4, m => m[1] + '@' + m[2]);\n"
        "    if (m4.join(',') !== '/u/1@1.1,/p/2@2.0,/d/3@1.0') return -805;\n"
        "\n"
        "    const s5 = 'bad_line_no_colon=123\\nmax_conn=512:active_pool\\r\\ntimeout_ms=3000:fast_io';\n"
        "    const m5 = u16All(reLine8, s5, m => m[1] + '/' + m[2] + '/' + m[3]);\n"
        "    if (m5.join(',') !== 'max_conn/512/active_pool,timeout_ms/3000/fast_io') return -806;\n"
        "    const s6 = 'z'.repeat(pad) + ' 00:1a:2b:3c:ZZ:99 aa:bb:cc:dd:ee:4f 11:22:33:44:55:6a';\n"
        "    const m6 = u16All(reMac8, s6, m => m[1].toLowerCase());\n"
        "    if (m6.join(',') !== '4f,6a') return -807;\n"
        "\n"
        "    const mAmb = u16All(reAmb8, 'GETS item1 GET item2', m => m[1]);\n"
        "    if (mAmb.join(',') !== 'item1,item2') return -808;\n"
        "    const mBr = u16All(reBr8, 'a=b tok=tok x=y', m => m[1]);\n"
        "    if (mBr.join(',') !== 'tok') return -809;\n"
        "\n"
        "    acc += m1.length + m2.length + m3.length + m4.length + m5.length + m6.length + mAmb.length + mBr.length;\n"
        "  }\n"
        "\n"
        "  for (let pad = 0; pad < 16; pad++) {\n"
        "    const w1 = '\\u4e2d'.repeat(pad) + '\\u30102026-12-XX\\u3011skip\\uff1ano \\u30102026-12-10\\u3011gateway_1\\uff1a\\u8fde\\u63a5\\u6b63\\u5e38\\n\\u30102027-03-15\\u3011worker_9\\uff1a\\u4efb\\u52a1\\u5b8c\\u6210\\u{1F680}';\n"
        "    const wm1 = u16All(reCjkIso16, w1, m => m[1] + '.' + m[2] + '.' + m[3] + ':' + m[4] + ':' + m[5].length);\n"
        "    if (wm1.join(',') !== '2026.12.10:gateway_1:4,2027.03.15:worker_9:6') return -810;\n"
        "\n"
        "    const w2 = '\\u3010'.repeat(pad) + '\\u3010\\u7cfb\\u7edf\\u6b63\\u5e38\\u3011skip \\u3010\\u94fe\\u8def\\u8d85\\u65f6\\u3011\\u8282\\u70b9=sh_01 \\u8017\\u65f6=128ms \\u8be6\\u60c5=\\u91cd\\u8bd5\\u6210\\u529f\\n\\u3010\\u5185\\u5b58\\u6ea2\\u51fa\\u3011\\u8282\\u70b9=bj_04 \\u8017\\u65f6=950ms \\u8be6\\u60c5=\\u5df2\\u964d\\u7ea7';\n"
        "    const wm2 = u16All(reCjk6_16, w2, m => m[1] + '#' + m[2] + '#' + m[3].length);\n"
        "    if (wm2.join(',') !== 'sh_01#128#4,bj_04#950#3') return -811;\n"
        "\n"
        "    const w3 = ' '.repeat(pad) + 'https://doc.qjs.dev/\\u6587\\u6863/ http://cdn.qjs.dev/\\u955c\\u50cf';\n"
        "    const wm3 = u16All(reCjkUrl16, w3, m => m[1] + ':' + m[2].length);\n"
        "    if (wm3.join(',') !== 'doc.qjs.dev:2,cdn.qjs.dev:2') return -812;\n"
        "    if ('\\ud83d\\ude00a\\ud83d\\ude00b'.replace(/.?/gu, '') !== '') return -813;\n"
        "    if ('\\ud83d\\ude00a\\ud83d\\ude00b'.replace(/(.?)/gu, '[$1]') !== '[\\ud83d\\ude00][a][\\ud83d\\ude00][b][]') return -814;\n"
        "\n"
        "    acc += wm1.length + wm2.length + wm3.length;\n"
        "  }\n"
        "  return acc;\n"
        "}\n"
        "runU16ZeroBt();\n";

    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u16_zero_bt_rjit.js", src, 0, &jit_val) == 0, "u16 zero_bt JIT eval");
    CHECK(jit_val > 0, "u16 zero_bt positive checksum");
    if (jit_on) {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        uint32_t z0_before = lre_rjit_debug_zero_bt_count(0);
        JSValue v = JS_Eval(ctx, src, strlen(src), "u16_zero_bt_live.js", JS_EVAL_TYPE_GLOBAL);
        int32_t live_val = 0;
        CHECK(!JS_IsException(v) && JS_ToInt32(ctx, &live_val, v) == 0 && live_val == jit_val,
              "u16 zero_bt live eval parity");
        JS_FreeValue(ctx, v);
        uint32_t z0_after = lre_rjit_debug_zero_bt_count(0);
        if (zbt_on && bnd_on && sq_on) {
            CHECK(z0_after >= z0_before + 6 || z0_after >= 6,
                  "u16 expected >= 6 native 8-bit zero-backtrack RJIT compilations");
        } else if (zbt_on) {
            CHECK(
                z0_after >= 1,
                "u16 expected >= 1 fixed-loop zero-backtrack RJIT compilation even without auto-possessive");
        } else {
            CHECK(z0_after == 0,
                  "u16 QJS_RJIT_DISABLE_ZERO_BT=1 must disable zero-backtrack compilations");
        }
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    CHECK(eval_i32_once("u16_zero_bt_ref.js", src, 1, &interp_val) == 0,
          "u16 zero_bt Tier-0 ref eval");
    CHECK(jit_val == interp_val, "u16 zero_bt native RJIT matches Tier-0 interpreter checksum");
    return 0;
}

static int test_u19_zero_bt_matchall_lazy_cursor_parity(void)
{
    const char *src =
        "function runU19MatchAll() {\n"
        "  let acc = 0;\n"
        "  const reIso = /\\[(\\d{4})-(\\d{2})-(\\d{2})\\]\\s+(\\w+):\\s+([^\\r\\n]+)/g;\n"
        "  const reUrl = /(https?):\\/\\/([a-z0-9.-]+)(?::(\\d{2,5}))?\\/([a-zA-Z0-9_./-]+)/g;\n"
        "  const reKv = /([a-zA-Z_][a-zA-Z0-9_]*)=(\\d+)/g;\n"
        "  const reCjk = /\\u3010(\\d{4})-(\\d{2})-(\\d{2})\\u3011(\\w+)\\uff1a([^\\r\\n]+)/gu;\n"
        "\n"
        "  const sIso = 'hdr [2026-12-11] gw_01: link_ready\\n[2027-01-09] wk_08: batch_done\\n[2027-03-15] db_02: flush_ok';\n"
        "  const sUrl = 'go https://api.turbo.dev:8443/v2/users or http://cdn.example.org/assets/main.js end';\n"
        "  const sKv = 'alpha=10 beta=25 gamma=300 delta=42';\n"
        "  const sCjk = '\\u8df3\\u8fc7\\u30102026-12-XX\\u3011 \\u30102026-12-11\\u3011gw_01\\uff1a\\u94fe\\u8def\\u5c31\\u7eed\\n\\u30102027-01-02\\u3011wk_09\\uff1a\\u5b8c\\u6210\\u{1F680}';\n"
        "\n"
        "  function stepOneIter() {\n"
        "    /* 1. Array destructuring for-of: slices ONLY y & node (skips m[0], mo, d, msg) */\n"
        "    let destrOut = '';\n"
        "    for (const [, y, , , node] of sIso.matchAll(reIso)) {\n"
        "      destrOut += y + '@' + node + ';';\n"
        "    }\n"
        "    if (destrOut !== '2026@gw_01;2027@wk_08;2027@db_02;') return -1101;\n"
        "\n"
        "    /* 2. Non-escaping local `m` reading `m.index`, `m.length`, `m[1]` (skips 5 of 6 captures) */\n"
        "    let metaSum = 0;\n"
        "    for (const m of sIso.matchAll(reIso)) {\n"
        "      metaSum += m.index * 3 + m.length + m[1].length;\n"
        "    }\n"
        "    if (metaSum !== (4 * 3 + 6 + 4) + (35 * 3 + 6 + 4) + (66 * 3 + 6 + 4)) return -1102;\n"
        "\n"
        "    /* 3. Pure `m.index`-only loop (0 capture slices!) & unused `_` match-counting loop (0 objects!) */\n"
        "    let idxOnly = 0;\n"
        "    for (const m of sIso.matchAll(reIso)) {\n"
        "      idxOnly += m.index + 1;\n"
        "    }\n"
        "    if (idxOnly !== 5 + 36 + 67) return -1103;\n"
        "    let kvCnt = 0;\n"
        "    for (const _ of sKv.matchAll(reKv)) {\n"
        "      kvCnt++;\n"
        "    }\n"
        "    if (kvCnt !== 4) return -1104;\n"
        "\n"
        "    /* 4. Array.from(it, mapfn) with constant indexing, param destructuring, optional group, and unused match */\n"
        "    const arrUrl1 = Array.from(sUrl.matchAll(reUrl), (m, idx) => idx + ':' + m[1] + ':' + (m[3] === undefined ? 'none' : m[3]) + ':' + m[4]);\n"
        "    if (arrUrl1.join('|') !== '0:https:8443:v2/users|1:http:none:assets/main.js') return -1105;\n"
        "    const arrUrl2 = Array.from(sUrl.matchAll(reUrl), ([, proto, host, port]) => proto + '://' + host + '#' + (port || '80'));\n"
        "    if (arrUrl2.join(',') !== 'https://api.turbo.dev#8443,http://cdn.example.org#80') return -1106;\n"
        "    const arrIdx = Array.from(sKv.matchAll(reKv), (_, i) => i * 10 + 1);\n"
        "    if (arrIdx.join(',') !== '1,11,21,31') return -1107;\n"
        "\n"
        "    /* 5. Spread [...s.matchAll(rx)] */\n"
        "    const spAll = [...sKv.matchAll(reKv)];\n"
        "    if (spAll.length !== 4 || spAll[0][0] !== 'alpha=10' || spAll[3][1] !== 'delta' || spAll[3][2] !== '42' || spAll[2].index !== 17) return -1108;\n"
        "\n"
        "    /* 6. Source rx.lastIndex preservation, negative/out-of-bounds lastIndex, non-global TypeError & Symbol.matchAll */\n"
        "    reKv.lastIndex = 9;\n"
        "    const from9 = Array.from(sKv.matchAll(reKv), m => m[1]);\n"
        "    if (reKv.lastIndex !== 9 || from9.join(',') !== 'beta,gamma,delta') return -1110;\n"
        "    reKv.lastIndex = -7;\n"
        "    if (Array.from(sKv.matchAll(reKv)).length !== 4 || reKv.lastIndex !== -7) return -1111;\n"
        "    reKv.lastIndex = 999;\n"
        "    if (Array.from(sKv.matchAll(reKv)).length !== 0 || reKv.lastIndex !== 999) return -1112;\n"
        "    reKv.lastIndex = 0;\n"
        "\n"
        "    let threwNonG = false;\n"
        "    try { sKv.matchAll(/(\\w+)=(\\d+)/); } catch (e) { threwNonG = e instanceof TypeError; }\n"
        "    if (!threwNonG) return -1113;\n"
        "    const nonG = Array.from(/(\\w+)=(\\d+)/[Symbol.matchAll](sKv), m => m[1] + ':' + m[2]);\n"
        "    if (nonG.length !== 1 || nonG[0] !== 'alpha:10') return -1114;\n"
        "    const stickyNg = /(\\w+)=(\\d+)/y;\n"
        "    stickyNg.lastIndex = 9;\n"
        "    const stRes = Array.from(stickyNg[Symbol.matchAll](sKv), m => m[1]);\n"
        "    if (stickyNg.lastIndex !== 9 || stRes.length !== 1 || stRes[0] !== 'beta') return -1115;\n"
        "\n"
        "    /* 7. 16-bit UTF-16 /gu CJK destructuring, Array.from, and empty-match astral AdvanceStringIndex */\n"
        "    let cjkOut = '';\n"
        "    for (const [, y, , d, node, msg] of sCjk.matchAll(reCjk)) {\n"
        "      cjkOut += y + '/' + d + ':' + node + '=' + msg.length + '|';\n"
        "    }\n"
        "    if (cjkOut !== '2026/11:gw_01=4|2027/02:wk_09=4|') return -1116;\n"
        "    const cjkArr = Array.from(sCjk.matchAll(reCjk), m => m[4] + '@' + m.index);\n"
        "    if (cjkArr.join(',') !== 'gw_01@15,wk_09@38') return -1117;\n"
        "    const empU = Array.from('\\ud83d\\ude00'.matchAll(/(?:)/gu), m => m.index);\n"
        "    const empB = Array.from('\\ud83d\\ude00'.matchAll(/(?:)/g), m => m.index);\n"
        "    if (empU.join(',') !== '0,2' || empB.join(',') !== '0,1,2') return -1118;\n"
        "\n"
        "    /* 8. Escaping match array `m` must still materialize ALL captures intact */\n"
        "    const savedMatches = [];\n"
        "    for (const m of sKv.matchAll(reKv)) { savedMatches.push(m); }\n"
        "    if (savedMatches.length !== 4 || savedMatches[1][0] !== 'beta=25' || savedMatches[1][1] !== 'beta' || savedMatches[1][2] !== '25') return -1119;\n"
        "\n"
        "    return destrOut.length + metaSum + idxOnly + arrUrl1.length + spAll.length + cjkOut.length;\n"
        "  }\n"
        "  for (let iter = 0; iter < 40; iter++) {\n"
        "    const v = stepOneIter();\n"
        "    if (v < 0) return v;\n"
        "    acc += v;\n"
        "  }\n"
        "\n"
        "  /* 8b. Multi-consumer handoff (for-of break -> direct .next() -> Array.from) on a single iterator */\n"
        "  for (let hc = 0; hc < 2; hc++) {\n"
        "    const sharedIt = sKv.matchAll(reKv);\n"
        "    let firstKey = '';\n"
        "    for (const [, k] of sharedIt) { firstKey = k; break; }\n"
        "    const secondStep = sharedIt.next();\n"
        "    const tailVals = Array.from(sharedIt, m => m[2]);\n"
        "    if (firstKey !== 'alpha' || secondStep.done || secondStep.value[0] !== 'beta=25' || secondStep.value[2] !== '25' || tailVals.join('/') !== '300/42' || !sharedIt.next().done) return -1109;\n"
        "  }\n"
        "\n"
        "  /* 9. Mid-iteration RegExp.prototype.exec monkey-patch seamless materialization */\n"
        "  const origExec = RegExp.prototype.exec;\n"
        "  let patchCalls = 0;\n"
        "  const midIt = 'k1=11 k2=22 k3=33'.matchAll(/(\\w+)=(\\d+)/g);\n"
        "  const mFirst = midIt.next().value;\n"
        "  RegExp.prototype.exec = function(str) {\n"
        "    patchCalls++;\n"
        "    if (patchCalls === 1 && (this.lastIndex !== 5 || this.source !== '(\\\\w+)=(\\\\d+)')) return null;\n"
        "    return origExec.call(this, str);\n"
        "  };\n"
        "  const midRest = Array.from(midIt, m => m[1] + ':' + m[2]);\n"
        "  RegExp.prototype.exec = origExec;\n"
        "  if (mFirst[0] !== 'k1=11' || patchCalls !== 3 || midRest.join(',') !== 'k2:22,k3:33') return -1120;\n"
        "\n"
        "  /* 10. Custom species, custom rx.exec, backtracking, backreference & named-group parity */\n"
        "  const btOut = Array.from('GETS a GET b'.matchAll(/(?:GET|GETS)\\s+(\\w+)/g), m => m[1]);\n"
        "  const brOut = Array.from('x=y a=a'.matchAll(/(\\w+)=\\1/g), m => m[1]);\n"
        "  const ngOut = Array.from('p=99'.matchAll(/(?<k>\\w+)=(?<v>\\d+)/g), m => m.groups.v + ':' + m.groups.k);\n"
        "  if (btOut.join(',') !== 'a,b' || brOut.join(',') !== 'a' || ngOut[0] !== '99:p') return -1121;\n"
        "\n"
        "  return acc;\n"
        "}\n"
        "runU19MatchAll();\n";

    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u19_zbt_matchall_jit.js", src, 0, &jit_val) == 0, "u19 matchall JIT eval");
    CHECK(jit_val > 0, "u19 matchall positive checksum");
    CHECK(eval_i32_once("u19_zbt_matchall_ref.js", src, 1, &interp_val) == 0,
          "u19 zbt matchall Tier-0 ref eval");
    CHECK(jit_val == interp_val, "u19 zbt matchall matches Tier-0 reference checksum");
    return 0;
}

extern uint32_t lre_rjit_debug_zbt_exec_shape_count(int kind);

static int test_u22_zero_bt_exec_and_match_nonglobal_shape_parity(void)
{
    const char *env_jit = getenv("QJS_BASELINE_JIT");
    int jit_on = (!env_jit || env_jit[0] != '0');
    const char *env_zbt = getenv("QJS_RJIT_DISABLE_ZERO_BT");
    int zbt_on = !(env_zbt && env_zbt[0] == '1');
    const char *env_es = getenv("QJS_RJIT_DISABLE_EXEC_SHAPE_FAST");
    int es_on = !(env_es && env_es[0] == '1');
    const char *env_bnd = getenv("QJS_RJIT_DISABLE_BOUNDED_SIMD_QUANT");
    int bnd_on = !(env_bnd && env_bnd[0] == '1');
    const char *env_sq = getenv("QJS_RJIT_DISABLE_SIMD_QUANT");
    int sq_on = !(env_sq && env_sq[0] == '1');

    const char *src =
        "function runU22ExecShape() {\n"
        "  const rePos = /\\[(\\d{4})-(\\d{2})-(\\d{2})\\]\\s+(\\w+):([a-z0-9_]+)/;\n"
        "  const reOptFb = /\\[(\\d{4})\\]\\s+(\\w+)(?::(\\d+))?/d;\n"
        "  const reLit = /TRACE_MARKER_42/;\n"
        "  const reNamed = /(?<year>\\d{4})-(?<month>\\d{2})-(?<day>\\d{2})T(?<hour>\\d{2}):(?<min>\\d{2})(?<z>Z?)/;\n"
        "  const reProtoName = /(?<__proto__>[a-z]{3})-(\\d{2})/;\n"
        "  const reInd = /\\[(?<lvl>INFO|WARN|ERROR)\\]\\s+(?<mod>\\w+):(\\d{1,5})/d;\n"
        "  const reSticky = /tok_(\\d+)/y;\n"
        "  const reGlobExec = /0x([0-9a-fA-F]{2,6})/g;\n"
        "  const reCjkNamed = /\\u3010(?<tag>[a-z0-9_]+)\\u3011(?<msg>[\\u4e00-\\u9fff]{2,6})=(?<ms>\\d{1,5})ms/u;\n"
        "  const reEmo = /\\u{1F680}([a-z]+)(\\d+)/u;\n"
        "  const sPosHit = 'hdr [2026-12-11] WARN:auth_gw tail';\n"
        "  const sPosOpt = 'hdr [2026] INFO tail';\n"
        "  const sMiss = 'nothing matches this plain line';\n"
        "  const sLit = 'xx TRACE_MARKER_42 yy';\n"
        "  const sNamed1 = 'ts=2026-12-11T09:45Z end';\n"
        "  const sNamed2 = 'ts=2027-01-09T18:30 end';\n"
        "  const sInd1 = '>> [WARN] router:404 <<';\n"
        "  const sSticky = 'tok_12tok_345_end';\n"
        "  const sGlob = 'a 0x1a b 0x2f0c c 0xff';\n"
        "  const sCjk = '前缀\\u3010gw_01\\u3011网关超时=128ms后缀';\n"
        "  const sEmo = 'A\\u{1F680}boost99B';\n"
        "\n"
        "  let acc = 0;\n"
        "  function stepOnce(iter) {\n"
        "    /* 1. Positional captures via str.match(/.../) & rx.exec(str) + property descriptors */\n"
        "    rePos.lastIndex = 777;\n"
        "    const m1 = sPosHit.match(rePos);\n"
        "    if (!m1 || m1.length !== 6 || m1.index !== 4 || m1.input !== sPosHit || m1.groups !== undefined) return -1401;\n"
        "    if (m1[1] !== '2026' || m1[4] !== 'WARN' || m1[5] !== 'auth_gw' || rePos.lastIndex !== 777) return -1402;\n"
        "    if (iter === 0) {\n"
        "      const dIdx = Object.getOwnPropertyDescriptor(m1, 'index');\n"
        "      const dLen = Object.getOwnPropertyDescriptor(m1, 'length');\n"
        "      if (!dIdx || !dIdx.writable || !dIdx.enumerable || !dIdx.configurable) return -1403;\n"
        "      if (!dLen || !dLen.writable || dLen.enumerable || dLen.configurable) return -1404;\n"
        "    }\n"
        "    const m1e = rePos.exec(sPosHit);\n"
        "    if (!m1e || m1e[5] !== 'auth_gw') return -1405;\n"
        "    const mOpt = reOptFb.exec(sPosOpt);\n"
        "    if (!mOpt || mOpt[2] !== 'INFO' || mOpt[3] !== undefined || mOpt.indices[3] !== undefined) return -1405;\n"
        "    if (sMiss.match(rePos) !== null || rePos.exec(sMiss) !== null) return -1406;\n"
        "    const mLit = reLit.exec(sLit);\n"
        "    if (!mLit || mLit[0] !== 'TRACE_MARKER_42' || mLit.index !== 3) return -1407;\n"
        "\n"
        "    /* 2. Pre-built null-proto named `groups` shape & monomorphic property reads */\n"
        "    const gn1 = sNamed1.match(reNamed);\n"
        "    if (!gn1 || Object.getPrototypeOf(gn1.groups) !== null) return -1408;\n"
        "    if (gn1.groups.year !== '2026' || gn1.groups.month !== '12' || gn1.groups.z !== 'Z') return -1409;\n"
        "    const gn2 = reNamed.exec(sNamed2);\n"
        "    if (!gn2 || gn2.groups.year !== '2027' || gn2.groups.min !== '30' || gn2.groups.z !== '') return -1410;\n"
        "    if (Object.getOwnPropertyNames(gn2.groups).join(',') !== 'year,month,day,hour,min,z') return -1411;\n"
        "    const gp = reProtoName.exec('abc-42');\n"
        "    if (!gp || Object.getPrototypeOf(gp.groups) !== null || gp.groups.__proto__ !== 'abc' || gp[2] !== '42') return -1412;\n"
        "\n"
        "    /* 3. Pre-built `/d` (`hasIndices`) 5-slot result & 2-slot `indices` array shape */\n"
        "    const ind1 = reInd.exec(sInd1);\n"
        "    if (!ind1 || !ind1.indices || ind1.indices.length !== 4) return -1413;\n"
        "    if (ind1.indices[1][0] !== 4 || ind1.indices[1][1] !== 8 || ind1.indices[3][0] !== 17) return -1414;\n"
        "    if (Object.getPrototypeOf(ind1.indices.groups) !== null || ind1.indices.groups.lvl[0] !== 4 || ind1.indices.groups.mod[0] !== 10) return -1415;\n"
        "    const ind2 = sInd1.match(reInd);\n"
        "    if (!ind2 || ind2.groups.lvl !== 'WARN' || ind2.groups.mod !== 'router') return -1416;\n"
        "\n"
        "    /* 4. Sticky `/y` match/exec & global `/g` exec progression */\n"
        "    reSticky.lastIndex = 0;\n"
        "    const sy1 = sSticky.match(reSticky);\n"
        "    const sy2 = reSticky.exec(sSticky);\n"
        "    const sy3 = sSticky.match(reSticky);\n"
        "    if (!sy1 || sy1[1] !== '12' || !sy2 || sy2[1] !== '345' || sy3 !== null || reSticky.lastIndex !== 0) return -1417;\n"
        "    reSticky.lastIndex = 999;\n"
        "    if (reSticky.exec(sSticky) !== null || reSticky.lastIndex !== 0) return -1418;\n"
        "    reGlobExec.lastIndex = 0;\n"
        "    let gCnt = 0, gHit;\n"
        "    while ((gHit = reGlobExec.exec(sGlob)) !== null) { gCnt += gHit[1].length; }\n"
        "    if (gCnt !== 8 || reGlobExec.lastIndex !== 0) return -1419;\n"
        "\n"
        "    /* 5. Rope input, direct rx[Symbol.match](str), and 16-bit UTF-16 CJK + Emoji `/u` */\n"
        "    const rope = ('pre [2026-05-' + (10 + (iter & 7))) + '] OK:job_9 post';\n"
        "    const mr = rope.match(rePos);\n"
        "    const er = rePos[Symbol.match](rope);\n"
        "    if (!mr || !er || mr[4] !== 'OK' || er[5] !== 'job_9' || mr.input !== rope) return -1420;\n"
        "    const mc = sCjk.match(reCjkNamed);\n"
        "    const ec = reCjkNamed.exec(sCjk);\n"
        "    if (!mc || !ec || mc.groups.tag !== 'gw_01' || ec.groups.msg !== '网关超时' || mc.groups.ms !== '128') return -1421;\n"
        "    const me = reEmo.exec(sEmo);\n"
        "    if (!me || me.index !== 1 || me[1] !== 'boost' || me[2] !== '99') return -1422;\n"
        "\n"
        "    return (m1.index + gn1.groups.year.length + ind1.indices[2][1] + gCnt + mc.index + me.index) | 0;\n"
        "  }\n"
        "\n"
        "  for (let w = 0; w < 2000; w++) { acc = (acc ^ w) ^ w; }\n"
        "  for (let i = 0; i < 64; i++) {\n"
        "    const r = stepOnce(i);\n"
        "    if (r < 0) return r;\n"
        "    acc = (acc + r) | 0;\n"
        "  }\n"
        "\n"
        "  /* 6. Retained batch (>260 live result arrays exceeding re_res_pool capacity) */\n"
        "  const kept = [];\n"
        "  for (let i = 0; i < 280; i++) {\n"
        "    kept.push(sNamed1.match(reNamed));\n"
        "  }\n"
        "  if (kept.length !== 280 || kept[0].groups.year !== '2026' || kept[279].groups.z !== 'Z') return -1423;\n"
        "  acc = (acc + kept.length) | 0;\n"
        "\n"
        "  /* 7. Non-writable lastIndex: non-global non-sticky MUST succeed; sticky/global MUST throw TypeError */\n"
        "  const rxRoPlain = /ab(\\d)/;\n"
        "  Object.defineProperty(rxRoPlain, 'lastIndex', { value: 5, writable: false });\n"
        "  const mRo = 'xx ab7 yy'.match(rxRoPlain);\n"
        "  if (!mRo || mRo[1] !== '7' || rxRoPlain.lastIndex !== 5) return -1424;\n"
        "  const rxRoSticky = /ab/y;\n"
        "  Object.defineProperty(rxRoSticky, 'lastIndex', { value: 0, writable: false });\n"
        "  let stickyThrew = 0;\n"
        "  try { 'ab'.match(rxRoSticky); } catch (e) { stickyThrew = (e instanceof TypeError) ? 1 : 0; }\n"
        "  if (stickyThrew !== 1) return -1425;\n"
        "\n"
        "  /* 8. Side-effecting lastIndex object on non-global exec MUST run valueOf() */\n"
        "  let voCalls = 0;\n"
        "  const rxVo = /abc/;\n"
        "  rxVo.lastIndex = { valueOf() { voCalls++; return 2; } };\n"
        "  const mVo = rxVo.exec('abc');\n"
        "  if (!mVo || mVo.index !== 0 || voCalls !== 1) return -1426;\n"
        "\n"
        "  /* 9. Custom RegExp.prototype.exec monkey-patch invalidation & restoration */\n"
        "  const origExec = RegExp.prototype.exec;\n"
        "  let customHits = 0;\n"
        "  RegExp.prototype.exec = function(s) { customHits++; return origExec.call(this, s); };\n"
        "  const mPatched = '2026-12-11T09:45Z'.match(reNamed);\n"
        "  RegExp.prototype.exec = origExec;\n"
        "  const mRestored = '2026-12-11T09:45Z'.match(reNamed);\n"
        "  if (!mPatched || customHits !== 1 || !mRestored || mRestored.groups.day !== '11') return -1427;\n"
        "\n"
        "  return acc;\n"
        "}\n"
        "runU22ExecShape();\n";

    int32_t jit_val = 0, interp_val = 0;
    uint32_t h8_before = lre_rjit_debug_zbt_exec_shape_count(0);
    uint32_t cap_before = lre_rjit_debug_zbt_exec_shape_count(2);
    uint32_t grp_before = lre_rjit_debug_zbt_exec_shape_count(3);
    uint32_t ind_before = lre_rjit_debug_zbt_exec_shape_count(4);
    uint32_t mng_before = lre_rjit_debug_zbt_exec_shape_count(5);

    CHECK(eval_i32_once("u22_zbt_exec_shape_jit.js", src, 0, &jit_val) == 0,
          "u22 zbt exec & non-global match shape-cached JIT eval");
    CHECK(jit_val > 0, "u22 zbt exec & non-global match positive checksum");

    uint32_t h8_after = lre_rjit_debug_zbt_exec_shape_count(0);
    uint32_t cap_after = lre_rjit_debug_zbt_exec_shape_count(2);
    uint32_t grp_after = lre_rjit_debug_zbt_exec_shape_count(3);
    uint32_t ind_after = lre_rjit_debug_zbt_exec_shape_count(4);
    uint32_t mng_after = lre_rjit_debug_zbt_exec_shape_count(5);

    if (jit_on && zbt_on && es_on && bnd_on && sq_on) {
        CHECK(h8_after >= h8_before + 900u,
              "u22 expected >= 900 8-bit zero-backtrack shape-cached exec/match hits");
        CHECK(cap_after >= cap_before + 3000u,
              "u22 expected >= 3000 capture slots directly filled into pre-shaped dense arrays");
        CHECK(grp_after >= grp_before + 450u,
              "u22 expected >= 450 pre-built null-proto named groups shape hits");
        CHECK(ind_after >= ind_before + 70u,
              "u22 expected >= 70 pre-built /d hasIndices shape hits");
        CHECK(mng_after >= mng_before + 500u,
              "u22 expected >= 500 non-global String.prototype.match / @@match fast hits");
    } else if (!jit_on || !zbt_on || !es_on) {
        CHECK(h8_after == h8_before && cap_after == cap_before && grp_after == grp_before &&
                  ind_after == ind_before && mng_after == mng_before,
              "u22 disabled zero-bt or exec-shape-fast toggle must record 0 fast hits");
    }

    if (jit_on && zbt_on && es_on) {
        int32_t neg_val = 0;
        const char *neg_src = "(() => {\n"
                              "  let n = 0;\n"
                              "  for (let i = 0; i < 8; i++) {\n"
                              "    n += 'a=a'.match(/(\\w+)=\\1/)[1].length;\n"
                              "    n += /(?:GET|GETS)\\s+(\\w+)/.exec('GETS ok')[1].length;\n"
                              "    n += 'a1 b2'.match(/\\w+/g).length;\n"
                              "  }\n"
                              "  return n;\n"
                              "})();\n";
        uint32_t nb = lre_rjit_debug_zbt_exec_shape_count(-1);
        CHECK(eval_i32_once("u22_neg_exec_shape.js", neg_src, 0, &neg_val) == 0 && neg_val > 0,
              "u22 negative decline exec shape eval");
        uint32_t na = lre_rjit_debug_zbt_exec_shape_count(-1);
        CHECK(
            na == nb,
            "u22 backtracking, backreference & global match(/.../g) must decline non-global/exec shape fast path");
    }

    CHECK(eval_i32_once("u22_zbt_exec_shape_ref.js", src, 1, &interp_val) == 0,
          "u22 zbt exec & non-global match Tier-0 ref eval");
    CHECK(jit_val == interp_val,
          "u22 zbt exec & non-global match matches Tier-0 reference checksum");
    return 0;
}

static JSValue js_u24_host_purge_ic(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    size_t freed = JS_PurgePropertyIC(JS_GetRuntime(ctx));
    return JS_NewInt32(ctx, (int32_t)(freed > 0 ? 1 : 0));
}

static int run_u24_purge_ic_mode(int force_interp, int32_t *out_sum)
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
    CHECK(rt != NULL, "u24 JS_NewRuntime");
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "u24 JS_NewContext");

    JSValue glob = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, glob, "__purgeIC",
                      JS_NewCFunction(ctx, js_u24_host_purge_ic, "__purgeIC", 0));
    JS_FreeValue(ctx, glob);

    const char *setup_src = "function inlRead(o) { return (o.x | 0) + (o.y | 0); }\n"
                            "function* coroTryIter(arr, box) {\n"
                            "  let acc = 0;\n"
                            "  try {\n"
                            "    for (const v of arr) {\n"
                            "      acc += (v | 0) + (box.k | 0);\n"
                            "      yield acc;\n"
                            "    }\n"
                            "  } finally {\n"
                            "    box.fin = (box.fin | 0) + 1;\n"
                            "  }\n"
                            "  return acc;\n"
                            "}\n"
                            "const shapes = [\n"
                            "  { x: 3, y: 4 },\n"
                            "  { a: 1, x: 5, y: 6 },\n"
                            "  { a: 1, b: 2, x: 7, y: 8 },\n"
                            "  { z: 9, x: 11, y: 12, w: 0 }\n"
                            "];\n"
                            "let liveGen = null;\n"
                            "const gBox = { k: 2, fin: 0 };\n"
                            "function stepRound(round) {\n"
                            "  let s = 0;\n"
                            "  for (let i = 0; i < 24; i++) {\n"
                            "    const o = shapes[(i + round) & 3];\n"
                            "    s += inlRead(o);\n"
                            "    if (i === 11 && (round & 1) === 1) __purgeIC();\n"
                            "  }\n"
                            "  if (!liveGen) {\n"
                            "    liveGen = coroTryIter([10, 20, 30], gBox);\n"
                            "    s += liveGen.next().value;\n"
                            "  } else {\n"
                            "    const r = liveGen.next();\n"
                            "    s += (r.value | 0);\n"
                            "    if ((round % 3) === 2) { liveGen.return(0); liveGen = null; }\n"
                            "    else if (r.done) { liveGen = null; }\n"
                            "  }\n"
                            "  const dyn = {};\n"
                            "  dyn['p' + (round & 7)] = round + 1;\n"
                            "  s += (dyn['p' + (round & 7)] | 0) + (gBox.fin | 0);\n"
                            "  return s | 0;\n"
                            "}\n"
                            "stepRound;\n";

    JSValue step_fn =
        JS_Eval(ctx, setup_src, strlen(setup_src), "u24_setup.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(!JS_IsException(step_fn) && JS_IsFunction(ctx, step_fn), "u24 compile stepRound");

    int32_t total = 0;
    for (int r = 0; r < 40; r++) {
        if ((r % 2) == 0)
            (void)JS_PurgePropertyIC(rt);
        if ((r % 7) == 6)
            JS_RunGC(rt);
        JSValue arg = JS_NewInt32(ctx, r);
        JSValue ret = JS_Call(ctx, step_fn, JS_UNDEFINED, 1, &arg);
        JS_FreeValue(ctx, arg);
        CHECK(!JS_IsException(ret), "u24 stepRound call");
        int32_t v = 0;
        CHECK(JS_ToInt32(ctx, &v, ret) == 0, "u24 stepRound int32");
        JS_FreeValue(ctx, ret);
        total += v;
    }
    if (1) {
        JSValue close_ret =
            JS_Eval(ctx, "if (liveGen) { liveGen.return(0); liveGen = null; } gBox.fin | 0;", 63,
                    "u24_cleanup.js", JS_EVAL_TYPE_GLOBAL);
        int32_t fin_v = 0;
        CHECK(!JS_IsException(close_ret) && JS_ToInt32(ctx, &fin_v, close_ret) == 0, "u24 cleanup");
        JS_FreeValue(ctx, close_ret);
        total += fin_v * 100;
    }

    JS_FreeValue(ctx, step_fn);
    JS_RunGC(rt);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    *out_sum = total;
    return 0;
}

static int test_u24_purge_property_ic_invalidation(void)
{
    int32_t jit_sum = 0, ref_sum = 0;
    if (run_u24_purge_ic_mode(0, &jit_sum) != 0)
        return 1;
    if (run_u24_purge_ic_mode(1, &ref_sum) != 0)
        return 1;
    CHECK(jit_sum == ref_sum && jit_sum > 0,
          "u24 JS_PurgePropertyIC top-level + reentrant + suspended coro parity");
    return 0;
}

static int test_u25_npm100_hotspots(void)
{
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    const char *script =
        "(() => {\n"
        "  // 1. Private fields, methods, brand check & self-alias overwrite\n"
        "  class Box { #v = 0; #self = null; #inc(d) { this.#v += d; return this.#v; }\n"
        "    step(d) { this.#self = this; return this.#inc(d); }\n"
        "    static check(o) { try { return o.#inc(0) >= 0; } catch (e) { return e instanceof TypeError; } }\n"
        "  }\n"
        "  const b = new Box(); let acc = 0;\n"
        "  for (let i = 0; i < 200; i++) acc += b.step(1);\n"
        "  if (acc !== 20100 || !Box.check(b) || !Box.check({})) throw new Error('U25-priv:' + acc);\n"
        "  // 2. Sparse Array(n) backwards writes + numeric string indexing\n"
        "  let ssum = 0;\n"
        "  for (let r = 0; r < 80; r++) {\n"
        "    const a = Array(20); a[19] = 7;\n"
        "    for (let j = 18; j >= 2; j--) a[j] = (a[j + 1] + j) & undefined | j;\n"
        "    a['0'] = 99; ssum += a['0'] + a[2] + (a[1] === undefined ? 1 : 0);\n"
        "  }\n"
        "  if (ssum !== 80 * 102) throw new Error('U25-sparse:' + ssum);\n"
        "  // 3. Virgin RegExp.prototype empty-string replace + slice/map/sort\n"
        "  let out = '';\n"
        "  const ry = /(?:)/y;\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    out = 'a!b@c#'.replace(/[^a-z]+/g, '');\n"
        "    ry.lastIndex = 1;\n"
        "    const wy = '\\u0100a\\u0100b'.replace(ry, '');\n"
        "    if (wy !== '\\u0100a\\u0100b' || ry.lastIndex !== 1) throw new Error('U25-sticky:' + ry.lastIndex);\n"
        "  }\n"
        "  if (out !== 'abc') throw new Error('U25-re:' + out);\n"
        "  const items = [{k:2,id:0},{k:1,id:1},{k:2,id:2},{k:1,id:3}];\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    const cp = items.slice().map(x => ({k:x.k, id:x.id}));\n"
        "    cp.sort((x, y) => x.k - y.k);\n"
        "    if (cp[0].id !== 1 || cp[1].id !== 3 || cp[2].id !== 0 || cp[3].id !== 2) throw new Error('U25-sort');\n"
        "  }\n"
        "  // 4. Date ctor, timezoneOffset & >2^31 float bitwise\n"
        "  let h = 0;\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    const d = new Date(1700000000000 + i * 60000);\n"
        "    h = (((h + d.getTimezoneOffset() + d.getMinutes()) * 3432918353) & 4294967295) >>> 1;\n"
        "  }\n"
        "  return h >= 0 ? 42 : -1;\n"
        "})()";
    JSValue v = JS_Eval(ctx, script, strlen(script), "<u25>", JS_EVAL_TYPE_GLOBAL);
    int32_t iv = 0;
    int bad = (JS_IsException(v) || JS_ToInt32(ctx, &iv, v) != 0 || iv != 42);
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return bad ? 1 : 0;
}

static int run_u26_suite_on_runtime(int disable_jit, char *out_buf, size_t out_cap)
{
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    char saved_jit[16] = {0};
    int had_prev = (prev_jit != NULL);
    if (had_prev)
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
    if (disable_jit)
        setenv("QJS_BASELINE_JIT", "0", 1);

    JSRuntime *rt = JS_NewRuntime();
    if (disable_jit) {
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

    /* 1) 2..4-way PolyCallIC + fresh closures sharing JSFunctionBytecode* + 5-way megamorphic */
    const char *src_poly =
        "(() => {\n"
        "  function makeAdder(bias) {\n"
        "    return function addFn(x, n) {\n"
        "      let s = bias;\n"
        "      for (let k = 0; k < n; k++) s = (s + x + k) | 0;\n"
        "      return s;\n"
        "    };\n"
        "  }\n"
        "  function mulFn(x, n) { let s = 1; for (let k = 0; k < n; k++) s = (s + ((x * (k + 1)) | 0)) | 0; return s; }\n"
        "  function xorFn(x, n) { let s = 7; for (let k = 0; k < n; k++) s = (s ^ (x + k)) | 0; return s; }\n"
        "  function subFn(x, n) { let s = 100; for (let k = 0; k < n; k++) s = (s - x + k) | 0; return s; }\n"
        "  function fifthFn(x, n) { let s = 3; for (let k = 0; k < n; k++) s = (s + x * 2) | 0; return s; }\n"
        "  const fns4 = [makeAdder(10), mulFn, xorFn, subFn];\n"
        "  function dispatch4(fn, x, n) { return fn(x, n); }\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 400; i++) {\n"
        "    const fn = (i & 3) === 0 ? makeAdder(i & 7) : fns4[i & 3];\n"
        "    acc = (acc + dispatch4(fn, (i & 15) + 1, 4)) | 0;\n"
        "  }\n"
        "  const fns5 = [makeAdder(1), mulFn, xorFn, subFn, fifthFn];\n"
        "  function dispatch5(fn, x, n) { return fn(x, n); }\n"
        "  let acc5 = 0;\n"
        "  for (let i = 0; i < 250; i++) acc5 = (acc5 + dispatch5(fns5[i % 5], 3, 3)) | 0;\n"
        "  return acc + ':' + acc5;\n"
        "})()";
    JSValue v1 = JS_Eval(ctx, src_poly, strlen(src_poly), "<u26_poly>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v1)) {
        JS_FreeValue(ctx, v1);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    const char *s1 = JS_ToCString(ctx, v1);
    if (!s1) {
        JS_FreeValue(ctx, v1);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }

    /* 2) Mixed JS + CFunction call site (non_bc_seen non-poisoning) & Function.prototype.call TINY_CALL peeling */
    const char *src_mixed_peel =
        "(() => {\n"
        "  function jsWork(x) { let r = x; for (let i = 0; i < 3; i++) r = (r * 3 + 1) | 0; return r; }\n"
        "  function callMixed(fn, v) { return fn(v); }\n"
        "  let total = 0;\n"
        "  for (let i = 0; i < 300; i++) {\n"
        "    total += (i % 5 === 4) ? callMixed(Math.abs, -i) : callMixed(jsWork, i & 31);\n"
        "  }\n"
        "  function tinyMethod(a, b) { return this.base + a * 2 + b; }\n"
        "  const ctxObj = { base: 100 };\n"
        "  for (let i = 0; i < 300; i++) {\n"
        "    total += tinyMethod.call(ctxObj, i & 7, { tag: i }.tag);\n"
        "  }\n"
        "  return total | 0;\n"
        "})()";
    JSValue v2 =
        JS_Eval(ctx, src_mixed_peel, strlen(src_mixed_peel), "<u26_mixed>", JS_EVAL_TYPE_GLOBAL);
    int32_t i2 = 0;
    if (JS_IsException(v2) || JS_ToInt32(ctx, &i2, v2) != 0) {
        JS_FreeCString(ctx, s1);
        JS_FreeValue(ctx, v1);
        JS_FreeValue(ctx, v2);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    JS_FreeValue(ctx, v2);

    /* 3) ES module const var_ref function + strict this + 0..6 object/string/primitive args + exception unwind */
    const char *src_mod_borrow =
        "const callee6 = (o1, s2, n3, o4, s5, b6) => {\n"
        "  let sum = 0;\n"
        "  for (let k = 0; k < 2; k++) sum += o1.a + s2.length + n3 + o4.b + s5.length + (b6 ? 1 : 0);\n"
        "  if (n3 === 277) throw new Error('boom_' + o1.a + '_' + s5);\n"
        "  return sum;\n"
        "};\n"
        "const method6 = function(o1, s2, n3, o4, s5, b6) {\n"
        "  let sum = this.w;\n"
        "  for (let k = 0; k < 2; k++) sum += o1.a + s2.length + n3 + o4.b + s5.length + (b6 ? 1 : 0);\n"
        "  if (n3 === 281) throw new Error('mboom_' + this.w + '_' + o4.b);\n"
        "  return sum;\n"
        "};\n"
        "const box = {\n"
        "  w: 7,\n"
        "  helper: method6,\n"
        "  step(i, p1, p2) {\n"
        "    const sA = 'alpha_' + (i & 3);\n"
        "    const sB = 'beta_' + (i & 7);\n"
        "    return callee6(p1, sA, i, p2, sB, true) +\n"
        "           this.helper(p1, sA, i, p2, sB, false) +\n"
        "           method6.call(this, p1, sA, 0, p2, sB, true);\n"
        "  }\n"
        "};\n"
        "let acc = 0, caught = '';\n"
        "for (let i = 0; i < 300; i++) {\n"
        "  const o1 = { a: i & 15 };\n"
        "  const o2 = { b: (i * 3) & 31 };\n"
        "  try {\n"
        "    acc += box.step(i, o1, o2);\n"
        "  } catch (e) {\n"
        "    caught += String(e.message) + ';';\n"
        "  }\n"
        "}\n"
        "globalThis.__u26_mod = acc + '|' + caught;\n";
    JSValue vm_res =
        JS_Eval(ctx, src_mod_borrow, strlen(src_mod_borrow), "<u26_mod.mjs>", JS_EVAL_TYPE_MODULE);
    if (JS_IsException(vm_res)) {
        JS_FreeValue(ctx, vm_res);
        JS_FreeCString(ctx, s1);
        JS_FreeValue(ctx, v1);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    JS_FreeValue(ctx, vm_res);
    JSContext *pctx = NULL;
    while (JS_ExecutePendingJob(rt, &pctx) > 0) {}
    JSValue gobj = JS_GetGlobalObject(ctx);
    JSValue v3 = JS_GetPropertyStr(ctx, gobj, "__u26_mod");
    JS_FreeValue(ctx, gobj);
    const char *s3 = JS_ToCString(ctx, v3);
    if (!s3) {
        JS_FreeValue(ctx, v3);
        JS_FreeCString(ctx, s1);
        JS_FreeValue(ctx, v1);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }

    /* 4) OP_fclosure (var_ref_count == 0 forwarding outer var_refs) + 4-way distinct holders + NO_REF_LOCALS (24 locals & under-applied object arg) */
    const char *src_clos_noref =
        "(() => {\n"
        "  function outerPipe(seedObj, mult) {\n"
        "    function factory(step) {\n"
        "      const k = step + 1;\n"
        "      return function() { return seedObj.v * mult + (k & 0); };\n"
        "    }\n"
        "    let s = 0;\n"
        "    for (let i = 0; i < 260; i++) {\n"
        "      const fn = factory(i);\n"
        "      s += fn();\n"
        "    }\n"
        "    return s;\n"
        "  }\n"
        "  function heavyNoRef24(objArg, pad1, pad2, pad3) {\n"
        "    let l0=1,l1=2,l2=3,l3=4,l4=5,l5=6,l6=7,l7=8;\n"
        "    let l8=9,l9=10,l10=11,l11=12,l12=13,l13=14,l14=15,l15=16;\n"
        "    let l16=1,l17=2,l18=3,l19=4,l20=5,l21=6,l22=7,l23=8;\n"
        "    for (let k = 0; k < 2; k++) { l0 = (l0 + l15 + l23) | 0; l23 = (l23 + l7) | 0; }\n"
        "    return (l0 + l8 + l16 + l23 + l1 + l2 + l3 + l4 + l5 + l6 + l9 + l10 + l11 + l12 + l13 + l14 + l17 + l18 + l19 + l20 + l21 + l22 + (pad3 === undefined ? 10 : 0) + (objArg ? 1 : 0)) | 0;\n"
        "  }\n"
        "  class H1 { calc(x, y) { return x + y + 1; } }\n"
        "  class H2 { calc(x, y) { return x * 2 + y; } }\n"
        "  class H3 { calc(x, y) { return x + y * 3; } }\n"
        "  class H4 { calc(x, y) { return (x ^ y) + 4; } }\n"
        "  const hs = [new H1(), new H2(), new H3(), new H4()];\n"
        "  function runHolders(h, a, b) { return h.calc(a, b); }\n"
        "  let res = outerPipe({ v: 7 }, 3);\n"
        "  for (let i = 0; i < 300; i++) {\n"
        "    res += heavyNoRef24({ tmp: 'str_' + i });\n"
        "    res += runHolders(hs[i & 3], i & 15, (i >> 2) & 7);\n"
        "  }\n"
        "  return res | 0;\n"
        "})()";
    JSValue v4 =
        JS_Eval(ctx, src_clos_noref, strlen(src_clos_noref), "<u26_clos>", JS_EVAL_TYPE_GLOBAL);
    int32_t i4 = 0;
    int bad4 = (JS_IsException(v4) || JS_ToInt32(ctx, &i4, v4) != 0);
    JS_FreeValue(ctx, v4);

    snprintf(out_buf, out_cap, "%s#%d#%s#%d", s1, (int)i2, s3, (int)i4);

    JS_FreeCString(ctx, s3);
    JS_FreeValue(ctx, v3);
    JS_FreeCString(ctx, s1);
    JS_FreeValue(ctx, v1);
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    if (mu.obj_count != 2)
        bad4 = 1;
    JS_FreeRuntime(rt);
    return bad4 ? 1 : 0;
}

static int test_u26_poly_call_ic_and_light_call(void)
{
    char jit_out[512];
    char ref_out[512];
    jit_out[0] = '\0';
    ref_out[0] = '\0';
    CHECK(run_u26_suite_on_runtime(0, jit_out, sizeof(jit_out)) == 0,
          "u26 PolyCallIC & light call lanes JIT execution");
    CHECK(run_u26_suite_on_runtime(1, ref_out, sizeof(ref_out)) == 0,
          "u26 PolyCallIC & light call lanes Tier-0 reference execution");
    CHECK(strcmp(jit_out, ref_out) == 0,
          "u26 PolyCallIC, borrowing, fclosure forwarding & NO_REF_LOCALS match Tier-0");
    return 0;
}

static int run_u27_cfunc_direct_on_runtime(int force_interp, char *out_buf, size_t out_cap)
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

    const char *src =
        "(() => {\n"
        "  const detachedImul = Math.imul;\n"
        "  const detachedClz = Math.clz32;\n"
        "  const detachedIsArr = Array.isArray;\n"
        "  const hasOwnCall = Object.prototype.hasOwnProperty;\n"
        "\n"
        "  function stepMathAndPreds(seed, iter) {\n"
        "    let s = (seed + iter) | 0;\n"
        "    s = Math.imul(s ^ (s >>> 13), 1540483477) | 0;\n"
        "    s = detachedImul(s, 2654435761) | 0;\n"
        "    const c1 = Math.clz32(s & 0x7fffffff) + detachedClz(0) + Math.clz32(1.75);\n"
        "    const c2 = Math.imul.call({ transient: iter }, 7, -9) + Math.imul(1.5, 4.9);\n"
        "    const m1 = Math.min(s, iter) + Math.max(s, -iter) + Math.min(1.25, 2.5, -3.5);\n"
        "    const negZero = 1 / Math.min(-0.0, +0.0) < 0 ? 11 : 0;\n"
        "    const p1 = (Number.isSafeInteger(iter) ? 1 : 0) +\n"
        "               (Number.isSafeInteger(9007199254740992) ? 10 : 0) +\n"
        "               (Number.isInteger(42.0) ? 2 : 0) +\n"
        "               (Number.isInteger(42.5) ? 20 : 0) +\n"
        "               (Number.isFinite(1.5) && !Number.isFinite(Infinity) && !Number.isFinite('1') ? 4 : 0) +\n"
        "               (isNaN(undefined) && !isNaN(123) && isFinite(0) && !isFinite(NaN) ? 8 : 0);\n"
        "    const a1 = (Array.isArray([iter]) ? 1 : 0) + (detachedIsArr({ a: 1 }) ? 10 : 0) + (Array.isArray('x') ? 100 : 0);\n"
        "    const pw = Math.round(Math.pow(2, 10)) + Math.trunc(-3.9) + Math.abs(-17);\n"
        "    return (s ^ c1 ^ c2 ^ (m1 | 0) ^ negZero ^ p1 ^ a1 ^ pw) | 0;\n"
        "  }\n"
        "\n"
        "  function stepStringsAndUri(hdr, idx) {\n"
        "    const rope = ('  Content-Type_' + idx) + ': text/HTML; charset=UTF-8; q=0.9  ';\n"
        "    const tr = rope.trim();\n"
        "    const semi = tr.indexOf(';', 10);\n"
        "    const sl1 = tr.slice(0, semi);\n"
        "    const sl2 = tr.substring(semi + 2, semi + 15);\n"
        "    const sb1 = tr.substr(-5, 3);\n"
        "    const sb2 = hdr.substr(4, 7);\n"
        "    const lo = sl1.toLowerCase();\n"
        "    const up = sb1.toUpperCase();\n"
        "    const needleRope = ('char' + 'set');\n"
        "    const hasCs = tr.includes(needleRope, 5) ? 1 : 0;\n"
        "    const chs = String.fromCharCode(65, 66, 67, 48 + (idx & 7)) + tr.at(-1) + tr.charAt(0);\n"
        "    const pad = chs.padStart(10, '0').padEnd(12, '_').concat('-ok', '');\n"
        "    const rep1 = pad.replace('00', 'ZZ');\n"
        "    const rep2 = (rep1 + '_a_b_a').replaceAll('_a', '!X');\n"
        "    const spEmpty = 'abcd'.split('', 3).join('|');\n"
        "    const spByte = tr.split(';').join('/');\n"
        "    const spMulti = 'k1:a::k2:b::k3:c::k4'.split('::', 3).join('+') + '/' +\n"
        "                    '[v=\\s]*(\\d+)\\.[a-z]+'.split('\\s*').join('#');\n"
        "    const spUndef = 'solo'.split(undefined).join('');\n"
        "    const spZero = 'solo'.split(',', 0).length;\n"
        "    const enc = encodeURIComponent('a b%c=' + (idx & 3));\n"
        "    const dec = decodeURIComponent(enc) + decodeURIComponent('plain_ascii');\n"
        "    const rpt = 'xy'.repeat(3) + 'z'.repeat(0) + 'q'.repeat(1);\n"
        "    return `${lo}|${sl2}|${up}|${sb2}|${hasCs}|${rep2}|${spEmpty}|${spByte.length}|${spMulti}|${spUndef}|${spZero}|${dec}|${rpt}`;\n"
        "  }\n"
        "\n"
        "  function stepArraysAndObjects(iter) {\n"
        "    const items = [];\n"
        "    const b1 = { k: 'v' + iter };\n"
        "    const b2 = 'tok_' + (iter & 7);\n"
        "    items.push(b1, b2, iter, null, undefined);\n"
        "    const popped = items.pop();\n"
        "    const popped2 = items.pop();\n"
        "    const rev = [10, 20, 30, 40].reverse();\n"
        "    const jn = [b2, iter & 15, null, 'end'].join('-');\n"
        "    const inc = [1, NaN, 'tok_1'].includes(NaN) && [10, 20, 30].includes(20, -2) && ![10, 20].includes(10, 1);\n"
        "    const atv = rev.at(-1) + rev.at(0);\n"
        "    const srt = [9, 2, 7, 1, 5].sort((x, y) => x - y).join(',');\n"
        "    const nullObj = Object.create(null);\n"
        "    nullObj.alpha = iter;\n"
        "    const protoObj = { base: 99 };\n"
        "    const child = Object.create(protoObj);\n"
        "    const merged = Object.assign({}, { a: 1, b: b1.k }, null, undefined, { b: 'over', c: iter & 3 });\n"
        "    const fe = Object.fromEntries([['x', iter & 7], ['y', 12]]);\n"
        "    const ois = (Object.is(NaN, NaN) ? 1 : 0) + (Object.is(+0, -0) ? 10 : 0) + (Object.is(b1, b1) ? 2 : 0);\n"
        "    const ho = (hasOwnCall.call(merged, 'b') ? 1 : 0) + (Object.hasOwn(child, 'base') ? 10 : 0);\n"
        "    return `${popped === undefined}:${popped2 === null}:${jn}:${inc}:${atv}:${srt}:${nullObj.alpha}:${child.base}:${merged.b}:${merged.c}:${fe.x + fe.y}:${ois}:${ho}`;\n"
        "  }\n"
        "\n"
        "  function stepFallbacksAndExceptions() {\n"
        "    let tag = 0;\n"
        "    const borrowedStr = 'hello_%E0%20_bad';\n"
        "    try { decodeURIComponent(borrowedStr); } catch (e) { if (e instanceof URIError) tag += 1; }\n"
        "    const badProto = 'not_an_obj';\n"
        "    try { Object.create(badProto); } catch (e) { if (e instanceof TypeError) tag += 2; }\n"
        "    const repStr = 'abc_' + 'def';\n"
        "    try { repStr.repeat(-1); } catch (e) { if (e instanceof RangeError) tag += 4; }\n"
        "    const revProxy = Proxy.revocable([], {});\n"
        "    const pRef = revProxy.proxy;\n"
        "    if (Array.isArray(pRef)) tag += 8;\n"
        "    revProxy.revoke();\n"
        "    try { Array.isArray(pRef); } catch (e) { if (e instanceof TypeError) tag += 16; }\n"
        "    const voObj = { valueOf() { throw new RangeError('boom'); } };\n"
        "    try { Math.imul(voObj, 3); } catch (e) { if (e instanceof RangeError) tag += 32; }\n"
        "    const frozenArr = Object.freeze([1, 2, 3]);\n"
        "    try { frozenArr.reverse(); } catch (e) { if (e instanceof TypeError) tag += 64; }\n"
        "    let setterVal = 0;\n"
        "    const dstWithSetter = { set k(v) { setterVal = v + 10; } };\n"
        "    Object.assign(dstWithSetter, { k: 5 });\n"
        "    if (setterVal === 15) tag += 128;\n"
        "    const dlr = 'a1b2'.replace('1', '$&-$`-$\\'');\n"
        "    if (dlr === 'a1-a-b2b2') tag += 256;\n"
        "    return tag;\n"
        "  }\n"
        "\n"
        "  let h = 2166136261 | 0;\n"
        "  let lastS = '', lastA = '';\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    h = (Math.imul(h ^ stepMathAndPreds(1234567, i), 16777619)) | 0;\n"
        "    lastS = stepStringsAndUri('pre_payload_header', i);\n"
        "    lastA = stepArraysAndObjects(i);\n"
        "    h = (h + lastS.length + lastA.length) | 0;\n"
        "  }\n"
        "  const fb = stepFallbacksAndExceptions();\n"
        "  return `${h}#${fb}#${lastS}#${lastA}`;\n"
        "})()";

    JSValue val = JS_Eval(ctx, src, strlen(src), "<u27_cfunc_direct>", JS_EVAL_TYPE_GLOBAL);
    int bad = JS_IsException(val);
    const char *cstr = bad ? NULL : JS_ToCString(ctx, val);
    if (!cstr)
        bad = 1;
    else
        snprintf(out_buf, out_cap, "%s", cstr);

    if (cstr)
        JS_FreeCString(ctx, cstr);
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    if (mu.obj_count != 2)
        bad = 1;
    JS_FreeRuntime(rt);
    return bad ? 1 : 0;
}

static int test_u27_cfunc_multi_direct_fastpaths(void)
{
    char jit_out[1024];
    char ref_out[1024];
    jit_out[0] = '\0';
    ref_out[0] = '\0';
    CHECK(run_u27_cfunc_direct_on_runtime(0, jit_out, sizeof(jit_out)) == 0,
          "u27 direct multi-arg C builtin fast paths JIT execution & zero-leak check");
    CHECK(run_u27_cfunc_direct_on_runtime(1, ref_out, sizeof(ref_out)) == 0,
          "u27 direct multi-arg C builtin fast paths Tier-0 reference execution");
    CHECK(strcmp(jit_out, ref_out) == 0,
          "u27 direct multi-arg C builtin fast paths match Tier-0 reference output");
    return 0;
}

/* U28: Zero-recursion short-lived object fast-free & object/array/closure/varref pool parity */
static int test_u28_fast_free_and_object_pools(void)
{
    const char *src =
        "function runU28FastFreePools() {\n"
        "  let acc = 0;\n"
        "  const reExec = /^pkg-(\\d+)\\/([a-z]+)_(\\d+)\\.(ts|js)$/;\n"
        "  function matchObj(s) {\n"
        "    const m = reExec.exec(s);\n"
        "    return { isMatch: m !== null, match: m, len: s.length };\n"
        "  }\n"
        "  function makeStore(init) {\n"
        "    let state = init;\n"
        "    const subs = [];\n"
        "    return {\n"
        "      getState: () => state,\n"
        "      subscribe: (fn) => { subs.push(fn); return () => { const k = subs.indexOf(fn); if (k >= 0) subs.splice(k, 1); }; },\n"
        "      setState: (updater) => {\n"
        "        const partial = updater(state);\n"
        "        state = Object.assign({}, state, partial);\n"
        "        const snap = subs.slice();\n"
        "        snap.map(function(cb) { cb(state); });\n"
        "      }\n"
        "    };\n"
        "  }\n"
        "  function makeDetachedAdder(baseArg) {\n"
        "    let localBias = baseArg + 3;\n"
        "    const arrowFn = (x) => { localBias += 1; return x + baseArg + localBias; };\n"
        "    const protoFn = function(x) { return arrowFn(x) + baseArg; };\n"
        "    if ((baseArg & 31) === 31) {\n"
        "      protoFn.prototype.tag = baseArg;\n"
        "    }\n"
        "    return protoFn;\n"
        "  }\n"
        "  const store = makeStore({ count: 0, total: 0, extra: 1 });\n"
        "  const unsub1 = store.subscribe((st) => { acc = (acc + (st.count & 15)) | 0; });\n"
        "  const unsub2 = store.subscribe(function(st) { acc = (acc + (st.total & 31)) | 0; });\n"
        "  for (let i = 0; i < 600; i++) {\n"
        "    /* 1. Short-lived IC object literal + nested 4-prop RegExp.exec array */\n"
        "    const path = (i & 1) ? ('pkg-' + (i & 7) + '/comp_' + (i & 63) + '.ts') : 'miss/path.txt';\n"
        "    const r = matchObj(path);\n"
        "    if (r.isMatch) acc = (acc + r.match[2].length + r.len) | 0;\n"
        "    else acc = (acc + r.len) | 0;\n"
        "    /* 2. Outgrown inline-prop Object.assign({}, state, partial) + function() & arrow closures */\n"
        "    const step = (i % 7) + 1;\n"
        "    store.setState((s) => ({ count: s.count + 1, total: s.total + step, dyn: i & 3 }));\n"
        "    /* 3. Dynamic empty-object growth across 3, 5, 9 properties */\n"
        "    const d = {};\n"
        "    d.a = i; d.b = i + 1; d.c = i + 2; d.d = i + 3; d.e = i + 4;\n"
        "    if ((i & 3) === 0) { d.f = 5; d.g = 6; d.h = 7; d.k = 8; }\n"
        "    acc = (acc + d.a + d.e) | 0;\n"
        "    /* 4. Detached JSVarRef + function() has_prototype closure pool + occasional .prototype access */\n"
        "    const fn = makeDetachedAdder(i & 63);\n"
        "    acc = (acc + fn(2)) | 0;\n"
        "    if ((i & 31) === 31 && fn.prototype.tag !== (i & 63)) return -2801;\n"
        "    /* 5. Medium 16-element fast-array slice/filter recycling */\n"
        "    if ((i & 15) === 0) {\n"
        "      const arr = [1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16];\n"
        "      const sl = arr.slice(2, 14).filter(function(v) { return (v & 1) === 0; });\n"
        "      acc = (acc + sl.length + sl[0]) | 0;\n"
        "    }\n"
        "  }\n"
        "  unsub1();\n"
        "  unsub2();\n"
        "  /* 6. Getter/setter in-place shape transition invalidation & cyclic fallback */\n"
        "  for (let k = 0; k < 40; k++) {\n"
        "    const gs = { x: k, y: k + 1 };\n"
        "    Object.defineProperty(gs, 'y', { get() { return this.x + 10; }, configurable: true });\n"
        "    const cycA = { v: gs.y, peer: null };\n"
        "    const cycB = { v: k, peer: cycA };\n"
        "    cycA.peer = cycB;\n"
        "    acc = (acc + cycA.v + cycB.v) | 0;\n"
        "  }\n"
        "  return (acc + store.getState().count + store.getState().total) | 0;\n"
        "}\n"
        "runU28FastFreePools();\n";

    int32_t jit_val = 0, interp_val = 0;
    CHECK(eval_i32_once("u28_fast_free_pools_jit.js", src, 0, &jit_val) == 0,
          "u28 fast-free & object/array/closure/varref pools JIT eval");
    CHECK(eval_i32_once("u28_fast_free_pools_ref.js", src, 1, &interp_val) == 0,
          "u28 fast-free & object/array/closure/varref pools Tier-0 ref eval");
    CHECK(jit_val == interp_val && jit_val > 0,
          "u28 JIT checksum matches Tier-0 reference checksum");

    /* Zero-leak runtime invariant check: bare runtime after running & freeing context must have 0 leaked objects */
    {
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u28 leak-check runtime alloc");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u28 leak-check context alloc");
        JSValue v = JS_Eval(ctx, src, strlen(src), "u28_leak_check.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(v), "u28 leak-check eval ok");
        int32_t lv = 0;
        CHECK(JS_ToInt32(ctx, &lv, v) == 0 && lv == interp_val, "u28 leak-check result match");
        JS_FreeValue(ctx, v);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        CHECK(
            mu.obj_count == 2,
            "u28 zero leaked JSObjects after context teardown (2 hard-unwind resident sentinels)");
        JS_FreeRuntime(rt);
    }
    return 0;
}

static int u29_eval_pair_check_impl(const char *script, const char *label)
{
    char res_jit[512];
    char res_t0[512];
    const char *prev_jit = getenv("QJS_BASELINE_JIT");
    const char *prev_thr = getenv("QJS_BASELINE_JIT_THRESHOLD");
    char saved_jit[64], saved_thr[64];
    int had_jit = prev_jit != NULL;
    int had_thr = prev_thr != NULL;
    if (had_jit)
        snprintf(saved_jit, sizeof(saved_jit), "%s", prev_jit);
    if (had_thr)
        snprintf(saved_thr, sizeof(saved_thr), "%s", prev_thr);

    for (int mode = 0; mode < 2; mode++) {
        setenv("QJS_BASELINE_JIT", mode == 0 ? "1" : "0", 1);
        if (!had_thr)
            setenv("QJS_BASELINE_JIT_THRESHOLD", "2", 1);
        JSRuntime *rt = JS_NewRuntime();
        CHECK(rt != NULL, "u29 runtime alloc");
        JSContext *ctx = JS_NewContext(rt);
        CHECK(ctx != NULL, "u29 context alloc");
        JSValue val = JS_Eval(ctx, script, strlen(script), "<u29>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(val)) {
            JSValue exc = JS_GetException(ctx);
            const char *es = JS_ToCString(ctx, exc);
            fprintf(stderr, "U29 unexpected exception (%s mode=%d): %s\n", label, mode,
                    es ? es : "?");
            if (es)
                JS_FreeCString(ctx, es);
            JS_FreeValue(ctx, exc);
            JS_FreeContext(ctx);
            JS_FreeRuntime(rt);
            return 1;
        }
        const char *cs = JS_ToCString(ctx, val);
        CHECK(cs != NULL, "u29 ToCString");
        snprintf(mode == 0 ? res_jit : res_t0, sizeof(res_jit), "%s", cs);
        JS_FreeCString(ctx, cs);
        JS_FreeValue(ctx, val);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JSMemoryUsage mu;
        JS_ComputeMemoryUsage(rt, &mu);
        if (mu.obj_count != 2 && mu.obj_count != 0) {
            fprintf(stderr, "U29 leak (%s mode=%d): obj_count=%lld\n", label, mode,
                    (long long)mu.obj_count);
            JS_FreeRuntime(rt);
            return 1;
        }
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

    if (strcmp(res_jit, res_t0) != 0) {
        fprintf(stderr, "U29 parity mismatch (%s): jit=[%s] vs t0=[%s]\n", label, res_jit, res_t0);
        return 1;
    }
    return 0;
}

#define u29_eval_pair_check(script, label)                                                         \
    do {                                                                                           \
        if (u29_eval_pair_check_impl((script), (label)) != 0)                                      \
            return 1;                                                                              \
    } while (0)

static int test_u29_chained_hof_and_return_sro(void)
{
    /* 1. Chained slice().map (void & retained), mid-iteration listener splice/push, & Set.forEach */
    u29_eval_pair_check(
        "(() => {\n"
        "  let acc = 0;\n"
        "  const handlers = [];\n"
        "  const h1 = (e) => { acc += e; };\n"
        "  const h2 = (e) => {\n"
        "    acc += e * 10;\n"
        "    if (e === 7) {\n"
        "      const ix = handlers.indexOf(h2);\n"
        "      if (ix >= 0) handlers.splice(ix, 1);\n"
        "      handlers.push((x) => { acc += x * 100; });\n"
        "    }\n"
        "  };\n"
        "  const h3 = (e) => { acc += e * 3; };\n"
        "  handlers.push(h1, h2, h3);\n"
        "  function emitVoid(evt) {\n"
        "    handlers.slice().map(function(fn) { fn(evt); });\n"
        "  }\n"
        "  function emitRet(evt) {\n"
        "    return handlers.slice(0, 2).map((fn, idx) => (fn(evt), idx + evt)).join(',');\n"
        "  }\n"
        "  let last = '';\n"
        "  for (let i = 1; i <= 40; i++) {\n"
        "    emitVoid(i);\n"
        "    if ((i & 7) === 0) last = emitRet(i);\n"
        "  }\n"
        "  const s = new Set([h1, h3]);\n"
        "  function notifySet(v) { s.forEach((fn) => fn(v)); }\n"
        "  for (let i = 1; i <= 25; i++) notifySet(i);\n"
        "  return acc + '|' + handlers.length + '|' + last;\n"
        "})()",
        "chained_hof_mutation_and_set");

    /* 2. Mid-iteration exception unwind & sparse / custom Symbol.species fallback */
    u29_eval_pair_check(
        "(() => {\n"
        "  let caught = 0, sum = 0;\n"
        "  const arr = [(x) => { sum += x; }, (x) => { if (x === 19) throw new Error('boom19'); sum += x * 2; }, (x) => { sum += x * 5; }];\n"
        "  function run(v) { arr.slice().map(function(cb) { cb(v); }); }\n"
        "  for (let i = 0; i < 30; i++) {\n"
        "    try { run(i); } catch (err) { if (err.message === 'boom19') caught++; }\n"
        "  }\n"
        "  const sp = [10, , 30, 40];\n"
        "  let seen = [];\n"
        "  for (let i = 0; i < 15; i++) seen = sp.slice().filter((v) => v > 15);\n"
        "  let speciesHits = 0;\n"
        "  class SubArr extends Array {\n"
        "    static get [Symbol.species]() { speciesHits++; return Array; }\n"
        "  }\n"
        "  const sa = SubArr.from([1, 2, 3]);\n"
        "  const mapped = sa.map((v) => v * 2);\n"
        "  return sum + '|' + caught + '|' + seen.join(',') + '|' + speciesHits + '|' + mapped.join(',');\n"
        "})()",
        "hof_exception_sparse_species");

    /* 3. Ephemeral array-literal pick [v0..v5][idx] + OOB fallback */
    u29_eval_pair_check(
        "(() => {\n"
        "  function hsvSector(h, p, q, t, v) {\n"
        "    const s = h % 7;\n"
        "    const r = [v, q, p, p, t, v][s];\n"
        "    const g = [t, v, v, q, p, p][s];\n"
        "    return (r === undefined ? -1 : r) + (g === undefined ? -2 : g);\n"
        "  }\n"
        "  let tot = 0;\n"
        "  for (let i = 0; i < 80; i++) tot += hsvSector(i, i + 1, i + 2, i + 3, i + 4);\n"
        "  return String(tot);\n"
        "})()",
        "ephemeral_array_lit_pick");

    /* 4. Intra-function local SRO (hot non-escaping + cold escape) & multi-return ES5/ES6 return-literal SRO */
    u29_eval_pair_check(
        "(() => {\n"
        "  let hookCnt = 0;\n"
        "  function matcher(str, retObj, onRes) {\n"
        "    const ok = str.length >= 3;\n"
        "    const result = { glob: '*.js', input: str, output: str + '!', len: str.length, isMatch: ok };\n"
        "    if (onRes) onRes(result);\n"
        "    return retObj ? result : ok;\n"
        "  }\n"
        "  function test2(input) {\n"
        "    if (input === '') return { isMatch: false, output: '' };\n"
        "    return { isMatch: input[0] === 'a', match: input.slice(0, 2), output: input + '_ok' };\n"
        "  }\n"
        "  function rgbToHsv(x) {\n"
        "    return { h: (x * 3) & 255, s: (x * 5) & 100, v: (x * 7) & 100, a: 1 };\n"
        "  }\n"
        "  function roundHsv(x) {\n"
        "    var e = rgbToHsv(x);\n"
        "    return { h: e.h + 1, s: e.s + 2, v: e.v + 3, a: e.a };\n"
        "  }\n"
        "  function consumeAll(i) {\n"
        "    const { isMatch, match, output } = test2(i === 15 ? '' : (i & 1 ? 'abc' : 'xyz'));\n"
        "    var r2 = roundHsv(i);\n"
        "    var h0 = (rgbToHsv(i + 1)).h;\n"
        "    const m = matcher(output || 'ab', i === 35, i === 28 ? (o) => { if (o.isMatch) hookCnt += o.len; } : null);\n"
        "    const mv = (typeof m === 'object') ? m.len : (m ? 1 : 0);\n"
        "    return (isMatch ? 10 : 1) + (match ? match.length : 0) + r2.h + r2.s + r2.v + h0 + mv;\n"
        "  }\n"
        "  let total = 0;\n"
        "  for (let i = 0; i < 60; i++) total += consumeAll(i);\n"
        "  return total + '|' + hookCnt;\n"
        "})()",
        "local_and_return_sro_parity");
    printf(
        "  [PASS] U29: chained Array/Set HOF fusion, array-literal pick & local/return SRO parity + 0 leaks\n");
    return 0;
}

static int test_u30_p1_p4_gc_call_array_regexp_fastpaths(void)
{
    /* 1. P1: Leaf plain-object recycling, owned-tail closure teardown, & cyclic array/closure minor GC */
    u29_eval_pair_check(
        "(() => {\n"
        "  function makeNode(i, shared) {\n"
        "    let state = i;\n"
        "    const step = (d) => { state += d; return { v: state, tag: shared.tag, ok: (state & 1) === 0 }; };\n"
        "    step.meta = { idx: i };\n"
        "    return step;\n"
        "  }\n"
        "  const shared = { tag: 'leaf_shared' };\n"
        "  let sum = 0;\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    const fn = makeNode(i, shared);\n"
        "    const r1 = fn(3);\n"
        "    const r2 = fn(5);\n"
        "    sum += r1.v + r2.v + (r2.ok ? 1 : 0) + fn.meta.idx;\n"
        "    if ((i & 7) === 0) {\n"
        "      const cycA = [i, null];\n"
        "      const cycF = () => cycA[0];\n"
        "      cycA[1] = cycF;\n"
        "      sum += cycF();\n"
        "    }\n"
        "  }\n"
        "  return String(sum);\n"
        "})()",
        "u30_p1_leaf_obj_closure64_and_cyclic_arr");

    /* 2. P2: Zero-JSStackFrame non-reentrant CFuncs, tail-call PolyCallIC, & tier-upgrade callee resilience */
    u29_eval_pair_check(
        "(() => {\n"
        "  function leafA(s, k) {\n"
        "    let x = k + 1;\n"
        "    const t = s.trim().toLowerCase();\n"
        "    return t.includes('ab') ? (t.slice(1, 4).charCodeAt(0) + x) : (t.indexOf('z') + x);\n"
        "  }\n"
        "  function leafB(s, k) {\n"
        "    let y = k * 2;\n"
        "    return String.fromCharCode(65 + (k & 15)).repeat(2).concat(s.substring(0, 2)).length + y;\n"
        "  }\n"
        "  function dispatchTail(fn, s, k) {\n"
        "    return fn(s, k);\n"
        "  }\n"
        "  let acc = 0, errOk = 0;\n"
        "  for (let i = 0; i < 140; i++) {\n"
        "    acc += dispatchTail((i & 3) ? leafA : leafB, '  AbCdEf  ', i);\n"
        "  }\n"
        "  function badIncludes(s) { return s.includes(/re/); }\n"
        "  for (let i = 0; i < 20; i++) {\n"
        "    try { badIncludes('abc'); } catch (e) { if (e instanceof TypeError && String(e.stack).includes('badIncludes')) errOk++; }\n"
        "  }\n"
        "  return acc + '|' + errOk;\n"
        "})()",
        "u30_p2_thin_cfunc_tail_poly_and_stacktrace");

    /* 3. P3: Pre-sized Array(N) sequential fill, dynamic tail append, & prototype string-key cache + invalidation */
    u29_eval_pair_check("(() => {\n"
                        "  function fillPresized(n, bias) {\n"
                        "    const a = new Array(n);\n"
                        "    for (let i = 0; i < n; i++) a[i] = i * 3 + bias;\n"
                        "    return a[0] + a[n - 1] + a.length;\n"
                        "  }\n"
                        "  const proto = { alpha: 11, beta: 29, gamma() { return 47; } };\n"
                        "  function readDynKey(o, k1, k2) {\n"
                        "    const s1 = k1 + 'pha';\n"
                        "    const s2 = k2 + 'ta';\n"
                        "    return o[s1] + o[s2] + o['gam' + 'ma']();\n"
                        "  }\n"
                        "  let total = 0;\n"
                        "  for (let i = 0; i < 80; i++) {\n"
                        "    total += fillPresized(24, i);\n"
                        "    const inst = Object.create(proto);\n"
                        "    inst.own = i;\n"
                        "    if (i === 50) proto.beta = 100;\n"
                        "    if (i === 65) inst.alpha = 500;\n"
                        "    total += readDynKey(inst, 'al', 'be') + inst.own;\n"
                        "  }\n"
                        "  return String(total);\n"
                        "})()",
                        "u30_p3_presized_array_and_proto_str_key");

    /* 4. P4: Hoisted backtracking RJIT empty/literal replace, search-window scan, & large dynamic RegExp cache */
    u29_eval_pair_check(
        "(() => {\n"
        "  const ansi = /[\\u001B\\u009B][[\\]()#;?]*(?:(?:(?:(?:;[-a-zA-Z\\d\\/#&.:=?%@~_]+)*|[a-zA-Z\\d]+(?:;[-a-zA-Z\\d\\/#&.:=?%@~_]*)*)?\\u0007)|(?:(?:\\d{1,4}(?:;\\d{0,4})*)?[\\dA-PR-TZcf-nq-uy=><~]))/g;\n"
        "  const sample = ('\\u001B[31mHello\\u001B[39m \\u001B[1;32mWorld\\u001B[0m! ').repeat(16);\n"
        "  const winRx = /\\b(?:jan|feb|mar|apr|may|jun|jul|aug|sep|oct|nov|dec)[a-z]*\\s+\\d{1,2},?\\s+\\d{4}/gi;\n"
        "  const longAlt = Array.from({ length: 80 }, (_, idx) => 'tok_' + idx + '_[a-z0-9]{2,4}').join('|');\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 30; i++) {\n"
        "    const clean = sample.replace(ansi, '');\n"
        "    const tagged = sample.replace(ansi, '#');\n"
        "    const dates = ('note on Oct 14, 2026 and Dec 3, 2027 end').match(winRx);\n"
        "    const dyn = new RegExp('(?:' + longAlt + ')', 'g');\n"
        "    const m = ('xx tok_42_ab9 yy tok_7_z12 zz').match(dyn);\n"
        "    acc += clean.length + tagged.length + (dates ? dates.length : 0) + (m ? m.length : 0);\n"
        "  }\n"
        "  return String(acc);\n"
        "})()",
        "u30_p4_hoisted_rjit_window_and_large_re_cache");

    printf(
        "  [PASS] U30: P1-P4 fast-free/GC, zero-SF CFunc & tail PolyCallIC, pre-sized array/proto-sk, and hoisted RJIT parity + 0 leaks\n");
    return 0;
}
static int test_u31_c1_c4_call_dispatch_and_lazy_vrefs_fastpaths(void)
{
    /* 1. C1: Tagged CFunc Call-IC (monomorphic, polymorphic CFunc, mixed JS + CFunc, direct_c + pure-ASM + exception) */
    u29_eval_pair_check(
        "(() => {\n"
        "  function callMonoCF(fn, s, a, b) {\n"
        "    return fn(s, a, b);\n"
        "  }\n"
        "  const sliceFn = (s, a, b) => s.slice(a, b);\n"
        "  function callMixed(fn, x, y) {\n"
        "    return fn(x, y);\n"
        "  }\n"
        "  const jsComb = (x, y) => { let t = x + y; for (let k = 0; k < 3; k++) t = (t * 3 + k) | 0; return t; };\n"
        "  function callMethodCF(arr, v) {\n"
        "    arr.push(v);\n"
        "    const ok = Array.isArray(arr);\n"
        "    return ok ? arr.pop() : -1;\n"
        "  }\n"
        "  let acc = 0, caught = 0;\n"
        "  const box = [1, 2];\n"
        "  for (let i = 0; i < 160; i++) {\n"
        "    acc += Math.imul(i + 3, 7) + Math.max(i, 50) + Math.min(i, 25) + Math.clz32(i + 1);\n"
        "    acc += callMonoCF(sliceFn, 'abcdefghij', 1, 6).length;\n"
        "    const fn = (i & 3) === 0 ? Math.imul : ((i & 3) === 1 ? Math.max : jsComb);\n"
        "    acc += callMixed(fn, i + 2, 5);\n"
        "    acc += callMethodCF(box, i);\n"
        "    acc += ('  HelloWorld  ').trim().indexOf('World');\n"
        "  }\n"
        "  const badVo = { valueOf() { throw new RangeError('cf_vo_err'); } };\n"
        "  for (let i = 0; i < 15; i++) {\n"
        "    try { callMixed(Math.imul, badVo, 3); } catch (e) { if (e instanceof RangeError) caught++; }\n"
        "  }\n"
        "  return acc + '|' + caught + '|' + box.length;\n"
        "})()",
        "u31_c1_tagged_cfunc_call_ic_and_mixed_poly");

    /* 2. C2: Dynamic 1-Way Call Site (new Function / unwarmed / 5-target megamorphic -> dynamic steady-state + GC epoch invalidation) */
    u29_eval_pair_check(
        "(() => {\n"
        "  function runner(fn, x, y) {\n"
        "    let s = 0;\n"
        "    for (let k = 0; k < 8; k++) s = (s + fn(x + k, y)) | 0;\n"
        "    return s;\n"
        "  }\n"
        "  const f1 = (a, b) => { let r = a; for (let i = 0; i < 2; i++) r += b; return r; };\n"
        "  const f2 = (a, b) => { let r = a * 2; for (let i = 0; i < 2; i++) r -= b; return r; };\n"
        "  const f3 = (a, b) => { let r = a ^ b; for (let i = 0; i < 2; i++) r += i; return r; };\n"
        "  const f4 = (a, b) => { let r = a + 7; for (let i = 0; i < 2; i++) r += b; return r; };\n"
        "  const f5 = (a, b) => { let r = a + 11; for (let i = 0; i < 2; i++) r += b; return r; };\n"
        "  const fns = [f1, f2, f3, f4, f5];\n"
        "  let total = 0;\n"
        "  /* Drive runner CallIC to 5-way megamorphic, then repeatedly call dynamic new Function instances! */\n"
        "  for (let i = 0; i < 50; i++) total += runner(fns[i % 5], i, 3);\n"
        "  for (let round = 0; round < 20; round++) {\n"
        "    const dyn = new Function('a', 'b', 'let v = a + ' + round + '; for (let j = 0; j < 3; j++) v += b; return v;');\n"
        "    for (let k = 0; k < 12; k++) total += runner(dyn, k, round);\n"
        "  }\n"
        "  return String(total);\n"
        "})()",
        "u31_c2_dyn_call_site_new_function_and_megamorphic");

    /* 3. C3: Lazy-var_refs Thin-Tiny/Compact/Full closure creation, mutated captured arg safety, under-application & exception unwind */
    u29_eval_pair_check(
        "(() => {\n"
        "  /* Thin-Tiny capturing local (var_count <= 4, stack <= 8, var_ref_count <= 8) */\n"
        "  function tinyMaker(seed) {\n"
        "    let c = seed + 1;\n"
        "    const inc = (d) => { c += d; return c; };\n"
        "    return inc(2) + inc(5);\n"
        "  }\n"
        "  /* Thin-Tiny escaping detached closure mutating captured local to refcounted object */\n"
        "  function tinyEscapingObj(tag) {\n"
        "    let box = 1;\n"
        "    const setObj = (v) => { const prev = box; box = { v, tag }; return typeof prev === 'object' ? prev.v : prev; };\n"
        "    setObj(10);\n"
        "    return setObj;\n"
        "  }\n"
        "  /* Child closure mutating captured argument -> BORROW_ARGS must be disabled so caller local stays intact! */\n"
        "  function mutateCapturedArg(objArg, numArg) {\n"
        "    const mut = () => { objArg = { replaced: 99 }; numArg += 50; return objArg.replaced + numArg; };\n"
        "    return mut();\n"
        "  }\n"
        "  /* Thin-Compact (var_count = 8) & Thin-Full (var_count = 20) + under-applied call + exception inside lazy_vrefs frame */\n"
        "  function compactMaker(a, b, c) {\n"
        "    let v0 = a, v1 = b, v2 = c || 7, v3 = 1, v4 = 2, v5 = 3;\n"
        "    const fn = (x) => { v0 += x; v5 += v2; return v0 + v1 + v3 + v4 + v5; };\n"
        "    return fn(4);\n"
        "  }\n"
        "  function fullUnderAppliedWalk(def, seed, optOuter) {\n"
        "    const ks = Object.keys(def);\n"
        "    const mp = new Map();\n"
        "    let l0 = seed, l1 = ks.length, l2 = optOuter ? 1 : 2, l3 = { a: seed }, l4 = [seed];\n"
        "    let l5 = 5, l6 = 6, l7 = 7, l8 = 8, l9 = 9, l10 = 10, l11 = 11, l12 = 12;\n"
        "    let l13 = 13, l14 = 14, l15 = 15, l16 = 16, l17 = 17, l18 = 18, l19 = 19;\n"
        "    let l20 = { x: 20 }, l21 = { x: 21 }, l22 = { x: 22 }, l23 = { x: 23 }, l24 = { x: 24 }, l25 = { x: 25 };\n"
        "    mp.set(ks[0], l0 + l1 + l2);\n"
        "    const step = (d) => (l0 + l5 + l12 + l19 + l22.x + l25.x + d) | 0;\n"
        "    return (mp.get(ks[0]) + l3.a + l4[0] + l6 + l7 + l8 + l9 + l10 + l11 + l13 + l14 + l15 + l16 + l17 + l18 + l20.x + l21.x + l23.x + l24.x + step(3)) | 0;\n"
        "  }\n"
        "  function throwingClosureHost(k) {\n"
        "    let captured = { k };\n"
        "    const boom = () => { captured = { k: k + 1 }; if (k === 17) throw new Error('lazy_vref_boom'); return captured.k; };\n"
        "    return boom();\n"
        "  }\n"
        "  let acc = 0, errs = 0;\n"
        "  const callerKeep = { replaced: 1 };\n"
        "  let callerNum = 5;\n"
        "  for (let i = 0; i < 120; i++) {\n"
        "    acc += tinyMaker(i);\n"
        "    const esc = tinyEscapingObj('t' + (i & 3));\n"
        "    acc += esc(i + 20) + esc(i + 30);\n"
        "    acc += mutateCapturedArg(callerKeep, callerNum);\n"
        "    if (callerKeep.replaced !== 1 || callerNum !== 5) return 'BORROW_CORRUPT';\n"
        "    acc += compactMaker(i, 2); /* under-applied Thin-Compact! */\n"
        "    acc += fullUnderAppliedWalk(callerKeep, i); /* under-applied Thin-Full (>24 locals, stack<=12)! */\n"
        "    try { acc += throwingClosureHost(i & 31); } catch (e) {\n"
        "      if (e.message === 'lazy_vref_boom' && String(e.stack).includes('throwingClosureHost')) errs++;\n"
        "    }\n"
        "  }\n"
        "  return acc + '|' + errs;\n"
        "})()",
        "u31_c3_lazy_vrefs_thin_closures_and_captured_arg_mutation");

    /* 4. C4: JS_IC_OWN + JS_IC_PROTO direct-frame method watchpoint dispatch + dynamic method replacement */
    u29_eval_pair_check(
        "(() => {\n"
        "  class ProtoCalc {\n"
        "    step(a, b) { let s = this.base + a; for (let i = 0; i < 2; i++) s += b; return s; }\n"
        "  }\n"
        "  function makeOwnCalc(base) {\n"
        "    return {\n"
        "      base,\n"
        "      step(a, b) { let s = this.base + a * 2; for (let i = 0; i < 2; i++) s += b; return s; }\n"
        "    };\n"
        "  }\n"
        "  function invokeOwn(o, x, y) { return o.step(x, y); }\n"
        "  function invokeMixed(o, x, y) { return o.step(x, y); }\n"
        "  const own1 = makeOwnCalc(10);\n"
        "  const own2 = makeOwnCalc(20);\n"
        "  const pr1 = new ProtoCalc(); pr1.base = 30;\n"
        "  let sum = 0;\n"
        "  for (let i = 0; i < 150; i++) {\n"
        "    sum += invokeOwn((i & 1) ? own1 : own2, i, 3);\n"
        "    sum += invokeMixed((i % 3 === 0) ? pr1 : own1, i, 4);\n"
        "    if (i === 100) {\n"
        "      own1.step = function(a, b) { return this.base + a + b + 777; };\n"
        "    }\n"
        "  }\n"
        "  return String(sum);\n"
        "})()",
        "u31_c4_own_and_proto_method_watchpoint_parity");

    printf(
        "  [PASS] U31: C1-C4 tagged CFunc Call-IC, dynamic T2 call site, lazy-vrefs Thin closures & own/proto method watchpoints + 0 leaks\n");
    return 0;
}
#undef u29_eval_pair_check

#define u32_eval_pair_check(script, label)                                                         \
    do {                                                                                           \
        if (u29_eval_pair_check_impl((script), (label)) != 0)                                      \
            return 1;                                                                              \
    } while (0)
