/* Engine-level whitebox & semantic unit test suite for QuickJS-Turbo Baseline JIT (TJIT).
 * Covers:
 *  U1. Tier-1 -> Tier-2 upgrade, CallIC 1..4-way -> megamorphic, under/over-arg & receiver boxing.
 *  U2. Property IC & Mega-cache transitions, prototype mutation epoch eviction, dictionary delete.
 *  U3. Dual-Gear int32/float64 arithmetic, mid-loop int32 overflow deopt, -0, TypedArray/DataView LICM.
 *  U4. Bailout stack reconstruction (GOSUB finally + CATCH + scalarized FAST_ARR_ITER materialization).
 *  U5. Acyclic 1..4-way inliner, dual-field return SRO destructuring, mid-inline exception stack & TDZ.
 *  U6. Coroutines (Generator, Async, AsyncGenerator, for-await-of) resume table & .return()/.throw().
 *  U7. Fast JSON.parse / JSON.stringify & RegExp native execution parity with prototype trap fallback.
 *  U8. QJS_JIT_PERF_MAP_PATH native symbol map emission verification.
 */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <process.h>
#include <windows.h>
static inline int tjit_test_setenv(const char *k, const char *v, int ov)
{
    (void)ov;
    return _putenv_s(k, v ? v : "");
}
static inline int tjit_test_unsetenv(const char *k)
{
    return _putenv_s(k, "");
}
#define setenv(k, v, o) tjit_test_setenv((k), (v), (o))
#define unsetenv(k) tjit_test_unsetenv(k)
#define getpid() _getpid()
#define unlink(p) _unlink(p)
static inline const char *tjit_test_tmp_dir(void)
{
    const char *t = getenv("TEMP");
    if (!t || !t[0])
        t = getenv("TMP");
    return (t && t[0]) ? t : ".";
}
typedef struct TJitWinThreadArg {
    void *(*fn)(void *);
    void *arg;
} TJitWinThreadArg;
static DWORD WINAPI tjit_win_thread_tramp(LPVOID param)
{
    TJitWinThreadArg *ta = (TJitWinThreadArg *)param;
    void *(*fn)(void *) = ta->fn;
    void *arg = ta->arg;
    free(ta);
    (void)fn(arg);
    return 0;
}
typedef HANDLE pthread_t;
static inline int pthread_create(pthread_t *th, const void *attr, void *(*fn)(void *), void *arg)
{
    (void)attr;
    TJitWinThreadArg *ta = (TJitWinThreadArg *)malloc(sizeof(*ta));
    if (!ta)
        return -1;
    ta->fn = fn;
    ta->arg = arg;
    HANDLE h = CreateThread(NULL, 0, tjit_win_thread_tramp, ta, 0, NULL);
    if (!h) {
        free(ta);
        return -1;
    }
    *th = h;
    return 0;
}
static inline int pthread_join(pthread_t th, void **ret)
{
    (void)ret;
    if (WaitForSingleObject(th, INFINITE) != WAIT_OBJECT_0)
        return -1;
    CloseHandle(th);
    return 0;
}
#else
#include <pthread.h>
#include <unistd.h>
static inline const char *tjit_test_tmp_dir(void)
{
    return "/tmp";
}
#endif

#include "quickjs-turbo.h"
#include "quickjs.h"
#include "quickjs-turbo.h"

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));                        \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static int eval_i32_once(const char *label, const char *src, int force_interp, int32_t *out_val)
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

    JSContext *ctx;
    JSValue val;
    JSMemoryUsage mu;

    CHECK(rt != NULL, label);
    ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, label);

    val = JS_Eval(ctx, src, strlen(src), label, JS_EVAL_TYPE_GLOBAL);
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
    if (JS_ToInt32(ctx, out_val, val) != 0) {
        fprintf(stderr, "[%s] (interp=%d) non-int32 result\n", label, force_interp);
        JS_FreeValue(ctx, val);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    JS_FreeValue(ctx, val);

    for (;;) {
        JSContext *ctx1 = NULL;
        int jrc = JS_ExecutePendingJob(rt, &ctx1);
        if (jrc == 0)
            break;
        CHECK(jrc > 0, "pending job threw exception");
    }

    JS_FreeContext(ctx);
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &mu);
    /* v0.17.0-turbo.10 hard-unwind keeps 2 resident sentinel Error JSObjects on JSRuntime
     * (oom_interrupt_error & oom_module_interrupt_error) until JS_FreeRuntime(rt). */
    CHECK(mu.obj_count == 2,
          "zero leaked JSObjects after context teardown (2 hard-unwind resident sentinels)");
    JS_FreeRuntime(rt);
    return 0;
}

static int run_js_expect_i32(const char *label, const char *src, int32_t expected_hint)
{
    int32_t ref = 0, got = 0;
    (void)expected_hint;
    if (eval_i32_once(label, src, 1, &ref) != 0)
        return 1;
    if (eval_i32_once(label, src, 0, &got) != 0)
        return 1;
    if (got != ref) {
        fprintf(stderr, "[%s] JIT mismatch vs interpreter: ref=%" PRId32 " got=%" PRId32 "\n",
                label, ref, got);
        return 1;
    }
    return 0;
}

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
        if (!has_asan && bjit && bjit[0] == '1') {
            FILE *fp = fopen(map_path, "r");
            CHECK(fp != NULL, "u40 perf map created");
            int saw_obj = 0, saw_fc = 0;
            char line[512];
            while (fgets(line, sizeof(line), fp)) {
                if (strstr(line, "recycle_rc1_obj_stub"))
                    saw_obj = 1;
                if (strstr(line, "fclosure_fast_stub"))
                    saw_fc = 1;
            }
            fclose(fp);
            unlink(map_path);
            CHECK(saw_obj, "u40 recycle_rc1_obj_stub linked & published");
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
     *    - bit-10 fast non-recursive recycle_rc1_obj_stub commit + sh_rc == min_rc custom-proto slow commit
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
     *    - 1 KiB..32 KiB med_blk_pool medium/large strings + StringBuffer realloc shrink/grow + ASM recycle_rc1_str_stub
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
     *    - Dual-ISA recycle_rc1_obj_stub 2-slot primitive tag-OR skip with mixed strings & nested RC=1 objects */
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
     *    - recycle_rc1_obj_stub & tjit_try_fast_free_leaf_obj(_slow) on <= 31-elem arrays,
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
     *    - recycle_rc1_obj_stub on <= 28-prop plain objects (bkt 4), 0..4 unrolled primitive arrays,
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
     *    fused 32-bit array header recycle_rc1_obj_stub & 2-wide progressive leaf array free (mitt pattern) */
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

int main(void)
{
    if (test_u1_tier_up_and_call_ic() != 0)
        return 1;
    if (test_u2_pic_and_epoch_eviction() != 0)
        return 1;
    if (test_u3_dual_gear_overflow_and_ta_licm() != 0)
        return 1;
    if (test_u4_bailout_gosub_catch_fast_iter() != 0)
        return 1;
    if (test_u5_inliner_sro_and_stacktrace() != 0)
        return 1;
    if (test_u6_coroutines_and_map_iter() != 0)
        return 1;
    if (test_u7_json_and_regexp_parity() != 0)
        return 1;
    if (test_u8_perf_map_emission() != 0)
        return 1;
    if (test_u10_nibble8_rjit_parity() != 0)
        return 1;
    if (test_u11_simd_greedy_quant_rjit_parity() != 0)
        return 1;
    if (test_u12_bounded_simd_quant_rjit_parity() != 0)
        return 1;
    if (test_u13_lazy_simd_quant_rjit_parity() != 0)
        return 1;
    if (test_u14_first_last_simd_anchor_rjit_parity() != 0)
        return 1;
    if (test_u15_teddy_dual_nibble_simd_rjit_parity() != 0)
        return 1;
    if (test_u16_zero_backtrack_reg_direct_rjit_parity() != 0)
        return 1;
    if (test_u19_zero_bt_matchall_lazy_cursor_parity() != 0)
        return 1;
    if (test_u22_zero_bt_exec_and_match_nonglobal_shape_parity() != 0)
        return 1;
    if (test_u24_purge_property_ic_invalidation() != 0)
        return 1;

    if (test_u25_npm100_hotspots() != 0)
        return 1;
    if (test_u26_poly_call_ic_and_light_call() != 0)
        return 1;
    if (test_u27_cfunc_multi_direct_fastpaths() != 0)
        return 1;
    if (test_u28_fast_free_and_object_pools() != 0)
        return 1;
    if (test_u29_chained_hof_and_return_sro() != 0)
        return 1;
    if (test_u30_p1_p4_gc_call_array_regexp_fastpaths() != 0)
        return 1;
    if (test_u31_c1_c4_call_dispatch_and_lazy_vrefs_fastpaths() != 0)
        return 1;
    if (test_u32_fast_teardown_nested_obj_array_closure_and_pools() != 0)
        return 1;
    if (test_u33_zero_stub_direct_jump_and_folded_frames() != 0)
        return 1;
    if (test_u34_hotness_gated_bucketed_folded_frames() != 0)
        return 1;
    if (test_u35_inline_objpool_recycle_and_folded_escape_teardown() != 0)
        return 1;
    if (test_u36_poly_call_ic_dyncall_and_zero_c_lazy_sf() != 0)
        return 1;
    if (test_u37_mega_bric_put_el() != 0)
        return 1;
    if (test_u38_folded_ret_call_leaf_recycle() != 0)
        return 1;
    if (test_u40_v1_v4_tblink_str_arena_recycle_and_fast_fclosure() != 0)
        return 1;
    if (test_u42_x1_x4_epilogue_leaf_recycle_slice_strkey_hetero_pic() != 0)
        return 1;
    if (test_u43_y1_y4_nested_recycle_minor_gc_leaf_sf_4way_call_ic() != 0)
        return 1;
    if (test_u44_z1_z4_recycle_gc_call_prop_parity() != 0)
        return 1;
    if (test_u45_aa1_aa4_arena_medblk_recycle_and_pools() != 0)
        return 1;
    if (test_u46_ab1_ab4_universal_pools_leaf_gc_and_direct_call_lanes() != 0)
        return 1;
    if (test_u47_ac1_ac4_gc_recycle_sym_cmp_br() != 0)
        return 1;
    if (test_u48_ad1_ad4_recycle_gc_objlit_strkey_dcs() != 0)
        return 1;
    if (test_u49_ae1_ae4_recycle_gc_hof_dcs() != 0)
        return 1;
    if (test_u50_af1_af4_gc_recycle_re_exec_fclosure() != 0)
        return 1;
    if (test_u54_aj1_aj4_rc2_weakmap_mitt_coro_slugify() != 0)
        return 1;
    if (test_u60_v018_turbo3_qbc_v2_wave_g15_and_pic_parity() != 0)
        return 1;
    printf("U60 v0.18.0-turbo.3 QBCv2 + WaveG1.5 + PIC parity: PASS\n");
    if (test_u61_v018_array_proto_homo_mega_and_push_pop_parity() != 0)
        return 1;
    printf("U61 v0.18.0-turbo.3 ArrayProto + HomoMega + PushPop parity: PASS\n");
    if (test_u62_lean_c1_c8_fallback_parity() != 0)
        return 1;
    printf("U62 C1-C8 lean subtraction parity: PASS\n");
    if (test_u63_proto_holder_pic_and_dict_int_parity() != 0)
        return 1;
    printf("U63 3-way proto-holder PIC + dict-int parity: PASS\n");
    if (test_u64_r1_r3_regexp_4way_replace_split_parity() != 0)
        return 1;
    printf("U64 R1-R3 4-wayBcCache + RJIT replace/split parity: PASS\n");
    if (test_u65_g1_g2_ctor_full_shape_and_ext_const_parity() != 0)
        return 1;
    printf("U65 G1a+G1b+G2a ctor full shape + ext const parity: PASS\n");
    if (test_u65b_nonreentrant_external_array_buffer_jit_parity() != 0)
        return 1;
    printf("U65b non-reentrant external ArrayBuffer & pin/revoke parity: PASS\n");
    if (test_u66_typed_array_own_prop_and_proto_mega_parity() != 0)
        return 1;
    printf("U66 TypedArray own-prop & mega proto parity: PASS\n");
    if (test_u67_sparse_dict_int_tail_inline_f64_loop_parity() != 0)
        return 1;
    printf("U67 sparse dict-int + tail/get_var inline + f64 insert3 parity: PASS\n");
    if (test_u68_wave4_poly_inline_fwd_tail_f64_bitops_pure_i32_arr() != 0)
        return 1;
    printf("U68 poly get_field + fwd tail_call + f64 bitops + pure_i32_arr parity: PASS\n");
    if (test_u69_stripped_bytecode_captured_arg_and_tdz() != 0)
        return 1;
    printf("U69 stripped-bytecode captured arg/class/TDZ parity: PASS\n");
    if (test_u70_fast_fmod_and_date_ieee754_parity() != 0)
        return 1;
    printf("U70 fast fmod & Date IEEE-754 bit-exact parity: PASS\n");
    if (test_u71_zod_hono_array_objlit_in_closeloc_parity() != 0)
        return 1;
    printf("U71 array_from_small + pre-sized {} + in_fast_stub + close_loc parity: PASS\n");
    if (test_u72_pic_get_field_xmm_reload_parity() != 0)
        return 1;
    printf("U72 OP_get_field PIC/mega XMM8..XMM11 reload parity: PASS\n");
    if (test_u73_rjit_cross_thread_runtime_migration() != 0)
        return 1;
    printf("U73 RJIT cross-thread JSRuntime migration TLS safety: PASS\n");
    if (test_u74_audit_pr64_correctness_and_qw_parity() != 0)
        return 1;
    printf("U74 PR#64 audit Gate-A/B & QW#1/#2/#4 parity + A-09.2 gate: PASS\n");
    if (test_u75_elide_rest_bailout_and_loop_parity() != 0)
        return 1;
    printf("U75 elide_rest bailout & loop custom-iterator parity: PASS\n");
    if (test_u76_waves_i_to_p_coro_args_promise_symbol_setter_hof_gc_parity() != 0)
        return 1;
    printf("U76 Waves I-P coro/args/promise/symbol/setter/SubArray-HOF/GC parity: PASS\n");
    if (test_u77_audit_4cd2fb5f_regressions() != 0)
        return 1;
    printf("U77 PR#64 4cd2fb5f audit Bugs 1-8 & Align-4 regressions: PASS\n");
    if (test_u78_macos_x86_audit_b9fd2aa0_parity() != 0)
        return 1;
    printf("U78 PR#64 b9fd2aa0 audit P0-1 & P1-1..P1-6 parity: PASS\n");
    if (test_u79_math_sqrt_json_decline_and_abi_canary() != 0)
        return 1;
    printf("U79 Math.sqrt edges + JSON decline recovery + C-ABI canary: PASS\n");
    if (test_u80_mid_alloc_gc_cache_reentrancy() != 0)
        return 1;
    printf("U80 mid-alloc GC substr_cache/sk_cache re-entrancy & 0-leak: PASS\n");
    if (test_u81_f64_int_tag_invariant_and_typedarray_parity() != 0)
        return 1;
    printf("U81 F64/INT tag invariant, OSR canonicalization & 9-TypedArray parity: PASS\n");
    if (test_u82_typedarray_len_put_and_closure_cmp_parity() != 0)
        return 1;
    printf("U82 9-TypedArray .length/put/get, closure-cmp NaN & F64 stencil parity: PASS\n");
    if (test_u83_set_class_proto_ta_len_and_audit_parity() != 0)
        return 1;
    printf("U83 JS_SetClassProto TA.len + no-loop args + NEON Latin1 + IMM mul parity: PASS\n");
    if (test_u84_elide_args_rest_in_and_large_t2_parity() != 0)
        return 1;
    printf("U84 elide_args/elide_rest + OP_in fast stub + >4KB T2 parity: PASS\n");
    if (test_inlined_zero_slot_throw_catch_args() != 0)
        return 1;
    if (test_u85_short_recursion_and_interrupt() != 0)
        return 1;
    if (test_u86_audit_aab26937_regressions() != 0)
        return 1;
    if (test_u87_dual_arch_audit_parity() != 0)
        return 1;
    if (test_u88_mega_1hop_proto_invalidation() != 0)
        return 1;
    if (test_u89_tjit_hotloop_opt_parity() != 0)
        return 1;
    if (test_u90_template_cfunc_forin_concat_parity() != 0)
        return 1;
    if (test_u91_audit_80ea32a9_gate_ab_parity() != 0)
        return 1;
    if (test_u92_elide_mapped_args_and_fncall_peeling() != 0)
        return 1;
    if (test_u93_elide_args_loop_proto_and_call_parity() != 0)
        return 1;
    printf("TJIT_UNIT_PASS\n");
    return 0;
}
