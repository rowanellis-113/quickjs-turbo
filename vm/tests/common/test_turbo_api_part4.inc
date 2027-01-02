/* QuickJS-Turbo API Tests: Part 4 */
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
    if (base_info.jit_compiled && getenv("QJS_BASELINE_JIT") == NULL &&
        getenv("QJS_WASM_JIT") == NULL && getenv("QJS_WASM_JIT_LAYER") == NULL &&
        getenv("QJS_DISABLE_INTERP_FRAME") == NULL &&
        getenv("QJS_DISABLE_REGISTER_INTERP") == NULL &&
        (def_before.flags & QJS_TURBO_OPT_JIT_MASK) == 0u) {
        if (strcmp(base_info.backend_name, "WASM32_TURBO") == 0)
            assert(base_info.jit_enabled == 0u);
        else if (base_info.native_vm_active || strcmp(base_info.backend_name, "C_FALLBACK") == 0)
            assert(base_info.jit_enabled == 1u);
    }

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
