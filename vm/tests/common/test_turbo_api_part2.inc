/* QuickJS-Turbo API Tests: Part 2 */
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
