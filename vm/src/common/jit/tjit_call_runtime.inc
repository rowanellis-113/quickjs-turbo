/* QuickJS-Turbo TJIT Submodule: Direct JS/CFunc/Coro Call Dispatch, Global Cells & Object-Literal Stub */

static inline int tjit_bc_has_backedge(const uint8_t *lbc, uint32_t llen)
{
    if (!lbc || llen == 0)
        return 0;
    for (uint32_t p0 = 0; p0 < llen;) {
        int lop = lbc[p0];
        int lsz = tc_opcode_size(lop);
        if (lsz <= 0 || p0 + (uint32_t)lsz > llen)
            break;
        int32_t ltgt = tc_branch_target(lbc, p0, lop);
        if (ltgt >= 0 && (uint32_t)ltgt < p0)
            return 1;
        p0 += (uint32_t)lsz;
    }
    return 0;
}

/* H5: Unified loop-aware cold-start & large-codebase hotness admission gate:
 * - At h == 3 (!threshold_custom), only early-compile functions containing an actual loop backedge.
 * - When compiled_funcs >= 160 (large AST/schema libraries like graphql, espree, css-tree),
 *   require h >= 40 for loop-free normal functions >= 256B so lukewarm visitors stay in Tier-0. */
static inline int tjit_should_compile_hot(const TJitRuntime *jrt, const JSFunctionBytecode *b,
                                          uint32_t h)
{
    uint32_t blen = (b->byte_code_len > 0) ? (uint32_t)b->byte_code_len : 0u;
    if (unlikely(!b->byte_code_buf || blen == 0))
        return 0;
    if (jrt->threshold_custom)
        return h >= jrt->threshold;
    if (h < jrt->threshold) {
        if (h == 3u && blen <= 24576u && jrt->compiled_funcs < 240u)
            return tjit_bc_has_backedge(b->byte_code_buf, blen);
        if (h == 8u && blen <= 320u && jrt->compiled_funcs < 140u)
            return 1;
        return 0;
    }
    if (b->func_kind == JS_FUNC_NORMAL) {
        if (blen > 16384u && blen <= 65536u && h < 64u)
            return tjit_bc_has_backedge(b->byte_code_buf, blen);
        if (jrt->total_bytes >= (8u << 20)) {
            if (blen > 4096u && !tjit_bc_has_backedge(b->byte_code_buf, blen))
                return 0;
            if (h < 64u)
                return 0;
            if (h < 256u)
                return tjit_bc_has_backedge(b->byte_code_buf, blen);
        } else if (jrt->total_bytes >= (4u << 20)) {
            if (h < 32u)
                return 0;
            if (h < (blen > 4096u ? 256u : 128u))
                return tjit_bc_has_backedge(b->byte_code_buf, blen);
        } else if (jrt->total_bytes >= (2u << 20)) {
            if (h < (blen > 4096u ? 128u : 64u))
                return tjit_bc_has_backedge(b->byte_code_buf, blen);
        } else if (jrt->compiled_funcs >= 160u && blen >= 256u && h < 24u) {
            return tjit_bc_has_backedge(b->byte_code_buf, blen);
        }
    }
    return 1;
}

/* Direct JIT-to-JIT fast call: bypasses JS_CallInternal completely for hot simple JS functions */
static inline int tjit_direct_call_js_nt(JSContext *ctx, JSValueConst func_obj,
                                         JSValueConst this_val, JSValueConst new_target, int argc,
                                         JSValue *call_argv, JSValue *pret, int is_ctor)
{
    if (unlikely(!ctx->rt->tjit_rt || !ctx->rt->tjit_rt->enabled))
        return -1;
    if (unlikely(JS_VALUE_GET_TAG(func_obj) != JS_TAG_OBJECT))
        return -1;
    JSObject *p = JS_VALUE_GET_OBJ(func_obj);
    if (unlikely(p->class_id != JS_CLASS_BYTECODE_FUNCTION))
        return -1;
    JSFunctionBytecode *cb = p->u.func.function_bytecode;
    TJitCode *jc = cb->tjit_code;
    if (unlikely(!jc)) {
        JSRuntime *rt = ctx->rt;
        TJitRuntime *jrt = rt->tjit_rt;
        if (!jrt || !jrt->enabled || cb->tjit_hotness == UINT32_MAX)
            return -1;
        uint32_t ch = cb->tjit_hotness + 1u;
        if (cb->byte_code_buf)
            cb->tjit_hotness = ch;
        if (!tjit_should_compile_hot(jrt, cb, ch))
            return -1;
        jc = tjit_compile_function_ex(cb->realm, cb, p->u.func.var_refs);
        if (!jc) {
            cb->tjit_hotness = UINT32_MAX;
            return -1;
        }
        tjit_bind_code(cb, jc);
    } else if (unlikely(jc->tier2_countdown > 0) && --jc->tier2_countdown == 0) {
        jc = tjit_upgrade_to_tier2(cb->realm, cb, p->u.func.var_refs);
    }
    if (unlikely(jc->disabled || !(jc->flags & TJIT_FLAG_FAST_CALL) ||
                 ((jc->flags & TJIT_FLAG_NEEDS_FULL_STATE) && !(jc->flags & TJIT_FLAG_HAS_LOOP))))
        return -1;
    JSRuntime *rt = ctx->rt;
    const int needs_full = (jc->flags & TJIT_FLAG_NEEDS_FULL_STATE) != 0;
    int vc = cb->var_count;
    int ss = cb->stack_size < 20 ? 20 : cb->stack_size;
    int ac = cb->arg_count;
    int vrc = ((jc->flags & TJIT_FLAG_HAS_FCLOSURE) || needs_full) ? cb->var_ref_count : 0;
    int need_arg_copy =
        (argc < ac) ||
        (ac > 0 && (!(jc->flags & TJIT_FLAG_NO_PUT_ARG) || (needs_full && !cb->is_strict_mode)));
    int alloc_ac = need_arg_copy ? (argc > ac ? argc : ac) : 0;
    size_t fbytes =
        (size_t)(vc + ss + alloc_ac) * sizeof(JSValue) + (size_t)vrc * sizeof(JSVarRef *);
    if (unlikely(js_check_stack_overflow(rt, fbytes + 2048 * TJIT_STACK_MARGIN_SCALE)))
        return -1;
    JSContext *callee_ctx_poll = cb->realm;
    if (unlikely(--callee_ctx_poll->interrupt_counter <= 0)) {
        if (__js_poll_interrupts(callee_ctx_poll)) {
            tjit_capture_backtrace_if_needed(callee_ctx_poll);
            return 1;
        }
    }
    JSValue small_buf[24];
    JSValue *frame_buf = (likely(!need_arg_copy && vrc == 0 && vc + ss <= 24))
                             ? small_buf
                             : (JSValue *)alloca(fbytes ? fbytes : sizeof(JSValue));
    JSValue *arg_buf = call_argv;
    JSValue *var_buf = frame_buf;
    if (unlikely(need_arg_copy)) {
        arg_buf = frame_buf;
        for (int i = 0; i < argc; i++)
            arg_buf[i] = JS_DupValue(ctx, call_argv[i]);
        for (int i = argc; i < alloc_ac; i++)
            arg_buf[i] = JS_UNDEFINED;
        var_buf = frame_buf + alloc_ac;
    }
    JSValue *stack_buf = var_buf + vc;
    if (vc) {
        for (int i = 0; i < vc; i++)
            var_buf[i] = JS_UNDEFINED;
    }
    JSVarRef **frame_vrefs = NULL;
    if (vrc) {
        frame_vrefs = (JSVarRef **)(stack_buf + ss);
        for (int i = 0; i < vrc; i++)
            frame_vrefs[i] = NULL;
    }

    JSContext *callee_ctx = cb->realm;
    JSStackFrame sf;
    sf.prev_frame = rt->current_stack_frame;
    sf.cur_func = func_obj;
    sf.arg_buf = arg_buf;
    sf.var_buf = var_buf;
    sf.var_refs = frame_vrefs;
    sf.cur_pc = cb->byte_code_buf;
    sf.var_ref_count = (uint16_t)vrc;
    sf.arg_count = (uint16_t)(need_arg_copy ? alloc_ac : argc);
    sf.is_strict_mode = cb->is_strict_mode;
    sf.is_constructor = (bool)is_ctor;
    sf.cur_sp = NULL;
    sf.cur_gc_obj = NULL;
    rt->current_stack_frame = &sf;
#ifdef QJS_DEBUGGER
    tjit_dbg_record_elided_argc(rt->tjit_rt, &sf, cb, var_buf, arg_buf, argc);
#endif

    TJitState cst;
    cst.ctx = callee_ctx;
    cst.b = cb;
    cst.sf = &sf;
    cst.var_buf = var_buf;
    cst.arg_buf = arg_buf;
    cst.sp = stack_buf;
    cst.stack_buf = stack_buf;
    cst.cpool = cb->cpool;
    cst.var_refs = p->u.func.var_refs;
    cst.this_obj = this_val;
    cst.argv = (JSValueConst *)call_argv;
    cst.argc = argc;
    cst.func_obj = func_obj;
    cst.new_target = new_target;

    tjit_invoke_entry_caller(rt->tjit_rt, jc->entry, &cst, ctx);

    if (unlikely(cst.exit_kind != TJIT_EXIT_RETURN)) {
        tjit_capture_backtrace_if_needed(callee_ctx);
        /* Unwind operand stack (including IfAbruptCloseIterator) while frame & var_buf are live */
        tjit_unwind_stack_vals(callee_ctx, cst.sp, stack_buf);
    }
    if (unlikely(sf.var_ref_count != 0))
        tjit_close_var_refs_fast(rt, &sf);
    rt->current_stack_frame = sf.prev_frame;
    if (vc) {
        for (int i = 0; i < vc; i++) {
            tjit_dec_or_free_val(callee_ctx, var_buf[i]);
        }
    }
    if (unlikely(need_arg_copy)) {
        for (int i = 0; i < alloc_ac; i++) {
            if (JS_VALUE_HAS_REF_COUNT(arg_buf[i]))
                JS_FreeValue(callee_ctx, arg_buf[i]);
        }
    }
    if (likely(cst.exit_kind == TJIT_EXIT_RETURN)) {
        *pret = cst.result;
        return 0;
    }
    return 1;
}

static inline __attribute__((always_inline)) int
tjit_direct_call_js_ex(JSContext *ctx, JSValueConst func_obj, JSValueConst this_val, int argc,
                       JSValue *call_argv, JSValue *pret, int is_ctor)
{
    return tjit_direct_call_js_nt(ctx, func_obj, this_val, is_ctor ? func_obj : JS_UNDEFINED, argc,
                                  call_argv, pret, is_ctor);
}
static inline __attribute__((always_inline)) int
tjit_direct_call_js(JSContext *ctx, JSValueConst func_obj, JSValueConst this_val, int argc,
                    JSValue *call_argv, JSValue *pret)
{
    return tjit_direct_call_js_nt(ctx, func_obj, this_val, JS_UNDEFINED, argc, call_argv, pret, 0);
}

static inline __attribute__((always_inline)) int tjit_array_species_intact(JSContext *ctx,
                                                                           TJitRuntime *jrt);

/* tjit_alloc_std_fast_array hoisted to tjit_runtime_arena.inc */

static __maybe_unused __attribute__((hot)) int tjit_fast_array_slice(JSContext *ctx,
                                                                     JSValueConst this_val,
                                                                     int argc, JSValue *call_argv,
                                                                     JSValue *pret)
{
    if (unlikely(JS_VALUE_GET_TAG(this_val) != JS_TAG_OBJECT))
        return -1;
    JSObject *arr = JS_VALUE_GET_OBJ(this_val);
    if (unlikely(arr->class_id != JS_CLASS_ARRAY || !arr->fast_array || arr->is_prototype ||
                 arr->is_HTMLDDA || arr->shape != ctx->array_shape ||
                 JS_VALUE_GET_TAG(arr->prop[0].u.value) != JS_TAG_INT ||
                 !tjit_array_species_intact(ctx, ctx->rt->tjit_rt)))
        return -1;
    int32_t len = JS_VALUE_GET_INT(arr->prop[0].u.value);
    if (unlikely(len < 0 || (uint32_t)len != arr->u.array.count))
        return -1;
    int32_t start = 0, end = len;
    if (argc >= 1 && !JS_IsUndefined(call_argv[0])) {
        if (unlikely(JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_INT))
            return -1;
        int32_t s0 = JS_VALUE_GET_INT(call_argv[0]);
        start = (s0 < 0) ? ((len + s0 < 0) ? 0 : (len + s0)) : ((s0 > len) ? len : s0);
    }
    if (argc >= 2 && !JS_IsUndefined(call_argv[1])) {
        if (unlikely(JS_VALUE_GET_TAG(call_argv[1]) != JS_TAG_INT))
            return -1;
        int32_t e0 = JS_VALUE_GET_INT(call_argv[1]);
        end = (e0 < 0) ? ((len + e0 < 0) ? 0 : (len + e0)) : ((e0 > len) ? len : e0);
    }
    int32_t count = (end > start) ? (end - start) : 0;
    JSValue res = tjit_alloc_std_fast_array(ctx, count, count);
    if (unlikely(JS_IsException(res))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    if (count > 0) {
        JSObject *ro = JS_VALUE_GET_OBJ(res);
        JSValue *src = arr->u.array.u.values + start;
        JSValue *dst = ro->u.array.u.values;
        for (int32_t i = 0; i < count; i++)
            dst[i] = JS_DupValue(ctx, src[i]);
        ro->u.array.count = count;
    }
    *pret = res;
    return 0;
}

typedef struct TJitHOFLazyFrame {
    uint64_t vref_pad[8];
    uint8_t sf_buf[sizeof(JSStackFrame)];
    TJitState cst;
    uint64_t pad[3];
    void *caller_st;
    void *caller_pc;
} TJitHOFLazyFrame;
_Static_assert(offsetof(TJitHOFLazyFrame, cst) - offsetof(TJitHOFLazyFrame, sf_buf) ==
                   sizeof(JSStackFrame),
               "hof lazy sf off");
_Static_assert(offsetof(TJitHOFLazyFrame, caller_st) - offsetof(TJitHOFLazyFrame, cst) == 184,
               "hof caller_st off");
_Static_assert(offsetof(TJitHOFLazyFrame, caller_pc) - offsetof(TJitHOFLazyFrame, cst) == 192,
               "hof caller_pc off");

typedef struct TJitFastSortSession {
    JSContext *ctx;
    TJitRuntime *jrt;
    JSValue cb_val;
    JSFunctionBytecode *cb;
    TJitCode *fast_jc;
    JSStackFrame *sort_sf;
    int pass_argc;
    int fast_argc;
    int has_exc;
    int fast_mode;
    int no_ref_locals;
    int vc;
    uint32_t poll_tick;
    JSValue s_fbuf[52];
    JSValue s_argv[4];
    TJitHOFLazyFrame s_lf;
} TJitFastSortSession;

static inline int tjit_fast_sort_cmp(TJitFastSortSession *ss, JSValue a, JSValue b)
{
    if (unlikely(ss->has_exc))
        return 0;
    JSContext *ctx = ss->ctx;
    if (unlikely((++ss->poll_tick & 31u) == 0u)) {
        ctx->interrupt_counter -= 32;
        if (unlikely(ctx->interrupt_counter <= 0 && __js_poll_interrupts(ctx))) {
            ss->has_exc = 1;
            return 0;
        }
    }
    JSValue res = JS_UNDEFINED;
    if (likely(ss->fast_mode)) {
        JSFunctionBytecode *cb = ss->cb;
        TJitCode *jc = cb->tjit_code;
        if (likely(jc == ss->fast_jc && !jc->disabled)) {
            if (unlikely(jc->tier2_countdown > 0) && --jc->tier2_countdown == 0) {
                TJitCode *njc = tjit_upgrade_to_tier2(ctx, cb, ss->s_lf.cst.var_refs);
                if (njc && !njc->disabled &&
                    (njc->flags & (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE |
                                   TJIT_FLAG_HAS_FCLOSURE | TJIT_FLAG_NO_PUT_ARG)) ==
                        (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NO_PUT_ARG)) {
                    jc = njc;
                    ss->fast_jc = njc;
                    ss->no_ref_locals = ((njc->flags & TJIT_FLAG_NO_REF_LOCALS) != 0);
                }
            }
            int vc = ss->vc;
            JSValue *vbuf = ss->s_fbuf;
            JSValue *sbuf = vbuf + vc;
            ss->s_argv[0] = a;
            ss->s_argv[1] = b;
            if (unlikely(ss->s_lf.cst.sf != NULL))
                ss->s_lf.cst.sf->cur_pc = cb->byte_code_buf;
            ss->s_lf.cst.pc = NULL;
            ss->s_lf.cst.sp = sbuf;
            tjit_invoke_entry_caller(ss->jrt, jc->entry, &ss->s_lf.cst, ctx);
            if (unlikely(ss->s_lf.cst.exit_kind != TJIT_EXIT_RETURN)) {
                if (ss->s_lf.cst.sf == NULL)
                    tjit_lazy_init_leaf_sf(&ss->s_lf.cst);
                tjit_capture_backtrace_if_needed(ctx);
                tjit_unwind_stack_vals(ctx, ss->s_lf.cst.sp, sbuf);
                for (int vi = 0; vi < vc; vi++) {
                    tjit_dec_or_free_val(ctx, vbuf[vi]);
                    vbuf[vi] = JS_UNDEFINED;
                }
                ss->has_exc = 1;
                return 0;
            }
            if (vc) {
                if (ss->no_ref_locals) {
                    for (int vi = 0; vi < vc; vi++)
                        vbuf[vi] = JS_UNDEFINED;
                } else {
                    for (int vi = 0; vi < vc; vi++) {
                        tjit_dec_or_free_val(ctx, vbuf[vi]);
                        vbuf[vi] = JS_UNDEFINED;
                    }
                }
            }
            res = ss->s_lf.cst.result;
            goto have_cmp_res;
        }
        if (ss->s_lf.cst.sf != NULL) {
            ctx->rt->current_stack_frame = ss->sort_sf;
            ss->s_lf.cst.sf = NULL;
        }
        ss->fast_mode = 0;
    }
    {
        JSValue tmp_argv[2];
        tmp_argv[0] = JS_DupValue(ctx, a);
        tmp_argv[1] = JS_DupValue(ctx, b);
        int drc = tjit_direct_call_js(ctx, ss->cb_val, JS_UNDEFINED, ss->pass_argc, tmp_argv, &res);
        if (unlikely(drc < 0)) {
            res = JS_Call(ctx, ss->cb_val, JS_UNDEFINED, 2, (JSValueConst *)tmp_argv);
            drc = JS_IsException(res) ? 1 : 0;
        }
        tjit_dec_or_free_val(ctx, tmp_argv[0]);
        tjit_dec_or_free_val(ctx, tmp_argv[1]);
        if (unlikely(drc != 0)) {
            ss->has_exc = 1;
            return 0;
        }
    }
have_cmp_res:;
    int rtag = JS_VALUE_GET_TAG(res);
    if (likely(rtag == JS_TAG_INT)) {
        int32_t iv = JS_VALUE_GET_INT(res);
        return (iv > 0) - (iv < 0);
    }
    if (likely(JS_TAG_IS_FLOAT64(rtag))) {
        double dv = JS_VALUE_GET_FLOAT64(res);
        return (dv > 0.0) - (dv < 0.0);
    }
    if (unlikely(ss->s_lf.cst.sf != NULL)) {
        ctx->rt->current_stack_frame = ss->sort_sf;
        ss->s_lf.cst.sf = NULL;
    }
    double dv = 0.0;
    if (unlikely(JS_ToFloat64Free(ctx, &dv, res) < 0)) {
        ss->has_exc = 1;
        return 0;
    }
    return (dv > 0.0) - (dv < 0.0);
}

static __maybe_unused __attribute__((hot)) int tjit_fast_array_sort(JSContext *ctx, JSObject *fn,
                                                                    JSValueConst tval, int argc,
                                                                    JSValue *call_argv,
                                                                    JSValue *pret)
{
    if (unlikely(argc < 1 || JS_IsUndefined(call_argv[0]) ||
                 JS_VALUE_GET_TAG(tval) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_OBJECT))
        return -1;
    JSObject *arr = JS_VALUE_GET_OBJ(tval);
    JSObject *cb_obj = JS_VALUE_GET_OBJ(call_argv[0]);
    if (unlikely(arr->class_id != JS_CLASS_ARRAY || !arr->fast_array || arr->is_prototype ||
                 arr->is_HTMLDDA || arr->shape != ctx->array_shape ||
                 JS_VALUE_GET_TAG(arr->prop[0].u.value) != JS_TAG_INT ||
                 cb_obj->class_id != JS_CLASS_BYTECODE_FUNCTION))
        return -1;
    int32_t len = JS_VALUE_GET_INT(arr->prop[0].u.value);
    if (unlikely(len < 0 || len > 65536 || (uint32_t)len != arr->u.array.count))
        return -1;
    JSFunctionBytecode *cb = cb_obj->u.func.function_bytecode;
    JSRuntime *rt = ctx->rt;
    if (unlikely(!rt->tjit_rt || !rt->tjit_rt->enabled))
        return -1;
    if (unlikely(!cb || cb->func_kind != JS_FUNC_NORMAL || cb->realm != ctx ||
                 js_check_stack_overflow(rt, 8192)))
        return -1;
    if (len <= 1) {
        *pret = JS_DupValue(ctx, tval);
        return 0;
    }
    if (unlikely(!cb->tjit_code)) {
        TJitRuntime *jrt_s = rt->tjit_rt;
        if (!jrt_s || !jrt_s->enabled || cb->tjit_hotness == UINT32_MAX ||
            cb->tjit_hotness + (uint32_t)len * 2u < jrt_s->threshold)
            return -1;
    }

    JSValue stack_items[512];
    JSValue *alloc_buf = NULL;
    if (len > 256) {
        alloc_buf = (JSValue *)js_malloc(ctx, sizeof(JSValue) * (size_t)len * 2u);
        if (unlikely(!alloc_buf)) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
    }
    JSValue *items = alloc_buf ? alloc_buf : stack_items;
    JSValue *scratch = items + len;
    int32_t pos = 0, undef_cnt = 0;
    JSValue *orig_vals = arr->u.array.u.values;
    for (int32_t i = 0; i < len; i++) {
        JSValue v = orig_vals[i];
        if (unlikely(JS_IsUndefined(v)))
            undef_cnt++;
        else
            items[pos++] = JS_DupValue(ctx, v);
    }

    if (pos >= 2) {
        JSStackFrame sort_sf;
        memset(&sort_sf, 0, sizeof(sort_sf));
        sort_sf.prev_frame = rt->current_stack_frame;
        sort_sf.cur_func = JS_MKPTR(JS_TAG_OBJECT, fn);
        sort_sf.arg_buf = call_argv;
        sort_sf.arg_count = (uint16_t)argc;
        rt->current_stack_frame = &sort_sf;

        TJitCode *s_jc = cb->tjit_code;
        if (!s_jc && rt->tjit_rt && rt->tjit_rt->enabled && cb->tjit_hotness != UINT32_MAX) {
            s_jc = tjit_compile_function_ex(ctx, cb, cb_obj->u.func.var_refs);
            if (s_jc)
                tjit_bind_code(cb, s_jc);
            else
                cb->tjit_hotness = UINT32_MAX;
        }
        if (s_jc && !s_jc->disabled && s_jc->tier2_countdown > 0 &&
            (uint32_t)pos * 2u >= s_jc->tier2_countdown) {
            s_jc->tier2_countdown = 0;
            s_jc = tjit_upgrade_to_tier2(ctx, cb, cb_obj->u.func.var_refs);
        }
        JSObject *exec_fo = cb_obj;
        JSFunctionBytecode *exec_cb = cb;
        TJitCode *exec_jc = s_jc;
        JSValue extra_args[2] = {JS_UNDEFINED, JS_UNDEFINED};
        int exec_argc = 2;
        int s_vc = exec_cb->var_count;
        int s_ss = exec_cb->stack_size < 20 ? 20 : exec_cb->stack_size;
        TJitFastSortSession ss;
        ss.ctx = ctx;
        ss.jrt = rt->tjit_rt;
        ss.cb_val = call_argv[0];
        ss.cb = exec_cb;
        ss.fast_jc = exec_jc;
        ss.sort_sf = &sort_sf;
        ss.pass_argc = 2;
        ss.fast_argc = exec_argc;
        ss.has_exc = 0;
        ss.vc = s_vc;
        ss.poll_tick = 0;
        ss.s_lf.cst.sf = NULL;
        ss.fast_mode = (exec_jc && !exec_jc->disabled && exec_cb->arg_count <= exec_argc &&
                        s_vc + s_ss <= 48 &&
                        (exec_jc->flags & (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE |
                                           TJIT_FLAG_HAS_FCLOSURE | TJIT_FLAG_NO_PUT_ARG)) ==
                            (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NO_PUT_ARG));
        ss.no_ref_locals = ss.fast_mode ? ((exec_jc->flags & TJIT_FLAG_NO_REF_LOCALS) != 0) : 0;
        if (likely(ss.fast_mode)) {
            if (exec_fo != cb_obj)
                JS_REF_COUNT(exec_fo)++;
            ss.s_argv[2] = (exec_argc >= 3) ? JS_DupValue(ctx, extra_args[0]) : JS_UNDEFINED;
            ss.s_argv[3] = (exec_argc >= 4) ? JS_DupValue(ctx, extra_args[1]) : JS_UNDEFINED;
            ss.s_lf.caller_st = NULL;
            ss.s_lf.caller_pc = NULL;
            ss.s_lf.cst.ctx = ctx;
            ss.s_lf.cst.b = exec_cb;
            ss.s_lf.cst.var_buf = ss.s_fbuf;
            ss.s_lf.cst.arg_buf = ss.s_argv;
            ss.s_lf.cst.stack_buf = ss.s_fbuf + s_vc;
            ss.s_lf.cst.cpool = exec_cb->cpool;
            ss.s_lf.cst.var_refs = exec_fo->u.func.var_refs;
            ss.s_lf.cst.this_obj = JS_UNDEFINED;
            ss.s_lf.cst.argv = (JSValueConst *)ss.s_argv;
            ss.s_lf.cst.argc = exec_argc;
            ss.s_lf.cst.func_obj = JS_MKPTR(JS_TAG_OBJECT, exec_fo);
            ss.s_lf.cst.new_target = JS_UNDEFINED;
            for (int vi = 0; vi < s_vc; vi++)
                ss.s_fbuf[vi] = JS_UNDEFINED;
        }

        /* Step 1: Binary insertion sort on runs of up to 16 elements */
        const int32_t RUN = 16;
        for (int32_t base = 0; base < pos; base += RUN) {
            int32_t hi = (base + RUN < pos) ? (base + RUN) : pos;
            for (int32_t i = base + 1; i < hi; i++) {
                JSValue key = items[i];
                if (tjit_fast_sort_cmp(&ss, items[i - 1], key) <= 0) {
                    if (unlikely(ss.has_exc))
                        goto sort_cleanup_exc;
                    continue;
                }
                if (unlikely(ss.has_exc))
                    goto sort_cleanup_exc;
                int32_t lo_b = base, hi_b = i - 1;
                while (lo_b < hi_b) {
                    int32_t mid = (lo_b + hi_b) >> 1;
                    int c = tjit_fast_sort_cmp(&ss, items[mid], key);
                    if (unlikely(ss.has_exc))
                        goto sort_cleanup_exc;
                    if (c <= 0)
                        lo_b = mid + 1;
                    else
                        hi_b = mid;
                }
                for (int32_t j = i; j > lo_b; j--)
                    items[j] = items[j - 1];
                items[lo_b] = key;
            }
        }

        /* Step 2: Bottom-up stable merge passes with O(1) presorted-run bypass */
        JSValue *src = items, *dst = scratch;
        for (int32_t width = RUN; width < pos; width <<= 1) {
            for (int32_t i = 0; i < pos; i += (width << 1)) {
                int32_t mid = i + width;
                int32_t end = i + (width << 1);
                if (mid >= pos) {
                    for (int32_t k = i; k < pos; k++)
                        dst[k] = src[k];
                    break;
                }
                if (end > pos)
                    end = pos;
                int c_pre = tjit_fast_sort_cmp(&ss, src[mid - 1], src[mid]);
                if (unlikely(ss.has_exc))
                    goto sort_cleanup_exc;
                if (c_pre <= 0) {
                    for (int32_t k = i; k < end; k++)
                        dst[k] = src[k];
                    continue;
                }
                int32_t l = i, r = mid, out = i;
                while (l < mid && r < end) {
                    int c = tjit_fast_sort_cmp(&ss, src[l], src[r]);
                    if (unlikely(ss.has_exc))
                        goto sort_cleanup_exc;
                    if (c <= 0)
                        dst[out++] = src[l++];
                    else
                        dst[out++] = src[r++];
                }
                while (l < mid)
                    dst[out++] = src[l++];
                while (r < end)
                    dst[out++] = src[r++];
            }
            JSValue *tmp_p = src;
            src = dst;
            dst = tmp_p;
        }
        if (src != items) {
            for (int32_t i = 0; i < pos; i++)
                items[i] = src[i];
        }
        if (exec_fo != cb_obj) {
            if (exec_argc >= 3)
                tjit_dec_or_free_val(ctx, ss.s_argv[2]);
            if (exec_argc >= 4)
                tjit_dec_or_free_val(ctx, ss.s_argv[3]);
            tjit_dec_or_free_val(ctx, JS_MKPTR(JS_TAG_OBJECT, exec_fo));
        }
        rt->current_stack_frame = sort_sf.prev_frame;
        goto sort_writeback;

    sort_cleanup_exc:
        if (exec_fo != cb_obj) {
            if (exec_argc >= 3)
                tjit_dec_or_free_val(ctx, ss.s_argv[2]);
            if (exec_argc >= 4)
                tjit_dec_or_free_val(ctx, ss.s_argv[3]);
            tjit_dec_or_free_val(ctx, JS_MKPTR(JS_TAG_OBJECT, exec_fo));
        }
        rt->current_stack_frame = sort_sf.prev_frame;
        for (int32_t i = 0; i < pos; i++)
            JS_FreeValue(ctx, items[i]);
        if (alloc_buf)
            js_free(ctx, alloc_buf);
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }

sort_writeback:
    if (likely(arr->fast_array && arr->u.array.count == (uint32_t)len &&
               arr->shape == ctx->array_shape &&
               (get_shape_prop(arr->shape)[0].flags & JS_PROP_WRITABLE))) {
        JSValue *vals = arr->u.array.u.values;
        for (int32_t i = 0; i < len; i++)
            tjit_dec_or_free_val(ctx, vals[i]);
        for (int32_t i = 0; i < pos; i++)
            vals[i] = items[i];
        for (int32_t i = pos; i < len; i++)
            vals[i] = JS_UNDEFINED;
        if (alloc_buf)
            js_free(ctx, alloc_buf);
        *pret = JS_DupValue(ctx, tval);
        return 0;
    }
    int32_t n = 0;
    while (n < pos) {
        if (unlikely(JS_SetPropertyInt64(ctx, tval, n, items[n]) < 0)) {
            for (int32_t k = n + 1; k < pos; k++)
                JS_FreeValue(ctx, items[k]);
            if (alloc_buf)
                js_free(ctx, alloc_buf);
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        n++;
    }
    if (alloc_buf)
        js_free(ctx, alloc_buf);
    for (int32_t i = n; undef_cnt-- > 0; i++) {
        if (unlikely(JS_SetPropertyInt64(ctx, tval, i, JS_UNDEFINED) < 0)) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
    }
    *pret = JS_DupValue(ctx, tval);
    return 0;
}

static inline void tjit_hof_ensure_c_sf(JSRuntime *rt, TJitLazyHOFFrameCtx *hof)
{
    if (!hof->linked) {
        if (hof->caller_st) {
            if (hof->caller_st->sf == NULL)
                tjit_lazy_init_leaf_sf(hof->caller_st);
            if (hof->caller_st->pc)
                hof->caller_st->sf->cur_pc = hof->caller_st->pc;
        }
        memset(&hof->c_sf, 0, sizeof(hof->c_sf));
        hof->c_sf.prev_frame = rt->current_stack_frame;
        hof->c_sf.cur_func = hof->cur_func;
        hof->c_sf.arg_buf = hof->arg_buf;
        hof->c_sf.arg_count = hof->arg_count;
        rt->current_stack_frame = &hof->c_sf;
        hof->linked = 1;
    } else {
        rt->current_stack_frame = &hof->c_sf;
    }
}

/* AE3: Detect bytecode-exact `fn => fn()`, `fn => fn(v0)`, `fn => fn(v0, v1)` listener forwarders (mitt!) */
static inline int tjit_match_void_listener_forwarder(const JSFunctionBytecode *cb)
{
    if (cb->var_count != 0 || cb->arg_count != 1 || cb->var_ref_count != 0 ||
        cb->func_kind != JS_FUNC_NORMAL || cb->has_simple_parameter_list == 0 ||
        cb->byte_code_len < 4 || cb->byte_code_len > 14)
        return -1;
    const uint8_t *bc = cb->byte_code_buf;
    int blen = cb->byte_code_len;
    if (bc[0] != OP_get_arg0)
        return -1;
    int p = 1;
    int nargs = 0;
    while (nargs < 2 && p < blen) {
        uint8_t op = bc[p];
        if (op == (uint8_t)(OP_get_var_ref0 + nargs)) {
            if (nargs >= cb->closure_var_count)
                return -1;
            p += 1;
            nargs++;
        } else if ((op == OP_get_var_ref || op == OP_get_var_ref_check) && p + 3 <= blen &&
                   get_u16(bc + p + 1) == (uint32_t)nargs) {
            if (nargs >= cb->closure_var_count)
                return -1;
            p += 3;
            nargs++;
        } else {
            break;
        }
    }
    if (p + 2 > blen)
        return -1;
    uint8_t cop = bc[p];
    if ((cop != OP_call && cop != OP_tail_call &&
         !(nargs <= 3 && cop == (uint8_t)(OP_call0 + nargs))))
        return -1;
    if (cop == OP_call || cop == OP_tail_call) {
        if (get_u16(bc + p + 1) != (uint32_t)nargs)
            return -1;
        p += 3;
    } else {
        p += 1;
    }
    if (cop == OP_tail_call) {
        if (p + 1 == blen && (bc[p] == OP_return || bc[p] == OP_return_undef))
            return nargs;
        return -1;
    }
    if (p + 1 == blen && (bc[p] == OP_return || bc[p] == OP_return_undef))
        return nargs;
    if (p + 2 == blen && bc[p] == OP_drop && bc[p + 1] == OP_return_undef)
        return nargs;
    return -1;
}

static int tjit_fast_array_hof_ex(JSContext *ctx, TJitState *caller_st, JSObject *fn,
                                  JSValueConst tval, int argc, JSValue *call_argv, int is_reduce,
                                  int void_hint, JSValue *pret)
{
    int mg = fn->u.cfunc.magic;
    if (fn->u.cfunc.c_function.generic_magic == TJIT_CFUNC_ARRAY_FIND) {
        if ((unsigned)mg > 1u)
            return -1;
        mg += 5;
    }
    if (unlikely(argc < 1 || (mg & 8) != 0 || JS_VALUE_GET_TAG(tval) != JS_TAG_OBJECT ||
                 JS_VALUE_GET_TAG(call_argv[0]) != JS_TAG_OBJECT))
        return -1;
    JSObject *arr = JS_VALUE_GET_OBJ(tval);
    JSObject *cb_obj = JS_VALUE_GET_OBJ(call_argv[0]);
    JSRuntime *rt = ctx->rt;
    if (unlikely(!rt->tjit_rt || !rt->tjit_rt->enabled))
        return -1;
    const int is_frozen_dense = 0;
    int32_t len = 0;
    if (unlikely(arr->class_id != JS_CLASS_ARRAY || !arr->fast_array || arr->is_prototype ||
                 arr->is_HTMLDDA || !arr->prop ||
                 JS_VALUE_GET_TAG(arr->prop[0].u.value) != JS_TAG_INT))
        return -1;
    len = JS_VALUE_GET_INT(arr->prop[0].u.value);
    if (unlikely(len < 0 || (uint32_t)len != arr->u.array.count))
        return -1;
    if (unlikely(arr->shape != ctx->array_shape &&
                 !(arr->shape && arr->shape->prop_count >= 1 &&
                   get_shape_prop(arr->shape)[0].atom == JS_ATOM_length &&
                   !(get_shape_prop(arr->shape)[0].flags & JS_PROP_TMASK))))
        return -1;
    int is_std_arr = (arr->shape == ctx->array_shape);
    if (len == 0 && !is_reduce && likely(tjit_is_callable_obj(ctx, cb_obj))) {
        /* Z1d: Zero-frame O(1) early exit for empty dense arrays */
        if (mg == 2 || mg == 5 ||
            (mg == 3 && void_hint && is_std_arr && ctx->std_array_prototype &&
             tjit_array_species_intact(ctx, rt->tjit_rt))) {
            *pret = JS_UNDEFINED;
            return 0;
        }
        if (mg == 0) {
            *pret = JS_TRUE;
            return 0;
        }
        if (mg == 1) {
            *pret = JS_FALSE;
            return 0;
        }
        if (mg == 6) {
            *pret = js_int32(-1);
            return 0;
        }
        if ((mg == 3 || mg == 4) && is_std_arr && ctx->std_array_prototype &&
            tjit_array_species_intact(ctx, rt->tjit_rt)) {
            JSValue ea = tjit_alloc_std_fast_array(ctx, 0, 0);
            if (unlikely(JS_IsException(ea)))
                return 1;
            *pret = ea;
            return 0;
        }
    }
    if (unlikely(cb_obj->class_id != JS_CLASS_BYTECODE_FUNCTION))
        return -1;
    JSFunctionBytecode *cb = cb_obj->u.func.function_bytecode;
    uint8_t sp_probe;
    if (unlikely(!cb || cb->func_kind != JS_FUNC_NORMAL || cb->realm != ctx ||
                 (uintptr_t)&sp_probe < rt->stack_limit + (size_t)(4096 * TJIT_STACK_MARGIN_SCALE)))
        return -1;

    JSValueConst this_arg = (!is_reduce && argc >= 2) ? call_argv[1] : JS_UNDEFINED;
    TJitLazyHOFFrameCtx hof_ctx;
    hof_ctx.caller_st = caller_st;
    hof_ctx.cur_func = JS_MKPTR(JS_TAG_OBJECT, fn);
    hof_ctx.arg_buf = call_argv;
    hof_ctx.arg_count = (uint16_t)argc;
    hof_ctx.linked = 0;

    /* AE3 + AI3: Memoized O(1) direct listener-forwarder unwrapping */
    if (!is_reduce && len > 0 && JS_IsUndefined(this_arg) &&
        (mg == 2 || (mg == 3 && void_hint && is_std_arr && ctx->std_array_prototype &&
                     tjit_array_species_intact(ctx, rt->tjit_rt)))) {
        TJitRuntime *jrt_m = rt->tjit_rt;
        int fwd_n;
        if (likely(jrt_m && jrt_m->last_void_fwd_cb == (void *)cb)) {
            fwd_n = (int)jrt_m->last_void_fwd_n;
        } else {
            fwd_n = tjit_match_void_listener_forwarder(cb);
            if (jrt_m) {
                jrt_m->last_void_fwd_cb = (void *)cb;
                jrt_m->last_void_fwd_n = (int8_t)fwd_n;
            }
        }
        if (fwd_n >= 0) {
            JSVarRef **fvrs = cb_obj->u.func.var_refs;
            int vrs_ok = 1;
            for (int fi = 0; fi < fwd_n; fi++) {
                if (unlikely(!fvrs || !fvrs[fi] || !fvrs[fi]->pvalue ||
                             JS_VALUE_GET_TAG(*fvrs[fi]->pvalue) == JS_TAG_UNINITIALIZED)) {
                    vrs_ok = 0;
                    break;
                }
            }
            if (likely(vrs_ok)) {
                JSValue f_fbuf[52];
                JSValue f_argv[4];
                TJitHOFLazyFrame f_lf;
                f_lf.caller_st = (void *)((uintptr_t)&hof_ctx | 1u);
                f_lf.caller_pc = NULL;
                f_lf.cst.ctx = ctx;
                f_lf.cst.sf = NULL;
                f_lf.cst.this_obj = JS_UNDEFINED;
                f_lf.cst.new_target = JS_UNDEFINED;
                int arr_unshared = (JS_REF_COUNT(arr) == 1);
                int32_t fk = 0;
                for (; fk < len; fk++) {
                    if (unlikely(!arr->fast_array || (uint32_t)fk >= arr->u.array.count))
                        break;
                    JSValue fn_el = arr->u.array.u.values[fk];
                    if (unlikely(JS_VALUE_GET_TAG(fn_el) != JS_TAG_OBJECT))
                        break;
                    JSObject *fo = JS_VALUE_GET_OBJ(fn_el);
                    if (unlikely(fo->class_id != JS_CLASS_BYTECODE_FUNCTION))
                        break;
                    JSFunctionBytecode *fb = fo->u.func.function_bytecode;
                    if (unlikely(!fb || fb->func_kind != JS_FUNC_NORMAL || fb->realm != ctx))
                        break;
                    TJitCode *fjc = fb->tjit_code;
                    if (unlikely(!fjc)) {
                        TJitRuntime *jrt_f = rt->tjit_rt;
                        if (jrt_f && jrt_f->enabled && fb->tjit_hotness != UINT32_MAX) {
                            uint32_t fh = ++fb->tjit_hotness;
                            if (tjit_should_compile_hot(jrt_f, fb, fh)) {
                                fjc = tjit_compile_function_ex(ctx, fb, fo->u.func.var_refs);
                                if (fjc)
                                    tjit_bind_code(fb, fjc);
                                else
                                    fb->tjit_hotness = UINT32_MAX;
                            }
                        }
                        if (!fjc)
                            break;
                    }
                    if (unlikely(fjc->tier2_countdown > 0) && --fjc->tier2_countdown == 0)
                        fjc = tjit_upgrade_to_tier2(ctx, fb, fo->u.func.var_refs);
                    int fvc = fb->var_count;
                    int fac = fb->arg_count;
                    int fss = fb->stack_size < 20 ? 20 : fb->stack_size;
                    if (unlikely(!fjc || fjc->disabled ||
                                 (fjc->flags & (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE |
                                                TJIT_FLAG_HAS_FCLOSURE)) != TJIT_FLAG_FAST_CALL ||
                                 (fjc->flags & (TJIT_FLAG_BORROW_ARGS | TJIT_FLAG_NO_PUT_ARG)) ==
                                     0 ||
                                 fac > 4 || fvc + fss > 48))
                        break;
                    if (unlikely(--ctx->interrupt_counter <= 0 && __js_poll_interrupts(ctx))) {
                        tjit_hof_ensure_c_sf(rt, &hof_ctx);
                        tjit_capture_backtrace_if_needed(ctx);
                        rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                        return 1;
                    }
                    if (!arr_unshared)
                        JS_REF_COUNT(fo)++;
                    for (int fi = 0; fi < fwd_n; fi++)
                        f_argv[fi] = JS_DupValue(ctx, *fvrs[fi]->pvalue);
                    for (int fi = fwd_n; fi < fac; fi++)
                        f_argv[fi] = JS_UNDEFINED;
                    JSValue *f_vbuf = f_fbuf;
                    JSValue *f_sbuf = f_vbuf + fvc;
                    for (int vi = 0; vi < fvc; vi++)
                        f_vbuf[vi] = JS_UNDEFINED;
                    f_lf.cst.b = fb;
                    f_lf.cst.var_buf = f_vbuf;
                    f_lf.cst.arg_buf = f_argv;
                    f_lf.cst.sp = f_sbuf;
                    f_lf.cst.pc = NULL;
                    f_lf.cst.stack_buf = f_sbuf;
                    f_lf.cst.cpool = fb->cpool;
                    f_lf.cst.var_refs = fo->u.func.var_refs;
                    f_lf.cst.argv = (JSValueConst *)f_argv;
                    f_lf.cst.argc = fwd_n;
                    f_lf.cst.func_obj = fn_el;
                    if (unlikely(f_lf.cst.sf != NULL)) {
                        JSStackFrame *lsf = f_lf.cst.sf;
                        lsf->cur_func = fn_el;
                        lsf->arg_buf = f_argv;
                        lsf->var_buf = f_vbuf;
                        lsf->cur_pc = fb->byte_code_buf;
                        lsf->arg_count = (uint16_t)(fac > fwd_n ? fac : fwd_n);
                        lsf->is_strict_mode = fb->is_strict_mode;
                    }
                    tjit_invoke_entry_caller(rt->tjit_rt, fjc->entry, &f_lf.cst, ctx);
                    if (unlikely(f_lf.cst.exit_kind != TJIT_EXIT_RETURN)) {
                        if (f_lf.cst.sf == NULL)
                            tjit_lazy_init_leaf_sf(&f_lf.cst);
                        tjit_capture_backtrace_if_needed(ctx);
                        tjit_unwind_stack_vals(ctx, f_lf.cst.sp, f_sbuf);
                        if (hof_ctx.linked)
                            rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                        for (int vi = 0; vi < fvc; vi++)
                            tjit_dec_or_free_val(ctx, f_vbuf[vi]);
                        for (int fi = 0; fi < fwd_n; fi++)
                            tjit_dec_or_free_val(ctx, f_argv[fi]);
                        if (!arr_unshared)
                            tjit_dec_or_free_val(ctx, fn_el);
                        return 1;
                    }
                    if (fvc && !(fjc->flags & TJIT_FLAG_NO_REF_LOCALS)) {
                        for (int vi = 0; vi < fvc; vi++)
                            tjit_dec_or_free_val(ctx, f_vbuf[vi]);
                    }
                    for (int fi = 0; fi < fwd_n; fi++)
                        tjit_dec_or_free_val(ctx, f_argv[fi]);
                    if (!arr_unshared)
                        tjit_dec_or_free_val(ctx, fn_el);
                    tjit_dec_or_free_val(ctx, f_lf.cst.result);
                }
                if (likely(fk == len)) {
                    if (unlikely(hof_ctx.linked))
                        rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                    *pret = JS_UNDEFINED;
                    return 0;
                }
                if (unlikely(f_lf.cst.sf != NULL))
                    rt->current_stack_frame = &hof_ctx.c_sf;
                /* Resume remaining elements [fk..len-1] cleanly through standard loop! */
                JSValue cb_val_rem = call_argv[0];
                tjit_hof_ensure_c_sf(rt, &hof_ctx);
                for (; fk < len; fk++) {
                    if (unlikely(--ctx->interrupt_counter <= 0 && __js_poll_interrupts(ctx))) {
                        rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                        tjit_capture_backtrace_if_needed(ctx);
                        return 1;
                    }
                    JSValue ev = JS_UNDEFINED;
                    int present = 0;
                    if (likely(arr->fast_array && (uint32_t)fk < arr->u.array.count)) {
                        ev = JS_DupValue(ctx, arr->u.array.u.values[fk]);
                        present = 1;
                    } else {
                        present = JS_TryGetPropertyInt64(ctx, tval, fk, &ev);
                        if (unlikely(present < 0)) {
                            rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                            tjit_capture_backtrace_if_needed(ctx);
                            return 1;
                        }
                    }
                    if (!present)
                        continue;
                    JSValue tmp_argv[3] = {ev, js_int32(fk), JS_DupValue(ctx, tval)};
                    JSValue el_res =
                        JS_Call(ctx, cb_val_rem, JS_UNDEFINED, 3, (JSValueConst *)tmp_argv);
                    tjit_dec_or_free_val(ctx, tmp_argv[0]);
                    tjit_dec_or_free_val(ctx, tmp_argv[2]);
                    if (unlikely(JS_IsException(el_res))) {
                        rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                        tjit_capture_backtrace_if_needed(ctx);
                        return 1;
                    }
                    tjit_dec_or_free_val(ctx, el_res);
                }
                rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                *pret = JS_UNDEFINED;
                return 0;
            }
        }
    }

    if (unlikely(!cb->tjit_code)) {
        TJitRuntime *jrt_h = rt->tjit_rt;
        if (!jrt_h || !jrt_h->enabled || cb->tjit_hotness == UINT32_MAX ||
            cb->tjit_hotness + (uint32_t)len < jrt_h->threshold)
            return -1;
    }

    JSValue cb_val = call_argv[0];
    TJitCode *jc = cb->tjit_code;
    if (unlikely(!jc)) {
        TJitRuntime *jrt_c = rt->tjit_rt;
        if (jrt_c && jrt_c->enabled && cb->tjit_hotness != UINT32_MAX) {
            uint32_t ch = cb->tjit_hotness + 1u;
            if (tjit_should_compile_hot(jrt_c, cb, ch) ||
                (cb->byte_code_buf && cb->tjit_hotness + (uint32_t)len >= jrt_c->threshold)) {
                cb->tjit_hotness = (ch >= jrt_c->threshold) ? ch : jrt_c->threshold;
                jc = tjit_compile_function_ex(ctx, cb, cb_obj->u.func.var_refs);
                if (jc)
                    tjit_bind_code(cb, jc);
                else
                    cb->tjit_hotness = UINT32_MAX;
            }
        }
    }
    if (jc && unlikely(jc->tier2_countdown > 0) && (uint32_t)len >= jc->tier2_countdown) {
        jc->tier2_countdown = 0;
        jc = tjit_upgrade_to_tier2(ctx, cb, cb_obj->u.func.var_refs);
    }

    if (is_reduce) {
        int32_t k = 0;
        JSValue acc = JS_UNDEFINED;
        if (argc >= 2) {
            acc = JS_DupValue(ctx, call_argv[1]);
        } else {
            if (unlikely(len == 0))
                return -1;
            int32_t k0 = mg ? (len - 1) : 0;
            acc = JS_DupValue(ctx, is_frozen_dense ? arr->prop[1 + k0].u.value
                                                   : arr->u.array.u.values[k0]);
            k = 1;
        }

        int vc_r = cb->var_count;
        int ss_r = cb->stack_size < 20 ? 20 : cb->stack_size;
        int ac_r = cb->arg_count;
        int can_hoist_r = (jc && !jc->disabled &&
                           (jc->flags & (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE |
                                         TJIT_FLAG_HAS_FCLOSURE)) == TJIT_FLAG_FAST_CALL &&
                           (jc->flags & (TJIT_FLAG_BORROW_ARGS | TJIT_FLAG_NO_PUT_ARG)) != 0 &&
                           ac_r <= 4 && vc_r + ss_r <= 48);
        if (likely(can_hoist_r && k < len)) {
            JSValue r_fbuf[48];
            JSValue *r_vbuf = r_fbuf;
            JSValue *r_sbuf = r_vbuf + vc_r;
            JSValue r_argv[4];
            int omit_arr_r = (ac_r <= 3 && (jc->flags & TJIT_FLAG_BORROW_ARGS) != 0);
            int pass_argc_r = omit_arr_r ? 3 : 4;
            int borrow_el_r =
                (omit_arr_r && JS_REF_COUNT(arr) == 1 && (jc->flags & TJIT_FLAG_BORROW_ARGS) != 0);
            r_argv[3] = JS_UNDEFINED;

            TJitHOFLazyFrame r_lf;
            r_lf.caller_st = (void *)((uintptr_t)&hof_ctx | 1u);
            r_lf.caller_pc = NULL;
            r_lf.cst.ctx = ctx;
            r_lf.cst.b = cb;
            r_lf.cst.sf = NULL;
            r_lf.cst.var_buf = r_vbuf;
            r_lf.cst.arg_buf = r_argv;
            r_lf.cst.stack_buf = r_sbuf;
            r_lf.cst.cpool = cb->cpool;
            r_lf.cst.var_refs = cb_obj->u.func.var_refs;
            r_lf.cst.this_obj = JS_UNDEFINED;
            r_lf.cst.argv = (JSValueConst *)r_argv;
            r_lf.cst.argc = pass_argc_r;
            r_lf.cst.func_obj = cb_val;
            r_lf.cst.new_target = JS_UNDEFINED;

            for (; k < len; k++) {
                jc = cb->tjit_code;
                if (unlikely(!jc || jc->disabled ||
                             (jc->flags & (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE |
                                           TJIT_FLAG_HAS_FCLOSURE)) != TJIT_FLAG_FAST_CALL))
                    break;
                if (unlikely(jc->tier2_countdown > 0) && --jc->tier2_countdown == 0) {
                    jc = tjit_upgrade_to_tier2(ctx, cb, cb_obj->u.func.var_refs);
                    if (unlikely(!jc || jc->disabled ||
                                 !(jc->flags & (TJIT_FLAG_BORROW_ARGS | TJIT_FLAG_NO_PUT_ARG))))
                        break;
                    borrow_el_r = (omit_arr_r && JS_REF_COUNT(arr) == 1 &&
                                   (jc->flags & TJIT_FLAG_BORROW_ARGS) != 0);
                }
                if (unlikely(--ctx->interrupt_counter <= 0)) {
                    if (__js_poll_interrupts(ctx))
                        goto red_fail;
                }
                int32_t k1 = mg ? (len - 1 - k) : k;
                JSValue ev = JS_UNDEFINED;
                int present = 0;
                int ev_owned = 1;
                if (likely((arr->fast_array && (uint32_t)k1 < arr->u.array.count) ||
                           is_frozen_dense)) {
                    ev = is_frozen_dense ? arr->prop[1 + k1].u.value : arr->u.array.u.values[k1];
                    if (borrow_el_r ||
                        (is_frozen_dense && omit_arr_r && (jc->flags & TJIT_FLAG_BORROW_ARGS) != 0))
                        ev_owned = 0;
                    else
                        ev = JS_DupValue(ctx, ev);
                    present = 1;
                } else {
                    tjit_hof_ensure_c_sf(rt, &hof_ctx);
                    present = JS_TryGetPropertyInt64(ctx, tval, k1, &ev);
                    if (r_lf.cst.sf != NULL)
                        rt->current_stack_frame = r_lf.cst.sf;
                    if (unlikely(present < 0))
                        goto red_fail;
                }
                if (!present)
                    continue;
                r_argv[0] = acc;
                r_argv[1] = ev;
                r_argv[2] = js_int32(k1);
                if (!omit_arr_r)
                    r_argv[3] = JS_DupValue(ctx, tval);
                for (int vi = 0; vi < vc_r; vi++)
                    r_vbuf[vi] = JS_UNDEFINED;
                if (unlikely(r_lf.cst.sf != NULL))
                    r_lf.cst.sf->cur_pc = cb->byte_code_buf;
                r_lf.cst.pc = NULL;
                r_lf.cst.sp = r_sbuf;
                {
                    TJitRuntime *jrt_red = rt->tjit_rt;
                    void *prev_red_st = jrt_red ? jrt_red->top_reduce_st : NULL;
                    if (likely(jrt_red != NULL))
                        jrt_red->top_reduce_st = &r_lf.cst;
                    tjit_invoke_entry_caller(jrt_red, jc->entry, &r_lf.cst, ctx);
                    if (likely(jrt_red != NULL))
                        jrt_red->top_reduce_st = prev_red_st;
                }
                if (unlikely(r_lf.cst.exit_kind != TJIT_EXIT_RETURN)) {
                    if (r_lf.cst.sf == NULL)
                        tjit_lazy_init_leaf_sf(&r_lf.cst);
                    tjit_capture_backtrace_if_needed(ctx);
                    tjit_unwind_stack_vals(ctx, r_lf.cst.sp, r_sbuf);
                    if (hof_ctx.linked)
                        rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                    for (int vi = 0; vi < vc_r; vi++)
                        tjit_dec_or_free_val(ctx, r_vbuf[vi]);
                    tjit_dec_or_free_val(ctx, r_argv[0]);
                    if (ev_owned)
                        tjit_dec_or_free_val(ctx, r_argv[1]);
                    if (!omit_arr_r)
                        tjit_dec_or_free_val(ctx, r_argv[3]);
                    return 1;
                }
                if (vc_r && !(jc->flags & TJIT_FLAG_NO_REF_LOCALS)) {
                    for (int vi = 0; vi < vc_r; vi++)
                        tjit_dec_or_free_val(ctx, r_vbuf[vi]);
                }
                tjit_dec_or_free_val(ctx, r_argv[0]);
                if (ev_owned)
                    tjit_dec_or_free_val(ctx, r_argv[1]);
                if (!omit_arr_r)
                    tjit_dec_or_free_val(ctx, r_argv[3]);
                acc = r_lf.cst.result;
            }
            if (unlikely(r_lf.cst.sf != NULL))
                rt->current_stack_frame = &hof_ctx.c_sf;
        }
        if (unlikely(k < len)) {
            tjit_hof_ensure_c_sf(rt, &hof_ctx);
            for (; k < len; k++) {
                if (unlikely(--ctx->interrupt_counter <= 0)) {
                    if (__js_poll_interrupts(ctx))
                        goto red_fail;
                }
                int32_t k1 = mg ? (len - 1 - k) : k;
                JSValue ev = JS_UNDEFINED;
                int present = 0;
                if (likely((arr->fast_array && (uint32_t)k1 < arr->u.array.count) ||
                           is_frozen_dense)) {
                    ev = JS_DupValue(ctx, is_frozen_dense ? arr->prop[1 + k1].u.value
                                                          : arr->u.array.u.values[k1]);
                    present = 1;
                } else {
                    present = JS_TryGetPropertyInt64(ctx, tval, k1, &ev);
                    if (unlikely(present < 0))
                        goto red_fail;
                }
                if (!present)
                    continue;
                JSValue tmp_argv[4];
                tmp_argv[0] = acc;
                tmp_argv[1] = ev;
                tmp_argv[2] = js_int32(k1);
                tmp_argv[3] = JS_DupValue(ctx, tval);
                JSValue next_acc = JS_UNDEFINED;
                int drc = tjit_direct_call_js(ctx, cb_val, JS_UNDEFINED, 4, tmp_argv, &next_acc);
                if (unlikely(drc < 0)) {
                    next_acc = JS_Call(ctx, cb_val, JS_UNDEFINED, 4, (JSValueConst *)tmp_argv);
                    drc = JS_IsException(next_acc) ? 1 : 0;
                }
                for (int a = 0; a < 4; a++)
                    tjit_dec_or_free_val(ctx, tmp_argv[a]);
                if (unlikely(drc != 0)) {
                    rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                    tjit_capture_backtrace_if_needed(ctx);
                    return 1;
                }
                acc = next_acc;
            }
        }
        if (unlikely(hof_ctx.linked))
            rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
        *pret = acc;
        return 0;
    red_fail:
        tjit_hof_ensure_c_sf(rt, &hof_ctx);
        JS_FreeValue(ctx, acc);
        tjit_capture_backtrace_if_needed(ctx);
        rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
        return 1;
    }

    if (unlikely(mg < 0 || mg > 6))
        return -1;
    JSValue ret = JS_UNDEFINED;
    JSObject *ret_arr = NULL;
    JSValue *map_vbuf = NULL;
    int32_t filt_n = 0;
    int void_map = 0;
    const int keep_ev = (mg == 4 || mg == 5);

    if (mg == 0) {
        ret = JS_TRUE;
    } else if (mg == 1) {
        ret = JS_FALSE;
    } else if (mg == 6) {
        ret = js_int32(-1);
    } else if (mg == 3) {
        if (likely(is_std_arr && tjit_array_species_intact(ctx, rt->tjit_rt))) {
            if (void_hint) {
                void_map = 1;
                ret = JS_UNDEFINED;
            } else {
                ret = tjit_alloc_std_fast_array(ctx, len, len);
                if (unlikely(JS_IsException(ret))) {
                    tjit_hof_ensure_c_sf(rt, &hof_ctx);
                    tjit_capture_backtrace_if_needed(ctx);
                    rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                    return 1;
                }
                ret_arr = JS_VALUE_GET_OBJ(ret);
                map_vbuf = ret_arr->u.array.u.values;
            }
        } else {
            tjit_hof_ensure_c_sf(rt, &hof_ctx);
            ret = JS_ArraySpeciesCreate(ctx, tval, js_int32(len));
            if (unlikely(JS_IsException(ret))) {
                tjit_capture_backtrace_if_needed(ctx);
                rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                return 1;
            }
            if (likely(JS_VALUE_GET_TAG(ret) == JS_TAG_OBJECT)) {
                JSObject *ro = JS_VALUE_GET_OBJ(ret);
                if (likely(ro->class_id == JS_CLASS_ARRAY && ro->fast_array &&
                           ro->shape == ctx->array_shape && ro->u.array.count == 0 &&
                           ro->u.array.u.values == NULL)) {
                    if (len > 0) {
                        map_vbuf = (JSValue *)js_malloc(ctx, sizeof(JSValue) * (size_t)len);
                        if (unlikely(!map_vbuf)) {
                            JS_FreeValue(ctx, ret);
                            tjit_capture_backtrace_if_needed(ctx);
                            rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                            return 1;
                        }
                        ro->u.array.u.values = map_vbuf;
                        ro->u.array.u1.size = len;
                    }
                    ret_arr = ro;
                }
            }
        }
    } else if (mg == 4) {
        if (likely(is_std_arr && tjit_array_species_intact(ctx, rt->tjit_rt))) {
            ret = tjit_alloc_std_fast_array(ctx, 0, len <= 8 ? len : 8);
            if (unlikely(JS_IsException(ret))) {
                tjit_hof_ensure_c_sf(rt, &hof_ctx);
                tjit_capture_backtrace_if_needed(ctx);
                rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                return 1;
            }
            ret_arr = JS_VALUE_GET_OBJ(ret);
        } else {
            tjit_hof_ensure_c_sf(rt, &hof_ctx);
            ret = JS_ArraySpeciesCreate(ctx, tval, js_int32(0));
            if (unlikely(JS_IsException(ret))) {
                tjit_capture_backtrace_if_needed(ctx);
                rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                return 1;
            }
            if (likely(JS_VALUE_GET_TAG(ret) == JS_TAG_OBJECT)) {
                JSObject *ro = JS_VALUE_GET_OBJ(ret);
                if (likely(ro->class_id == JS_CLASS_ARRAY && ro->fast_array && !ro->is_prototype &&
                           ro->extensible && ro->u.array.count == 0 && ro->shape &&
                           ro->shape->prop_count >= 1 &&
                           get_shape_prop(ro->shape)[0].atom == JS_ATOM_length &&
                           (get_shape_prop(ro->shape)[0].flags &
                            (JS_PROP_TMASK | JS_PROP_WRITABLE)) == JS_PROP_WRITABLE &&
                           JS_VALUE_GET_TAG(ro->prop[0].u.value) == JS_TAG_INT &&
                           JS_VALUE_GET_INT(ro->prop[0].u.value) == 0)) {
                    ret_arr = ro;
                }
            }
        }
    }

    int32_t k = 0;
    int vc_h = cb->var_count;
    int ss_h = cb->stack_size < 20 ? 20 : cb->stack_size;
    int ac_h = cb->arg_count;
    jc = cb->tjit_code;
    int can_hoist_h = (jc && !jc->disabled &&
                       (jc->flags & (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE |
                                     TJIT_FLAG_HAS_FCLOSURE)) == TJIT_FLAG_FAST_CALL &&
                       (jc->flags & (TJIT_FLAG_BORROW_ARGS | TJIT_FLAG_NO_PUT_ARG)) != 0 &&
                       ac_h <= 3 && vc_h + ss_h <= 48);
    if (likely(can_hoist_h && len > 0)) {
        JSValue h_fbuf[48];
        JSValue *h_vbuf = h_fbuf;
        JSValue *h_sbuf = h_vbuf + vc_h;
        JSValue h_argv[3];
        int omit_arr_h = (ac_h <= 2 && (jc->flags & TJIT_FLAG_BORROW_ARGS) != 0);
        int pass_argc_h = omit_arr_h ? 2 : 3;
        int borrow_el_h = (omit_arr_h && JS_IsUndefined(this_arg) &&
                           (is_frozen_dense || JS_REF_COUNT(arr) == 1) &&
                           (jc->flags & TJIT_FLAG_BORROW_ARGS) != 0);
        h_argv[2] = JS_UNDEFINED;

        TJitHOFLazyFrame h_lf;
        h_lf.caller_st = (void *)((uintptr_t)&hof_ctx | 1u);
        h_lf.caller_pc = NULL;
        h_lf.cst.ctx = ctx;
        h_lf.cst.b = cb;
        h_lf.cst.sf = NULL;
        h_lf.cst.var_buf = h_vbuf;
        h_lf.cst.arg_buf = h_argv;
        h_lf.cst.stack_buf = h_sbuf;
        h_lf.cst.cpool = cb->cpool;
        h_lf.cst.var_refs = cb_obj->u.func.var_refs;
        h_lf.cst.this_obj = this_arg;
        h_lf.cst.argv = (JSValueConst *)h_argv;
        h_lf.cst.argc = pass_argc_h;
        h_lf.cst.func_obj = cb_val;
        h_lf.cst.new_target = JS_UNDEFINED;

        for (; k < len; k++) {
            jc = cb->tjit_code;
            if (unlikely(!jc || jc->disabled ||
                         (jc->flags & (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE |
                                       TJIT_FLAG_HAS_FCLOSURE)) != TJIT_FLAG_FAST_CALL))
                break;
            if (unlikely(jc->tier2_countdown > 0) && --jc->tier2_countdown == 0) {
                jc = tjit_upgrade_to_tier2(ctx, cb, cb_obj->u.func.var_refs);
                if (unlikely(!jc || jc->disabled ||
                             !(jc->flags & (TJIT_FLAG_BORROW_ARGS | TJIT_FLAG_NO_PUT_ARG))))
                    break;
                borrow_el_h = (omit_arr_h && JS_IsUndefined(this_arg) &&
                               (is_frozen_dense || JS_REF_COUNT(arr) == 1) &&
                               (jc->flags & TJIT_FLAG_BORROW_ARGS) != 0);
            }
            if (unlikely(--ctx->interrupt_counter <= 0)) {
                if (__js_poll_interrupts(ctx)) {
                    if (unlikely(h_lf.cst.sf != NULL))
                        rt->current_stack_frame = &hof_ctx.c_sf;
                    goto hof_fail;
                }
            }
            JSValue ev = JS_UNDEFINED;
            int present = 0;
            int ev_owned = 1;
            if (likely((arr->fast_array && (uint32_t)k < arr->u.array.count) || is_frozen_dense)) {
                ev = is_frozen_dense ? arr->prop[1 + k].u.value : arr->u.array.u.values[k];
                if (borrow_el_h || (keep_ev && (jc->flags & TJIT_FLAG_BORROW_ARGS) != 0))
                    ev_owned = (borrow_el_h ? 0 : 1), ev = ev_owned ? JS_DupValue(ctx, ev) : ev;
                else
                    ev = JS_DupValue(ctx, ev);
                present = 1;
            } else {
                tjit_hof_ensure_c_sf(rt, &hof_ctx);
                present = JS_TryGetPropertyInt64(ctx, tval, k, &ev);
                if (h_lf.cst.sf != NULL)
                    rt->current_stack_frame = h_lf.cst.sf;
                if (unlikely(present < 0)) {
                    if (unlikely(h_lf.cst.sf != NULL))
                        rt->current_stack_frame = &hof_ctx.c_sf;
                    goto hof_fail;
                }
            }
            if (!present && mg < 5)
                continue;
            int arg0_dup = (keep_ev && ev_owned && !(jc->flags & TJIT_FLAG_BORROW_ARGS));
            h_argv[0] = arg0_dup ? JS_DupValue(ctx, ev) : ev;
            h_argv[1] = js_int32(k);
            if (!omit_arr_h)
                h_argv[2] = JS_DupValue(ctx, tval);
            for (int vi = 0; vi < vc_h; vi++)
                h_vbuf[vi] = JS_UNDEFINED;
            if (unlikely(h_lf.cst.sf != NULL))
                h_lf.cst.sf->cur_pc = cb->byte_code_buf;
            h_lf.cst.pc = NULL;
            h_lf.cst.sp = h_sbuf;
            tjit_invoke_entry_caller(rt->tjit_rt, jc->entry, &h_lf.cst, ctx);
            if (unlikely(h_lf.cst.exit_kind != TJIT_EXIT_RETURN)) {
                if (h_lf.cst.sf == NULL)
                    tjit_lazy_init_leaf_sf(&h_lf.cst);
                tjit_capture_backtrace_if_needed(ctx);
                tjit_unwind_stack_vals(ctx, h_lf.cst.sp, h_sbuf);
                if (hof_ctx.linked)
                    rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
                for (int vi = 0; vi < vc_h; vi++)
                    tjit_dec_or_free_val(ctx, h_vbuf[vi]);
                if (arg0_dup)
                    tjit_dec_or_free_val(ctx, h_argv[0]);
                if (ev_owned)
                    tjit_dec_or_free_val(ctx, ev);
                if (!omit_arr_h)
                    tjit_dec_or_free_val(ctx, h_argv[2]);
                JS_FreeValue(ctx, ret);
                return 1;
            }
            if (vc_h && !(jc->flags & TJIT_FLAG_NO_REF_LOCALS)) {
                for (int vi = 0; vi < vc_h; vi++)
                    tjit_dec_or_free_val(ctx, h_vbuf[vi]);
            }
            if (arg0_dup)
                tjit_dec_or_free_val(ctx, h_argv[0]);
            else if (!keep_ev && ev_owned)
                tjit_dec_or_free_val(ctx, ev);
            if (!omit_arr_h)
                tjit_dec_or_free_val(ctx, h_argv[2]);
            JSValue el_res = h_lf.cst.result;
            if (mg == 2) {
                tjit_dec_or_free_val(ctx, el_res);
            } else if (mg == 3) {
                if (void_map) {
                    tjit_dec_or_free_val(ctx, el_res);
                } else if (likely(ret_arr && ret_arr->fast_array &&
                                  ret_arr->u.array.u.values == map_vbuf &&
                                  ret_arr->u.array.count == k)) {
                    map_vbuf[k] = el_res;
                    ret_arr->u.array.count = k + 1;
                } else {
                    tjit_hof_ensure_c_sf(rt, &hof_ctx);
                    if (JS_DefinePropertyValueInt64(ctx, ret, k, el_res,
                                                    JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                        goto hof_fail;
                    if (h_lf.cst.sf != NULL)
                        rt->current_stack_frame = h_lf.cst.sf;
                }
            } else if (mg == 0) {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (!b_ok) {
                    ret = JS_FALSE;
                    k = len;
                    break;
                }
            } else if (mg == 1) {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (b_ok) {
                    ret = JS_TRUE;
                    k = len;
                    break;
                }
            } else if (mg == 6) {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (b_ok) {
                    ret = js_int32(k);
                    k = len;
                    break;
                }
            } else if (mg == 5) {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (b_ok) {
                    ret = ev_owned ? ev : JS_DupValue(ctx, ev);
                    k = len;
                    break;
                } else if (ev_owned) {
                    tjit_dec_or_free_val(ctx, ev);
                }
            } else {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (b_ok) {
                    JSValue keep_v = ev_owned ? ev : JS_DupValue(ctx, ev);
                    if (likely(ret_arr && ret_arr->fast_array && ret_arr->extensible &&
                               ret_arr->u.array.count == filt_n &&
                               JS_VALUE_GET_TAG(ret_arr->prop[0].u.value) == JS_TAG_INT &&
                               JS_VALUE_GET_INT(ret_arr->prop[0].u.value) == filt_n)) {
                        if (unlikely((uint32_t)filt_n >= (uint32_t)ret_arr->u.array.u1.size &&
                                     expand_fast_array(ctx, ret_arr, (uint32_t)(filt_n + 1)) < 0)) {
                            tjit_dec_or_free_val(ctx, keep_v);
                            if (unlikely(h_lf.cst.sf != NULL))
                                rt->current_stack_frame = &hof_ctx.c_sf;
                            goto hof_fail;
                        }
                        ret_arr->u.array.u.values[filt_n++] = keep_v;
                        ret_arr->u.array.count = filt_n;
                        ret_arr->prop[0].u.value = js_int32(filt_n);
                    } else {
                        tjit_hof_ensure_c_sf(rt, &hof_ctx);
                        if (JS_DefinePropertyValueInt64(ctx, ret, filt_n++, keep_v,
                                                        JS_PROP_C_W_E | JS_PROP_THROW) < 0)
                            goto hof_fail;
                        if (h_lf.cst.sf != NULL)
                            rt->current_stack_frame = h_lf.cst.sf;
                    }
                } else if (ev_owned) {
                    tjit_dec_or_free_val(ctx, ev);
                }
            }
        }
        if (unlikely(h_lf.cst.sf != NULL))
            rt->current_stack_frame = &hof_ctx.c_sf;
    }
    if (unlikely(k < len)) {
        tjit_hof_ensure_c_sf(rt, &hof_ctx);
        for (; k < len; k++) {
            if (unlikely(--ctx->interrupt_counter <= 0)) {
                if (__js_poll_interrupts(ctx))
                    goto hof_fail;
            }
            JSValue ev = JS_UNDEFINED;
            int present = 0;
            if (likely((arr->fast_array && (uint32_t)k < arr->u.array.count) || is_frozen_dense)) {
                ev = JS_DupValue(ctx, is_frozen_dense ? arr->prop[1 + k].u.value
                                                      : arr->u.array.u.values[k]);
                present = 1;
            } else {
                present = JS_TryGetPropertyInt64(ctx, tval, k, &ev);
                if (unlikely(present < 0))
                    goto hof_fail;
            }
            if (!present && mg < 5)
                continue;
            int omit_arr_arg = (cb->arg_count <= 2 && cb->tjit_code &&
                                (cb->tjit_code->flags & TJIT_FLAG_BORROW_ARGS) != 0);
            JSValue tmp_argv[3];
            tmp_argv[0] = keep_ev ? JS_DupValue(ctx, ev) : ev;
            tmp_argv[1] = js_int32(k);
            tmp_argv[2] = omit_arr_arg ? JS_UNDEFINED : JS_DupValue(ctx, tval);
            JSValue el_res = JS_UNDEFINED;
            int pass_argc = omit_arr_arg ? 2 : 3;
            int drc = tjit_direct_call_js(ctx, cb_val, this_arg, pass_argc, tmp_argv, &el_res);
            if (unlikely(drc < 0)) {
                if (omit_arr_arg)
                    tmp_argv[2] = JS_DupValue(ctx, tval);
                el_res = JS_Call(ctx, cb_val, this_arg, 3, (JSValueConst *)tmp_argv);
                drc = JS_IsException(el_res) ? 1 : 0;
                omit_arr_arg = 0;
            }
            tjit_dec_or_free_val(ctx, tmp_argv[0]);
            if (!omit_arr_arg)
                tjit_dec_or_free_val(ctx, tmp_argv[2]);
            if (unlikely(drc != 0)) {
                if (keep_ev)
                    tjit_dec_or_free_val(ctx, ev);
                goto hof_fail;
            }
            if (mg == 2) {
                tjit_dec_or_free_val(ctx, el_res);
            } else if (mg == 3) {
                if (void_map) {
                    tjit_dec_or_free_val(ctx, el_res);
                } else if (likely(ret_arr && ret_arr->fast_array &&
                                  ret_arr->u.array.u.values == map_vbuf &&
                                  ret_arr->u.array.count == k)) {
                    map_vbuf[k] = el_res;
                    ret_arr->u.array.count = k + 1;
                } else if (JS_DefinePropertyValueInt64(ctx, ret, k, el_res,
                                                       JS_PROP_C_W_E | JS_PROP_THROW) < 0) {
                    goto hof_fail;
                }
            } else if (mg == 0) {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (!b_ok) {
                    ret = JS_FALSE;
                    break;
                }
            } else if (mg == 1) {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (b_ok) {
                    ret = JS_TRUE;
                    break;
                }
            } else if (mg == 6) {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (b_ok) {
                    ret = js_int32(k);
                    break;
                }
            } else if (mg == 5) {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (b_ok) {
                    ret = ev;
                    break;
                }
                tjit_dec_or_free_val(ctx, ev);
            } else {
                int b_ok = JS_ToBoolFree(ctx, el_res);
                if (b_ok) {
                    if (likely(ret_arr && ret_arr->fast_array && ret_arr->extensible &&
                               ret_arr->u.array.count == filt_n &&
                               JS_VALUE_GET_TAG(ret_arr->prop[0].u.value) == JS_TAG_INT &&
                               JS_VALUE_GET_INT(ret_arr->prop[0].u.value) == filt_n)) {
                        if (unlikely((uint32_t)filt_n >= (uint32_t)ret_arr->u.array.u1.size &&
                                     expand_fast_array(ctx, ret_arr, (uint32_t)(filt_n + 1)) < 0)) {
                            tjit_dec_or_free_val(ctx, ev);
                            goto hof_fail;
                        }
                        ret_arr->u.array.u.values[filt_n++] = ev;
                        ret_arr->u.array.count = filt_n;
                        ret_arr->prop[0].u.value = js_int32(filt_n);
                    } else if (JS_DefinePropertyValueInt64(ctx, ret, filt_n++, ev,
                                                           JS_PROP_C_W_E | JS_PROP_THROW) < 0) {
                        goto hof_fail;
                    }
                } else {
                    tjit_dec_or_free_val(ctx, ev);
                }
            }
        }
    }
    if (unlikely(hof_ctx.linked))
        rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
    *pret = ret;
    return 0;

hof_fail:
    tjit_hof_ensure_c_sf(rt, &hof_ctx);
    JS_FreeValue(ctx, ret);
    tjit_capture_backtrace_if_needed(ctx);
    rt->current_stack_frame = hof_ctx.c_sf.prev_frame;
    return 1;
}

static inline int tjit_shape_has_indexed_prop(JSShape *sh)
{
    JSShapeProperty *prs = get_shape_prop(sh);
    int n = sh->prop_count;
    for (int i = 0; i < n; i++) {
        JSAtom a = prs[i].atom;
        if (a != JS_ATOM_NULL && __JS_AtomIsTaggedInt(a))
            return 1;
    }
    return 0;
}

static __attribute__((noinline, cold)) int tjit_array_species_intact_slow(JSContext *ctx,
                                                                          TJitRuntime *jrt)
{
    if (unlikely(!jrt || !JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) ||
                 !JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) || !JS_IsObject(ctx->array_ctor)))
        return 0;
    JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
    JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
    JSObject *ac = JS_VALUE_GET_OBJ(ctx->array_ctor);
    if (unlikely(
            (ap->is_exotic && ap->class_id != JS_CLASS_ARRAY) ||
            (ap->fast_array && ap->u.array.count != 0) || ap->shape->proto != op || op->is_exotic ||
            op->shape->proto != NULL || ac->is_exotic || ac->class_id != JS_CLASS_C_FUNCTION ||
            ac->u.cfunc.cproto != JS_CFUNC_constructor_or_func ||
            ac->u.cfunc.c_function.generic != js_array_constructor || ac->u.cfunc.realm != ctx))
        return 0;
    if (unlikely(
            ap->shape != jrt->sp_ap_shape || (uint32_t)ap->shape->prop_count != jrt->sp_ap_cnt ||
            op->shape != jrt->sp_op_shape || (uint32_t)op->shape->prop_count != jrt->sp_op_cnt ||
            ac->shape != jrt->sp_ac_shape || (uint32_t)ac->shape->prop_count != jrt->sp_ac_cnt ||
            jrt->sp_ctor_slot >= (uint32_t)ap->shape->prop_count ||
            get_shape_prop(ap->shape)[jrt->sp_ctor_slot].atom != JS_ATOM_constructor ||
            (get_shape_prop(ap->shape)[jrt->sp_ctor_slot].flags & JS_PROP_TMASK) !=
                JS_PROP_NORMAL ||
            jrt->sp_species_slot >= (uint32_t)ac->shape->prop_count ||
            get_shape_prop(ac->shape)[jrt->sp_species_slot].atom != JS_ATOM_Symbol_species ||
            (get_shape_prop(ac->shape)[jrt->sp_species_slot].flags & JS_PROP_TMASK) !=
                JS_PROP_GETSET)) {
        JSProperty *pr1 = NULL, *pr2 = NULL;
        JSShapeProperty *sp1 = find_own_property(&pr1, ap, JS_ATOM_constructor);
        if (!sp1 || (sp1->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
            JS_VALUE_GET_TAG(pr1->u.value) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(pr1->u.value) != ac)
            return 0;
        JSShapeProperty *sp2 = find_own_property(&pr2, ac, JS_ATOM_Symbol_species);
        if (sp2 && (sp2->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
            JSValue tmp = JS_GetProperty(ctx, ctx->array_ctor, JS_ATOM_Symbol_species);
            if (JS_IsException(tmp)) {
                JS_FreeValue(ctx, JS_GetException(ctx));
                return 0;
            }
            JS_FreeValue(ctx, tmp);
            sp2 = find_own_property(&pr2, ac, JS_ATOM_Symbol_species);
        }
        if (!sp2 || (sp2->flags & JS_PROP_TMASK) != JS_PROP_GETSET || !pr2->u.getset.getter ||
            pr2->u.getset.getter->class_id != JS_CLASS_C_FUNCTION ||
            pr2->u.getset.getter->u.cfunc.cproto != JS_CFUNC_getter ||
            pr2->u.getset.getter->u.cfunc.c_function.getter != js_get_this ||
            pr2->u.getset.getter->u.cfunc.realm != ctx)
            return 0;
        if (tjit_shape_has_indexed_prop(ap->shape) || tjit_shape_has_indexed_prop(op->shape))
            return 0;
        jrt->sp_ap_shape = ap->shape;
        jrt->sp_ap_cnt = (uint32_t)ap->shape->prop_count;
        jrt->sp_op_shape = op->shape;
        jrt->sp_op_cnt = (uint32_t)op->shape->prop_count;
        jrt->sp_ctor_slot = (uint32_t)(pr1 - ap->prop);
        jrt->sp_ac_shape = ac->shape;
        jrt->sp_ac_cnt = (uint32_t)ac->shape->prop_count;
        jrt->sp_species_slot = (uint32_t)(pr2 - ac->prop);
        jrt->sp_getter = pr2->u.getset.getter;
        ap->is_prototype = true;
        op->is_prototype = true;
        ac->is_prototype = true;
        jrt->sp_ctx = ctx;
        jrt->sp_epoch = ctx->rt->property_ic_epoch;
    }
    JSValue cv = ap->prop[jrt->sp_ctor_slot].u.value;
    if (unlikely(JS_VALUE_GET_TAG(cv) != JS_TAG_OBJECT || JS_VALUE_GET_OBJ(cv) != ac))
        return 0;
    JSObject *gt = ac->prop[jrt->sp_species_slot].u.getset.getter;
    return (gt == (JSObject *)jrt->sp_getter && gt != NULL && gt->class_id == JS_CLASS_C_FUNCTION &&
            gt->u.cfunc.cproto == JS_CFUNC_getter && gt->u.cfunc.c_function.getter == js_get_this &&
            gt->u.cfunc.realm == ctx);
}

static inline __attribute__((always_inline)) int tjit_array_species_intact(JSContext *ctx,
                                                                           TJitRuntime *jrt)
{
    uint64_t ep = ctx->rt->property_ic_epoch;
    if (likely(jrt && ep != 0 && jrt->sp_epoch == ep && jrt->sp_ctx == (void *)ctx &&
               JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) &&
               JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) && JS_IsObject(ctx->array_ctor))) {
        JSObject *ap = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]);
        JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
        JSObject *ac = JS_VALUE_GET_OBJ(ctx->array_ctor);
        if (likely(ap->shape == (JSShape *)jrt->sp_ap_shape &&
                   op->shape == (JSShape *)jrt->sp_op_shape &&
                   ac->shape == (JSShape *)jrt->sp_ac_shape &&
                   (!ap->fast_array || ap->u.array.count == 0) &&
                   ac->u.cfunc.c_function.generic == js_array_constructor &&
                   ac->u.cfunc.realm == ctx)) {
            JSValue cv0 = ap->prop[jrt->sp_ctor_slot].u.value;
            JSObject *gt0 = ac->prop[jrt->sp_species_slot].u.getset.getter;
            if (likely(JS_VALUE_GET_TAG(cv0) == JS_TAG_OBJECT && JS_VALUE_GET_OBJ(cv0) == ac &&
                       gt0 == (JSObject *)jrt->sp_getter && gt0 != NULL &&
                       gt0->u.cfunc.c_function.getter == js_get_this && gt0->u.cfunc.realm == ctx))
                return 1;
        }
    }
    return tjit_array_species_intact_slow(ctx, jrt);
}

static inline int tjit_direct_call_cfunc(JSContext *ctx, JSValueConst func_obj,
                                         JSValueConst this_val, int argc, JSValue *call_argv,
                                         JSValue *pret)
{
    if (unlikely(!ctx->rt->tjit_rt || !ctx->rt->tjit_rt->enabled))
        return -1;
    if (unlikely(JS_VALUE_GET_TAG(func_obj) != JS_TAG_OBJECT))
        return -1;
    if (unlikely(--ctx->interrupt_counter <= 0)) {
        if (__js_poll_interrupts(ctx)) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
    }
    JSObject *p = JS_VALUE_GET_OBJ(func_obj);
    if (unlikely(p->class_id != JS_CLASS_C_FUNCTION))
        return -1;
    JSCFunctionEnum cproto = p->u.cfunc.cproto;
    JSContext *cctx = p->u.cfunc.realm;
    if (cctx == ctx) {
        int s_rc = tjit_try_fast_cfunc_shared(ctx, NULL, p, this_val, argc, call_argv, -1, pret);
        if (s_rc >= 0)
            return s_rc;
        if (cproto == JS_CFUNC_iterator_next && argc <= 1 &&
            ((p->u.cfunc.c_function.iterator_next == js_generator_next &&
              (uint32_t)p->u.cfunc.magic <= 2u) ||
             (p->u.cfunc.c_function.iterator_next == js_regexp_string_iterator_next &&
              p->u.cfunc.magic == 0) ||
             p->u.cfunc.c_function.iterator_next == js_map_iterator_next)) {
            JSValueConst arg0 = (argc >= 1) ? call_argv[0] : JS_UNDEFINED;
            int done = 0;
            JSValue val = p->u.cfunc.c_function.iterator_next(ctx, this_val, argc, &arg0, &done,
                                                              p->u.cfunc.magic);
            if (unlikely(JS_IsException(val))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            JSValue res;
            if (done == 2) {
                res = val;
            } else {
                QJSFastValuePools *fp = ctx->rt->fast_pools;
                JSValue po;
                if (likely(fp && fp->iter_result_shape &&
                           JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]) &&
                           fp->iter_result_shape->proto ==
                               JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) &&
                           tjit_try_create_iter_result(ctx, fp->iter_result_shape, val, done != 0,
                                                       &po))) {
                    res = po;
                } else {
                    res = js_create_iterator_result(ctx, val, done != 0);
                }
            }
            if (unlikely(JS_IsException(res))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            *pret = res;
            return 0;
        }
    }
    if (cproto == JS_CFUNC_constructor_or_func && cctx == ctx) {
        int c_len = p->u.cfunc.length;
        if (unlikely(js_check_stack_overflow(ctx->rt, 512) || c_len > 8))
            return -1;
        JSValue c_pad[8];
        JSValueConst *c_abuf = (JSValueConst *)call_argv;
        int c_sfn = argc;
        if (argc < c_len) {
            for (int i = 0; i < argc; i++)
                c_pad[i] = call_argv[i];
            for (int i = argc; i < c_len; i++)
                c_pad[i] = JS_UNDEFINED;
            c_abuf = (JSValueConst *)c_pad;
            c_sfn = c_len;
        }
        JSRuntime *c_rt = ctx->rt;
        JSStackFrame c_sf;
        memset(&c_sf, 0, sizeof(c_sf));
        c_sf.prev_frame = c_rt->current_stack_frame;
        c_sf.cur_func = func_obj;
        c_sf.arg_count = (uint16_t)c_sfn;
        c_sf.arg_buf = (JSValue *)c_abuf;
        c_rt->current_stack_frame = &c_sf;
        JSValue r = p->u.cfunc.c_function.constructor_or_func(ctx, JS_UNDEFINED, argc, c_abuf);
        if (unlikely(JS_IsException(r)))
            tjit_capture_backtrace_if_needed(ctx);
        c_rt->current_stack_frame = c_sf.prev_frame;
        *pret = r;
        return JS_IsException(r) ? 1 : 0;
    }
    if (cproto == JS_CFUNC_f_f && cctx == ctx) {
        double d1 = NAN;
        if (argc >= 1 && JS_ToFloat64(ctx, &d1, call_argv[0])) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        *pret = js_number(p->u.cfunc.c_function.f_f(d1));
        return 0;
    }
    if (cproto == JS_CFUNC_f_f_f && cctx == ctx) {
        double d1 = NAN, d2 = NAN;
        if (argc >= 1 && JS_ToFloat64(ctx, &d1, call_argv[0])) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        if (argc >= 2 && JS_ToFloat64(ctx, &d2, call_argv[1])) {
            tjit_capture_backtrace_if_needed(ctx);
            return 1;
        }
        *pret = js_number(p->u.cfunc.c_function.f_f_f(d1, d2));
        return 0;
    }
    if (unlikely(cproto != JS_CFUNC_generic && cproto != JS_CFUNC_generic_magic))
        return -1;
    JSRuntime *rt = ctx->rt;
    int arg_count = p->u.cfunc.length;
    if (unlikely(js_check_stack_overflow(rt, 512)))
        return -1;
    if (cproto == JS_CFUNC_generic_magic && cctx == ctx) {
        if (p->u.cfunc.c_function.generic_magic == js_string_includes && argc >= 1 &&
            JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING &&
            JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_STRING &&
            (argc == 1 || JS_IsUndefined(call_argv[1]) ||
             JS_VALUE_GET_TAG(call_argv[1]) == JS_TAG_INT)) {
            JSString *hs = JS_VALUE_GET_STRING(this_val);
            JSString *nd = JS_VALUE_GET_STRING(call_argv[0]);
            if (likely(!hs->is_wide_char && !nd->is_wide_char)) {
                int32_t hlen = (int32_t)hs->len, nlen = (int32_t)nd->len;
                int magic = p->u.cfunc.magic;
                int32_t pos = (magic == 2) ? hlen : 0;
                if (argc > 1 && JS_VALUE_GET_TAG(call_argv[1]) == JS_TAG_INT) {
                    pos = JS_VALUE_GET_INT(call_argv[1]);
                    if (pos < 0)
                        pos = 0;
                    else if (pos > hlen)
                        pos = hlen;
                }
                const uint8_t *hb = str8(hs), *nb = str8(nd);
                int found = 0;
                if (magic == 1) {
                    found = (pos + nlen <= hlen) &&
                            (nlen == 0 || memcmp(hb + pos, nb, (size_t)nlen) == 0);
                } else if (magic == 2) {
                    found = (pos >= nlen) &&
                            (nlen == 0 || memcmp(hb + (pos - nlen), nb, (size_t)nlen) == 0);
                } else {
                    if (nlen == 0)
                        found = 1;
                    else if (pos + nlen <= hlen) {
                        found = (nlen == 1)
                                    ? (memchr(hb + pos, nb[0], (size_t)(hlen - pos)) != NULL)
                                    : (tjit_arch_simd_memmem8(hb + pos, hlen - pos, nb, nlen) >= 0);
                    }
                }
                *pret = JS_NewBool(ctx, found);
                return 0;
            }
        } else if (p->u.cfunc.c_function.generic_magic == js_string_trim &&
                   JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING) {
            JSString *s = JS_VALUE_GET_STRING(this_val);
            if (likely(!s->is_wide_char)) {
                int len = (int)s->len, a = 0, b = len, magic = p->u.cfunc.magic;
                const uint8_t *buf = str8(s);
                if ((magic & 1) && len > 0 && buf[0] <= 0xa0) {
                    while (a < len && lre_is_space(buf[a]))
                        a++;
                }
                if ((magic & 2) && b > a && buf[b - 1] <= 0xa0) {
                    while (b > a && lre_is_space(buf[b - 1]))
                        b--;
                }
                if (a == 0 && b == len) {
                    JS_REF_COUNT(s)++;
                    *pret = this_val;
                    return 0;
                }
                JSValue sub = js_sub_string(ctx, s, a, b);
                *pret = sub;
                return JS_IsException(sub) ? 1 : 0;
            }
        }
    }
    if (cproto == JS_CFUNC_generic && cctx == ctx) {
        if (p->u.cfunc.c_function.generic == js_string_repeat && argc >= 1 &&
            JS_VALUE_GET_TAG(this_val) == JS_TAG_STRING &&
            JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT) {
            int32_t cnt = JS_VALUE_GET_INT(call_argv[0]);
            JSString *s = JS_VALUE_GET_STRING(this_val);
            if (cnt == 0 || (cnt >= 0 && s->len == 0)) {
                *pret = js_empty_string(rt);
                return 0;
            }
            if (cnt == 1) {
                JS_REF_COUNT(s)++;
                *pret = this_val;
                return 0;
            }
            if (cnt > 1 && cnt <= 128 && !s->is_wide_char &&
                (uint64_t)s->len * (uint64_t)cnt <= 4096u) {
                uint32_t slen = (uint32_t)s->len, tlen = slen * (uint32_t)cnt;
                JSString *dst = js_alloc_string(ctx, (int)tlen, 0);
                if (unlikely(!dst))
                    return 1;
                const uint8_t *src = str8(s);
                uint8_t *out = str8(dst);
                if (slen == 1) {
                    memset(out, src[0], tlen);
                } else {
                    for (int32_t k = 0; k < cnt; k++)
                        memcpy(out + (size_t)k * slen, src, slen);
                }
                out[tlen] = 0;
                *pret = JS_MKPTR(JS_TAG_STRING, dst);
                return 0;
            }
        } else if (p->u.cfunc.c_function.generic == js_symbol_for && argc >= 1 &&
                   JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_STRING) {
            JSString *s = JS_VALUE_GET_STRING(call_argv[0]);
            JS_REF_COUNT(s)++;
            JSValue sym = JS_NewSymbolInternal(ctx, s, JS_ATOM_TYPE_GLOBAL_SYMBOL);
            *pret = sym;
            return JS_IsException(sym) ? 1 : 0;
        } else if (p->u.cfunc.c_function.generic == js_regexp_exec && argc >= 1) {
            int xrc = tjit_fast_regexp_exec(ctx, this_val, call_argv[0], pret);
            if (xrc >= 0)
                return xrc;
        }
    }
    /* Z2-call: Function.prototype.call(thisArg, ...args) direct JIT-to-JIT, coro & cfunc bypass! */
    if (cproto == JS_CFUNC_generic && p->u.cfunc.c_function.generic == js_function_call &&
        cctx == ctx && JS_VALUE_GET_TAG(this_val) == JS_TAG_OBJECT) {
        JSObject *tfo = JS_VALUE_GET_OBJ(this_val);
        if (likely(!tfo->is_exotic)) {
            JSValue new_this = (argc > 0) ? call_argv[0] : JS_UNDEFINED;
            int new_argc = (argc > 0) ? (argc - 1) : 0;
            JSValue *new_argv = (argc > 0) ? (call_argv + 1) : call_argv;
            JSStackFrame c_sf = {0};
            c_sf.prev_frame = ctx->rt->current_stack_frame;
            c_sf.cur_func = func_obj;
            c_sf.arg_buf = call_argv;
            c_sf.arg_count = (uint16_t)argc;
            ctx->rt->current_stack_frame = &c_sf;
            int drc = -1;
            if (tfo->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                tfo->u.func.function_bytecode->realm == ctx) {
                drc = tjit_direct_call_js(ctx, this_val, new_this, new_argc, new_argv, pret);
            } else if (tfo->class_id == JS_CLASS_GENERATOR_FUNCTION) {
                drc = tjit_try_fast_create_generator(ctx, this_val, new_this, new_argc, new_argv, 0,
                                                     pret);
            } else if (tfo->class_id == JS_CLASS_ASYNC_FUNCTION ||
                       tfo->class_id == JS_CLASS_ASYNC_GENERATOR_FUNCTION) {
                drc = tjit_direct_call_coro_fn(ctx, this_val, new_this, new_argc, new_argv, pret);
            } else if (tfo->class_id == JS_CLASS_C_FUNCTION && tfo->u.cfunc.realm == ctx &&
                       !(tfo->u.cfunc.cproto == JS_CFUNC_generic &&
                         tfo->u.cfunc.c_function.generic == js_function_call)) {
                drc = tjit_direct_call_cfunc(ctx, this_val, new_this, new_argc, new_argv, pret);
            }
            ctx->rt->current_stack_frame = c_sf.prev_frame;
            if (drc >= 0)
                return drc;
        }
    }
    /* Z2-apply: Function.prototype.apply(thisArg, denseFastArrayOrArguments) zero-malloc bypass! */
    if (cproto == JS_CFUNC_generic_magic &&
        p->u.cfunc.c_function.generic_magic == js_function_apply && p->u.cfunc.magic == 0 &&
        cctx == ctx && JS_VALUE_GET_TAG(this_val) == JS_TAG_OBJECT) {
        JSObject *tfo = JS_VALUE_GET_OBJ(this_val);
        if (likely(!tfo->is_exotic && (tfo->class_id == JS_CLASS_BYTECODE_FUNCTION ||
                                       tfo->class_id == JS_CLASS_GENERATOR_FUNCTION ||
                                       tfo->class_id == JS_CLASS_ASYNC_FUNCTION ||
                                       tfo->class_id == JS_CLASS_ASYNC_GENERATOR_FUNCTION ||
                                       tfo->class_id == JS_CLASS_C_FUNCTION))) {
            JSValue new_this = (argc >= 1) ? call_argv[0] : JS_UNDEFINED;
            JSValue tmp_argv[16];
            uint32_t cnt = 0;
            int args_ok = 0;
            if (argc <= 1 || JS_IsUndefined(call_argv[1]) || JS_IsNull(call_argv[1])) {
                args_ok = 1;
            } else if (JS_VALUE_GET_TAG(call_argv[1]) == JS_TAG_OBJECT) {
                JSObject *arr = JS_VALUE_GET_OBJ(call_argv[1]);
                if (likely((arr->class_id == JS_CLASS_ARRAY ||
                            arr->class_id == JS_CLASS_ARGUMENTS ||
                            arr->class_id == JS_CLASS_MAPPED_ARGUMENTS) &&
                           arr->fast_array && arr->u.array.count <= 16 &&
                           arr->shape->prop_count >= 1 &&
                           get_shape_prop(arr->shape)[0].atom == JS_ATOM_length &&
                           !(get_shape_prop(arr->shape)[0].flags & JS_PROP_TMASK) &&
                           JS_VALUE_GET_TAG(arr->prop[0].u.value) == JS_TAG_INT &&
                           JS_VALUE_GET_INT(arr->prop[0].u.value) == (int32_t)arr->u.array.count)) {
                    cnt = arr->u.array.count;
                    if (arr->class_id == JS_CLASS_MAPPED_ARGUMENTS) {
                        JSVarRef **vrs = arr->u.array.u.var_refs;
                        args_ok = 1;
                        for (uint32_t i = 0; i < cnt; i++) {
                            if (unlikely(!vrs || !vrs[i] || JS_IsUninitialized(*vrs[i]->pvalue))) {
                                for (uint32_t j = 0; j < i; j++)
                                    JS_FreeValue(ctx, tmp_argv[j]);
                                cnt = 0;
                                args_ok = 0;
                                break;
                            }
                            tmp_argv[i] = JS_DupValue(ctx, *vrs[i]->pvalue);
                        }
                    } else {
                        JSValue *vals = arr->u.array.u.values;
                        for (uint32_t i = 0; i < cnt; i++)
                            tmp_argv[i] = JS_DupValue(ctx, vals[i]);
                        args_ok = 1;
                    }
                }
            }
            if (likely(args_ok)) {
                JSStackFrame c_sf = {0};
                c_sf.prev_frame = ctx->rt->current_stack_frame;
                c_sf.cur_func = func_obj;
                c_sf.arg_buf = call_argv;
                c_sf.arg_count = (uint16_t)argc;
                ctx->rt->current_stack_frame = &c_sf;
                int drc = -1;
                if (tfo->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                    tfo->u.func.function_bytecode->realm == ctx) {
                    drc = tjit_direct_call_js(ctx, this_val, new_this, (int)cnt, tmp_argv, pret);
                } else if (tfo->class_id == JS_CLASS_GENERATOR_FUNCTION) {
                    drc = tjit_try_fast_create_generator(ctx, this_val, new_this, (int)cnt,
                                                         tmp_argv, 0, pret);
                } else if (tfo->class_id == JS_CLASS_ASYNC_FUNCTION ||
                           tfo->class_id == JS_CLASS_ASYNC_GENERATOR_FUNCTION) {
                    drc =
                        tjit_direct_call_coro_fn(ctx, this_val, new_this, (int)cnt, tmp_argv, pret);
                } else if (tfo->class_id == JS_CLASS_C_FUNCTION && tfo->u.cfunc.realm == ctx &&
                           !(tfo->u.cfunc.cproto == JS_CFUNC_generic_magic &&
                             tfo->u.cfunc.c_function.generic_magic == js_function_apply)) {
                    drc = tjit_direct_call_cfunc(ctx, this_val, new_this, (int)cnt, tmp_argv, pret);
                }
                ctx->rt->current_stack_frame = c_sf.prev_frame;
                for (uint32_t i = 0; i < cnt; i++) {
                    if (JS_VALUE_HAS_REF_COUNT(tmp_argv[i]))
                        JS_FreeValue(ctx, tmp_argv[i]);
                }
                if (drc >= 0)
                    return drc;
            }
        }
    }
    /* Z2-splice: Array.prototype.splice(start, delCount, ...items) fast_array-preserving memmove! */
    if (cproto == JS_CFUNC_generic_magic && p->u.cfunc.c_function.generic_magic == js_array_slice &&
        p->u.cfunc.magic == 1 && cctx == ctx && JS_VALUE_GET_TAG(this_val) == JS_TAG_OBJECT) {
        JSObject *arr = JS_VALUE_GET_OBJ(this_val);
        if (likely(arr->class_id == JS_CLASS_ARRAY && arr->fast_array && arr->extensible &&
                   arr->shape->prop_count == 1 &&
                   (get_shape_prop(arr->shape)[0].flags & JS_PROP_WRITABLE) &&
                   JS_VALUE_GET_TAG(arr->prop[0].u.value) == JS_TAG_INT &&
                   (uint32_t)JS_VALUE_GET_INT(arr->prop[0].u.value) == arr->u.array.count &&
                   JS_IsObject(ctx->class_proto[JS_CLASS_ARRAY]) &&
                   arr->shape->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY]) &&
                   (argc == 0 || (argc == 1 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT) ||
                    (argc >= 2 && JS_VALUE_GET_TAG(call_argv[0]) == JS_TAG_INT &&
                     JS_VALUE_GET_TAG(call_argv[1]) == JS_TAG_INT)) &&
                   tjit_array_species_intact(ctx, rt->tjit_rt))) {
            int64_t len = (int64_t)arr->u.array.count;
            int64_t start = 0, del_count = 0;
            uint32_t item_count = 0;
            if (argc >= 1) {
                int64_t s0 = JS_VALUE_GET_INT(call_argv[0]);
                start = (s0 < 0) ? ((len + s0 < 0) ? 0 : (len + s0)) : ((s0 > len) ? len : s0);
                if (argc == 1) {
                    del_count = len - start;
                } else {
                    int64_t d0 = JS_VALUE_GET_INT(call_argv[1]);
                    del_count = (d0 < 0) ? 0 : ((d0 > len - start) ? (len - start) : d0);
                    item_count = (uint32_t)(argc - 2);
                }
            }
            int64_t new_len = len + (int64_t)item_count - del_count;
            if (likely(new_len <= 0x7fffffffLL)) {
                JSValue res_arr = JS_NewArray(ctx);
                if (unlikely(JS_IsException(res_arr))) {
                    tjit_capture_backtrace_if_needed(ctx);
                    return 1;
                }
                JSObject *rp = JS_VALUE_GET_OBJ(res_arr);
                if (del_count > 0 &&
                    unlikely(expand_fast_array(ctx, rp, (uint32_t)del_count) < 0)) {
                    JS_FreeValue(ctx, res_arr);
                    tjit_capture_backtrace_if_needed(ctx);
                    return 1;
                }
                if ((uint32_t)new_len > arr->u.array.u1.size &&
                    unlikely(expand_fast_array(ctx, arr, (uint32_t)new_len) < 0)) {
                    JS_FreeValue(ctx, res_arr);
                    tjit_capture_backtrace_if_needed(ctx);
                    return 1;
                }
                JSValue *vals = arr->u.array.u.values;
                if (del_count > 0) {
                    memcpy(rp->u.array.u.values, vals + start, (size_t)del_count * sizeof(JSValue));
                    rp->u.array.count = (uint32_t)del_count;
                    rp->prop[0].u.value = js_int32((int32_t)del_count);
                }
                int64_t tail = len - (start + del_count);
                if (item_count != (uint32_t)del_count && tail > 0) {
                    memmove(vals + start + item_count, vals + start + del_count,
                            (size_t)tail * sizeof(JSValue));
                }
                for (uint32_t i = 0; i < item_count; i++)
                    vals[start + i] = JS_DupValue(ctx, call_argv[2 + i]);
                arr->u.array.count = (uint32_t)new_len;
                arr->prop[0].u.value = js_int32((int32_t)new_len);
                *pret = res_arr;
                return 0;
            }
        }
    }
    /* Z2-test: RegExp.prototype.test(str) shared fast path */
    if (cproto == JS_CFUNC_generic && p->u.cfunc.c_function.generic == js_regexp_test &&
        argc >= 1 && cctx == ctx) {
        int trc = tjit_fast_regexp_test(ctx, this_val, call_argv[0], pret);
        if (trc >= 0)
            return trc;
    }
    /* Z2-match (non-global): String.prototype.match(rx) -> 8-bit zero-bt nonglobal fast path */
    if (cproto == JS_CFUNC_generic_magic &&
        p->u.cfunc.c_function.generic_magic == js_string_match &&
        p->u.cfunc.magic == JS_ATOM_Symbol_match && argc >= 1 && cctx == ctx) {
        int zmg_ok = 0;
        JSValue zmg = tjit_fast_regexp_match_dispatch(ctx, this_val, call_argv[0], 1, &zmg_ok);
        if (zmg_ok) {
            if (unlikely(JS_IsException(zmg))) {
                tjit_capture_backtrace_if_needed(ctx);
                return 1;
            }
            *pret = zmg;
            return 0;
        }
    }
    /* Z2b: Generic C-function direct call (skips JS_CallInternal + js_call_c_function overhead!) */
    JSValue pad_args[8];
    JSValueConst *arg_buf = (JSValueConst *)call_argv;
    int sf_argc = argc;
    if (unlikely(argc < arg_count)) {
        if (arg_count > 8)
            return -1;
        for (int i = 0; i < argc; i++)
            pad_args[i] = call_argv[i];
        for (int i = argc; i < arg_count; i++)
            pad_args[i] = JS_UNDEFINED;
        arg_buf = (JSValueConst *)pad_args;
        sf_argc = arg_count;
    }
    JSStackFrame sf;
    sf.prev_frame = rt->current_stack_frame;
    sf.is_strict_mode = false;
    sf.is_constructor = false;
    sf.cur_func = func_obj;
    sf.arg_count = (uint16_t)sf_argc;
    sf.arg_buf = (JSValue *)arg_buf;
    sf.var_buf = NULL;
    sf.var_refs = NULL;
    sf.cur_pc = NULL;
    sf.var_ref_count = 0;
    sf.cur_sp = NULL;
    sf.cur_gc_obj = NULL;
    rt->current_stack_frame = &sf;
    JSValue res =
        (cproto == JS_CFUNC_generic)
            ? p->u.cfunc.c_function.generic(cctx, this_val, argc, arg_buf)
            : p->u.cfunc.c_function.generic_magic(cctx, this_val, argc, arg_buf, p->u.cfunc.magic);
    if (unlikely(JS_IsException(res)))
        tjit_capture_backtrace_if_needed(cctx);
    rt->current_stack_frame = sf.prev_frame;
    *pret = res;
    return JS_IsException(res) ? 1 : 0;
}

static inline int tjit_direct_call_coro_fn(JSContext *ctx, JSValueConst func_obj,
                                           JSValueConst this_val, int argc, JSValue *call_argv,
                                           JSValue *pret)
{
    if (unlikely(!ctx->rt->tjit_rt || !ctx->rt->tjit_rt->enabled))
        return -1;
    if (unlikely(JS_VALUE_GET_TAG(func_obj) != JS_TAG_OBJECT))
        return -1;
    JSObject *p = JS_VALUE_GET_OBJ(func_obj);
    uint16_t cid = p->class_id;
    if (cid != JS_CLASS_GENERATOR_FUNCTION && cid != JS_CLASS_ASYNC_FUNCTION &&
        cid != JS_CLASS_ASYNC_GENERATOR_FUNCTION)
        return -1;
    JSFunctionBytecode *cb = p->u.func.function_bytecode;
    if (unlikely(!cb || cb->func_kind == JS_FUNC_NORMAL || cb->realm != ctx ||
                 js_check_stack_overflow(ctx->rt, 512)))
        return -1;
    if (cb->func_kind == JS_FUNC_GENERATOR) {
        int frc = tjit_try_fast_create_generator(ctx, func_obj, this_val, argc, call_argv, 0, pret);
        if (frc >= 0)
            return frc;
    }
    if (likely(ctx->interrupt_counter > 1)) {
        --ctx->interrupt_counter;
    } else if (unlikely(js_poll_interrupts(ctx))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    JSValue r;
    if (cb->func_kind == JS_FUNC_ASYNC_GENERATOR)
        r = js_async_generator_function_call(ctx, func_obj, this_val, argc,
                                             (JSValueConst *)call_argv, 0);
    else if (cb->func_kind == JS_FUNC_ASYNC)
        r = js_async_function_call(ctx, func_obj, this_val, argc, (JSValueConst *)call_argv, 0);
    else if (cb->func_kind == JS_FUNC_GENERATOR)
        r = js_call_generator_function(ctx, func_obj, this_val, argc, (JSValueConst *)call_argv, 0);
    else
        return -1;
    if (unlikely(JS_IsException(r))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    *pret = r;
    return 0;
}

static __maybe_unused int tjit_slow_call(TJitState *st, int argc, int is_method)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (unlikely(st->sf == NULL))
        tjit_lazy_init_leaf_sf(st);
    st->sf->cur_pc = st->pc + 1;
    JSValue *call_argv = sp - argc;
    JSValue func_obj = call_argv[-1];
    JSValue this_val = is_method ? call_argv[-2] : JS_UNDEFINED;
    JSValue ret;
    int drc = tjit_direct_call_coro_fn(ctx, func_obj, this_val, argc, call_argv, &ret);
    if (drc < 0)
        drc = tjit_direct_call_js(ctx, func_obj, this_val, argc, call_argv, &ret);
    if (drc < 0)
        drc = tjit_direct_call_cfunc(ctx, func_obj, this_val, argc, call_argv, &ret);
    if (drc < 0) {
        ret = JS_CallInternal(ctx, func_obj, this_val, JS_UNDEFINED, argc, call_argv, 0);
        drc = JS_IsException(ret) ? 1 : 0;
    }
    if (unlikely(drc != 0))
        return 1;
    for (int i = 0; i < argc; i++)
        tjit_dec_or_free_val(ctx, call_argv[i]);
    tjit_dec_or_free_val(ctx, func_obj);
    if (is_method) {
        tjit_dec_or_free_val(ctx, this_val);
        call_argv[-2] = ret;
        st->sp = call_argv - 1;
    } else {
        call_argv[-1] = ret;
        st->sp = call_argv;
    }
    return 0;
}

static __maybe_unused void tjit_populate_global_cell(JSContext *ctx, JSAtom atom,
                                                     TJitGlobalCell *cell)
{
#ifdef QJS_PROPERTY_IC
    if (!cell || !ctx->rt->property_ic_epoch)
        return;
    JSObject *lexical = JS_VALUE_GET_OBJ(ctx->global_var_obj);
    JSObject *global = JS_VALUE_GET_OBJ(ctx->global_obj);
    if (lexical->class_id != JS_CLASS_OBJECT || lexical->is_exotic ||
        global->class_id != JS_CLASS_OBJECT || global->is_exotic)
        return;
    JSProperty *pr = NULL;
    JSShapeProperty *prs = find_own_property(&pr, lexical, atom);
    if (!prs)
        prs = find_own_property(&pr, global, atom);
    if (!prs || (prs->flags & JS_PROP_TMASK))
        return;
    lexical->is_prototype = true;
    global->is_prototype = true;
    cell->slot = &pr->u.value;
    cell->epoch = ctx->rt->property_ic_epoch;
    cell->writable = (prs->flags & JS_PROP_WRITABLE) ? 1 : 0;
#else
    (void)ctx;
    (void)atom;
    (void)cell;
#endif
}

static __maybe_unused int tjit_slow_get_var(TJitState *st, uint32_t atom, int is_undef,
                                            TJitGlobalCell *cell)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (likely(JS_IsObject(ctx->global_var_obj) && JS_IsObject(ctx->global_obj))) {
        JSObject *lex_obj = JS_VALUE_GET_OBJ(ctx->global_var_obj);
        JSObject *g_obj = JS_VALUE_GET_OBJ(ctx->global_obj);
        if (likely(!lex_obj->is_exotic && !g_obj->is_exotic)) {
            JSProperty *pr = NULL;
            JSShapeProperty *prs = find_own_property(&pr, lex_obj, (JSAtom)atom);
            if (prs) {
                if (likely((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                           !JS_IsUninitialized(pr->u.value))) {
                    tjit_populate_global_cell(ctx, (JSAtom)atom, cell);
                    *sp++ = JS_DupValue(ctx, pr->u.value);
                    st->sp = sp;
                    return 0;
                }
            } else {
                prs = find_own_property(&pr, g_obj, (JSAtom)atom);
                if (prs && likely((prs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                  !JS_IsUninitialized(pr->u.value))) {
                    tjit_populate_global_cell(ctx, (JSAtom)atom, cell);
                    *sp++ = JS_DupValue(ctx, pr->u.value);
                    st->sp = sp;
                    return 0;
                }
            }
        }
    }
    int pc_adv = (st->pc + 5 <= st->b->byte_code_buf + st->b->byte_code_len) ? 5 : 1;
    tjit_ensure_leaf_sf_pc(st, pc_adv);
    JSValue val = JS_GetGlobalVar(ctx, (JSAtom)atom, is_undef ? 0 : 1);
    if (unlikely(JS_IsException(val)))
        return 1;
    tjit_populate_global_cell(ctx, (JSAtom)atom, cell);
    *sp++ = val;
    st->sp = sp;
    return 0;
}

static __maybe_unused int tjit_slow_put_var(TJitState *st, uint32_t atom, int flags,
                                            TJitGlobalCell *cell)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    if (flags == 0 && likely(JS_IsObject(ctx->global_var_obj) && JS_IsObject(ctx->global_obj))) {
        JSObject *lex_obj = JS_VALUE_GET_OBJ(ctx->global_var_obj);
        JSObject *g_obj = JS_VALUE_GET_OBJ(ctx->global_obj);
        if (likely(!lex_obj->is_exotic && !g_obj->is_exotic)) {
            JSProperty *pr = NULL;
            JSShapeProperty *prs = find_own_property(&pr, lex_obj, (JSAtom)atom);
            if (prs) {
                if (likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) == JS_PROP_WRITABLE &&
                           !JS_IsUninitialized(pr->u.value))) {
                    set_value(ctx, &pr->u.value, sp[-1]);
                    st->sp = sp - 1;
                    tjit_populate_global_cell(ctx, (JSAtom)atom, cell);
                    return 0;
                }
            } else {
                prs = find_own_property(&pr, g_obj, (JSAtom)atom);
                if (prs &&
                    likely((prs->flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) == JS_PROP_WRITABLE &&
                           !JS_IsUninitialized(pr->u.value))) {
                    set_value(ctx, &pr->u.value, sp[-1]);
                    st->sp = sp - 1;
                    tjit_populate_global_cell(ctx, (JSAtom)atom, cell);
                    return 0;
                }
            }
        }
    }
    tjit_ensure_leaf_sf_pc(st, 5);
    int ret = JS_SetGlobalVar(ctx, (JSAtom)atom, sp[-1], flags);
    st->sp = sp - 1;
    if (unlikely(ret < 0))
        return 1;
    if (flags == 0)
        tjit_populate_global_cell(ctx, (JSAtom)atom, cell);
    return 0;
}

static __maybe_unused int tjit_slow_regexp(TJitState *st)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSValue pat = sp[-2], bc = sp[-1];
    JSShape *rsh = ctx->regexp_shape;
    if (likely(rsh && rsh->prop_count == 1 && rsh->prop_size <= 4 &&
               JS_VALUE_GET_TAG(pat) == JS_TAG_STRING && JS_VALUE_GET_TAG(bc) == JS_TAG_STRING)) {
        TJitRuntime *jrt = ctx->rt->tjit_rt;
        if (likely(jrt && jrt->regexp_pool_n > 0 && qjs_tjit_pools_allowed(ctx->rt) &&
                   !ctx->rt->malloc_state.malloc_limit && TJIT_NO_DUMP_FREE(ctx->rt))) {
            JSObject *rp = (JSObject *)jrt->regexp_pool[jrt->regexp_pool_n - 1u];
            if (likely(rp->shape == rsh)) {
                jrt->regexp_pool_n--;
                rp->prop[0].u.value = js_int32(0);
                rp->u.regexp.pattern = JS_VALUE_GET_STRING(pat);
                rp->u.regexp.bytecode = JS_VALUE_GET_STRING(bc);
                JS_REF_COUNT(rp) = 1;
                add_gc_object(ctx->rt, &rp->header, JS_GC_OBJ_TYPE_JS_OBJECT);
                sp[-2] = JS_MKPTR(JS_TAG_OBJECT, rp);
                st->sp = sp - 1;
                return 0;
            }
        }
        JSValue obj =
            tjit_alloc_object_with_cap(ctx, js_dup_shape(rsh), rsh->prop_size <= 2 ? 2u : 4u);
        if (unlikely(JS_IsException(obj))) {
            tjit_ensure_leaf_sf_pc(st, 1);
            JS_FreeValue(ctx, bc);
            JS_FreeValue(ctx, pat);
            sp[-2] = JS_EXCEPTION;
            st->sp = sp - 1;
            return 1;
        }
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        p->class_id = JS_CLASS_REGEXP;
        p->prop[0].u.value = js_int32(0);
        p->u.regexp.pattern = JS_VALUE_GET_STRING(pat);
        p->u.regexp.bytecode = JS_VALUE_GET_STRING(bc);
        sp[-2] = obj;
        st->sp = sp - 1;
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, 1);
    JSValue r = js_regexp_constructor_internal(ctx, JS_UNDEFINED, pat, bc);
    sp[-2] = r;
    st->sp = sp - 1;
    return JS_IsException(r) ? 1 : 0;
}

static inline __attribute__((always_inline)) JSValue tjit_alloc_object_with_cap(JSContext *ctx,
                                                                                JSShape *sh,
                                                                                uint32_t pre_cap)
{
    JSRuntime *rt = ctx->rt;
    uint32_t need_cap = pre_cap > (uint32_t)sh->prop_size ? pre_cap : (uint32_t)sh->prop_size;
    if (likely(need_cap <= 28u && qjs_tjit_pools_allowed(rt) && TJIT_NO_DUMP_FREE(rt))) {
        int bkt = (need_cap <= 2u)    ? 0
                  : (need_cap <= 4u)  ? 1
                  : (need_cap <= 8u)  ? 2
                  : (need_cap <= 16u) ? 3
                                      : 4;
        TJitRuntime *jrt = rt->tjit_rt;
        if (likely(jrt && jrt->enabled && !rt->malloc_state.malloc_limit)) {
            if (need_cap == 0u && sh->prop_size == 0 && sh->prop_count == 0 &&
                jrt->prom_obj_pool_n > 0) {
                JSObject *p = (JSObject *)jrt->prom_obj_pool[--jrt->prom_obj_pool_n];
                p->class_id = JS_CLASS_OBJECT;
                p->extensible = true;
                p->free_mark = 0;
                p->is_exotic = 0;
                p->fast_array = 0;
                p->is_constructor = 0;
                p->is_uncatchable_error = 0;
                p->tmp_mark = 0;
                p->is_HTMLDDA = 0;
                p->is_prototype = 0;
                p->turbo_obj_flags = 0;
                p->first_weak_ref = NULL;
                p->u.opaque = NULL;
                p->prop = NULL;
                p->shape = sh;
                JS_REF_COUNT(p) = 1;
                add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
                return JS_MKPTR(JS_TAG_OBJECT, p);
            }
            int sb = bkt;
            if (unlikely(jrt->obj_pool_n[sb] == 0 && jrt->obj_pool_ext_n[sb] == 0)) {
                int max_sb = (bkt + 2 <= 4) ? (bkt + 2) : 4;
                for (int cand = bkt + 1; cand <= max_sb; cand++) {
                    if (jrt->obj_pool_n[cand] > 0 || jrt->obj_pool_ext_n[cand] > 0) {
                        sb = cand;
                        break;
                    }
                }
            }
            if (likely(jrt->obj_pool_n[sb] > 0 || jrt->obj_pool_ext_n[sb] > 0)) {
                JSObject *p = (jrt->obj_pool_n[sb] > 0)
                                  ? (JSObject *)jrt->obj_pool[sb][--jrt->obj_pool_n[sb]]
                                  : (JSObject *)jrt->obj_pool_ext[sb][--jrt->obj_pool_ext_n[sb]];
                TJIT_ASAN_UNPOISON(p, sizeof(JSObject));
                p->class_id = JS_CLASS_OBJECT;
                p->extensible = true;
                p->free_mark = 0;
                p->is_exotic = 0;
                p->fast_array = 0;
                p->is_constructor = 0;
                p->is_uncatchable_error = 0;
                p->tmp_mark = 0;
                p->is_HTMLDDA = 0;
                p->is_prototype = 0;
                p->turbo_obj_flags &= 32u;
                p->first_weak_ref = NULL;
                p->u.opaque = NULL;
                p->shape = sh;
                int pcnt = sh->prop_count;
                for (int i = 0; i < pcnt; i++)
                    p->prop[i].u.value = JS_UNDEFINED;
                JS_REF_COUNT(p) = 1;
                add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
                return JS_MKPTR(JS_TAG_OBJECT, p);
            }
            static const uint8_t bkt_caps[5] = {2u, 4u, 8u, 16u, 28u};
            need_cap = bkt_caps[bkt];
        }
    }
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
    if (need_cap > 16u && need_cap <= (uint32_t)sh->prop_size && need_cap <= 28u) {
#else
    if (need_cap <= (uint32_t)sh->prop_size && need_cap <= 28u) {
#endif
        JSValue o = JS_NewObjectFromShape(ctx, sh, JS_CLASS_OBJECT, NULL);
        if (likely(!JS_IsException(o)) && sh->prop_count > 0) {
            JSObject *p = JS_VALUE_GET_OBJ(o);
            int pcnt = sh->prop_count;
            for (int i = 0; i < pcnt; i++)
                p->prop[i].u.value = JS_UNDEFINED;
        }
        return o;
    }
    uint8_t cap_flag = 0;
    if (need_cap > 28u && need_cap <= 32u) {
        TJitRuntime *jrt64 = rt->tjit_rt;
        if (likely(jrt64 && jrt64->enabled && qjs_tjit_pools_allowed(rt) &&
                   jrt64->obj_pool4_big_n > 0 && !rt->malloc_state.malloc_limit &&
                   TJIT_NO_DUMP_FREE(rt))) {
            JSObject *p = (JSObject *)jrt64->obj_pool4_big[--jrt64->obj_pool4_big_n];
            p->class_id = JS_CLASS_OBJECT;
            p->extensible = true;
            p->free_mark = 0;
            p->is_exotic = 0;
            p->fast_array = 0;
            p->is_constructor = 0;
            p->is_uncatchable_error = 0;
            p->tmp_mark = 0;
            p->is_HTMLDDA = 0;
            p->is_prototype = 0;
            p->turbo_obj_flags = TJIT_TURBO_CAP64;
            p->first_weak_ref = NULL;
            p->u.opaque = NULL;
            p->shape = sh;
            int pcnt = sh->prop_count;
            for (int i = 0; i < pcnt; i++)
                p->prop[i].u.value = JS_UNDEFINED;
            JS_REF_COUNT(p) = 1;
            add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
            return JS_MKPTR(JS_TAG_OBJECT, p);
        }
        need_cap = 32u;
        cap_flag = TJIT_TURBO_CAP64;
    }
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
    if (need_cap <= 16u && cap_flag == 0) {
        size_t inl_bytes = qjs_inline_property_offset(0) + (size_t)need_cap * sizeof(JSProperty);
        js_trigger_gc(rt, inl_bytes);
        JSObject *p = (JSObject *)js_malloc(ctx, inl_bytes);
        if (unlikely(!p)) {
            js_free_shape(rt, sh);
            return JS_EXCEPTION;
        }
        p->class_id = JS_CLASS_OBJECT;
        p->extensible = true;
        p->free_mark = 0;
        p->is_exotic = 0;
        p->fast_array = 0;
        p->is_constructor = 0;
        p->is_uncatchable_error = 0;
        p->tmp_mark = 0;
        p->is_HTMLDDA = 0;
        p->is_prototype = 0;
        p->turbo_obj_flags = 0;
        p->first_weak_ref = NULL;
        p->u.opaque = NULL;
        p->shape = sh;
        p->prop = qjs_inline_property_initialize(p, sh, 0, inl_bytes);
        int pcnt = sh->prop_count;
        for (int i = 0; i < pcnt; i++)
            p->prop[i].u.value = JS_UNDEFINED;
        JS_REF_COUNT(p) = 1;
        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        return JS_MKPTR(JS_TAG_OBJECT, p);
    }
#endif
    js_trigger_gc(rt, sizeof(JSObject) + sizeof(JSProperty) * need_cap);
    JSObject *p = (JSObject *)js_malloc(ctx, sizeof(JSObject));
    if (unlikely(!p)) {
        js_free_shape(rt, sh);
        return JS_EXCEPTION;
    }
    p->class_id = JS_CLASS_OBJECT;
    p->extensible = true;
    p->free_mark = 0;
    p->is_exotic = 0;
    p->fast_array = 0;
    p->is_constructor = 0;
    p->is_uncatchable_error = 0;
    p->tmp_mark = 0;
    p->is_HTMLDDA = 0;
    p->is_prototype = 0;
    p->turbo_obj_flags = cap_flag;
    p->first_weak_ref = NULL;
    p->u.opaque = NULL;
    p->shape = sh;
    p->prop = (JSProperty *)js_malloc(ctx, sizeof(JSProperty) * need_cap);
    if (unlikely(!p->prop)) {
        js_free(ctx, p);
        js_free_shape(rt, sh);
        return JS_EXCEPTION;
    }
    int pcnt = sh->prop_count;
    for (int i = 0; i < pcnt; i++)
        p->prop[i].u.value = JS_UNDEFINED;
    JS_REF_COUNT(p) = 1;
    add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    return JS_MKPTR(JS_TAG_OBJECT, p);
}

static __maybe_unused JSObject *tjit_fast_pop_bp_obj(JSContext *ctx, JSShape *fsh, int bkt_flags)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_FREE)))
        return NULL;
#endif
    if (unlikely(!jrt || !jrt->enabled || !qjs_tjit_pools_allowed(rt) ||
                 rt->malloc_state.malloc_limit != 0))
        return NULL;
    int acyclic_old = (bkt_flags >> 3) & 1;
    int bkt = bkt_flags & 7;
    static const uint8_t bkt_caps[5] = {2u, 4u, 8u, 16u, 28u};
    uint32_t acap = bkt_caps[bkt];
    if (unlikely((uint32_t)fsh->prop_size > acap))
        return NULL;
    JSObject *obj;
    if (likely(jrt->obj_pool_n[bkt] > 0)) {
        obj = (JSObject *)jrt->obj_pool[bkt][--jrt->obj_pool_n[bkt]];
        TJIT_ASAN_UNPOISON(obj, sizeof(JSObject));
    } else if (jrt->obj_pool_ext_n[bkt] > 0) {
        uint32_t ext_n = jrt->obj_pool_ext_n[bkt];
        uint32_t batch = ext_n > 2048u ? 2048u : ext_n;
        memcpy(jrt->obj_pool[bkt], &jrt->obj_pool_ext[bkt][ext_n - batch], batch * sizeof(void *));
        jrt->obj_pool_ext_n[bkt] = ext_n - batch;
        jrt->obj_pool_n[bkt] = batch - 1u;
        obj = (JSObject *)jrt->obj_pool[bkt][batch - 1u];
        TJIT_ASAN_UNPOISON(obj, sizeof(JSObject));
    } else {
        uint8_t init_tflags = 0;
        size_t need_bytes = sizeof(JSObject) + sizeof(JSProperty) * acap + 256u;
        if (unlikely(rt->malloc_state.malloc_size + need_bytes > rt->malloc_gc_threshold))
            return NULL;
#if defined(QJS_HYBRID_INLINE_PROPERTIES) && !defined(QJS_VM_INSTRUMENT)
        if (acap <= 16u) {
            size_t inl_bytes = qjs_inline_property_offset(0) + (size_t)acap * sizeof(JSProperty);
            obj = (JSObject *)js_malloc_rt(rt, inl_bytes);
            if (unlikely(!obj))
                return NULL;
            obj->turbo_obj_flags = 0;
            obj->prop = qjs_inline_property_initialize(obj, fsh, 0, inl_bytes);
            init_tflags = 32u;
        } else
#endif
        {
            obj = (JSObject *)js_malloc_rt(rt, sizeof(JSObject));
            if (unlikely(!obj))
                return NULL;
            obj->prop = (JSProperty *)js_malloc_rt(rt, sizeof(JSProperty) * acap);
            if (unlikely(!obj->prop)) {
                js_free_rt(rt, obj);
                return NULL;
            }
        }
        obj->class_id = JS_CLASS_OBJECT;
        obj->extensible = true;
        obj->free_mark = 0;
        obj->is_exotic = 0;
        obj->fast_array = 0;
        obj->is_constructor = 0;
        obj->is_uncatchable_error = 0;
        obj->tmp_mark = 0;
        obj->is_HTMLDDA = 0;
        obj->is_prototype = 0;
        obj->turbo_obj_flags = init_tflags;
        obj->first_weak_ref = NULL;
        obj->u.opaque = NULL;
    }
    obj->shape = js_dup_shape(fsh);
    JS_REF_COUNT(obj) = 1;
    if (bkt_flags & 16) {
        for (int k = 0; k < fsh->prop_count; k++)
            obj->prop[k].u.value = JS_UNDEFINED;
    }
    add_gc_object(rt, &obj->header, JS_GC_OBJ_TYPE_JS_OBJECT);
    (void)acyclic_old;
    return obj;
}

static __maybe_unused JSValue tjit_json_alloc_arr_fast(JSContext *ctx, uint32_t cnt,
                                                       const JSValue *els)
{
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    JSShape *ash = ctx->array_shape;
    if (likely(cnt <= 8u && jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && jrt->arr_pool_ctx == (void *)ctx &&
               jrt->arr_pool_n > 0 && ash != NULL && ash->is_hashed && ash->prop_count == 1 &&
               get_shape_prop(ash)[0].atom == JS_ATOM_length &&
               (get_shape_prop(ash)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                   JS_PROP_WRITABLE &&
               TJIT_NO_DUMP_FREE(rt))) {
        JSObject *p = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
        p->shape = js_dup_shape(ash);
        p->class_id = JS_CLASS_ARRAY;
        p->extensible = 1;
        p->free_mark = 0;
        p->is_exotic = 1;
        p->fast_array = 1;
        p->is_constructor = 0;
        p->is_uncatchable_error = 0;
        p->tmp_mark = 0;
        p->is_HTMLDDA = 0;
        p->is_prototype = 0;
        p->first_weak_ref = NULL;
        p->turbo_obj_flags &= 32u;
        p->u.array.u1.size = 8;
        p->u.array.count = (int)cnt;
        p->prop[0].u.value = js_int32((int32_t)cnt);
        if (cnt > 0u)
            memcpy(p->u.array.u.values, els, cnt * sizeof(JSValue));
        JS_REF_COUNT(p) = 1;
        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        return JS_MKPTR(JS_TAG_OBJECT, p);
    }
#endif
    JSValue arr = JS_NewArray(ctx);
    if (unlikely(JS_IsException(arr)))
        return JS_EXCEPTION;
    if (cnt > 0u) {
        JSObject *ap = JS_VALUE_GET_OBJ(arr);
        JSValue *vbuf = (JSValue *)js_malloc(ctx, sizeof(JSValue) * cnt);
        if (unlikely(!vbuf)) {
            JS_FreeValue(ctx, arr);
            return JS_EXCEPTION;
        }
        memcpy(vbuf, els, sizeof(JSValue) * cnt);
        ap->u.array.u.values = vbuf;
        ap->u.array.u1.size = (int)cnt;
        ap->u.array.count = (int)cnt;
        ap->prop[0].u.value = js_int32((int32_t)cnt);
    }
    return arr;
}

static inline uint8_t tjit_objlit_classify_bkt(const JSShape *sh)
{
    uint32_t psz = (uint32_t)sh->prop_size;
    if (psz == 0u && sh->prop_count == 0)
        return 0u;
    if (psz > 28u)
        return 0xffu;
    if (psz <= 2u)
        return 1u;
    if (psz <= 4u)
        return 2u;
    if (psz <= 8u)
        return 3u;
    if (psz <= 16u)
        return 4u;
    return 5u;
}

typedef struct TJitObjLitFieldSpec {
    uint8_t kind;   /* 0=imm_val, 1=loc, 2=arg */
    uint8_t is_ref; /* 1=JS_TAG_STRING cpool entry */
    uint16_t slot;
    int32_t tag;
    uint64_t bits;
} TJitObjLitFieldSpec;

static inline int tjit_decode_objlit_pure_push(const JSFunctionBytecode *b, const uint8_t *bc,
                                               uint32_t fp, uint32_t fe, TJitObjLitFieldSpec *out)
{
    int op = bc[fp];
    int sz = tc_opcode_size(op);
    if (sz <= 0 || fp + (uint32_t)sz != fe)
        return 0;
    memset(out, 0, sizeof(*out));
    if (op >= OP_push_minus1 && op <= OP_push_7) {
        out->kind = 0;
        out->tag = JS_TAG_INT;
        out->bits = (uint32_t)(int32_t)(op - OP_push_0);
        return 1;
    }
    if (op == OP_push_i8) {
        out->kind = 0;
        out->tag = JS_TAG_INT;
        out->bits = (uint32_t)(int32_t)(int8_t)bc[fp + 1];
        return 1;
    }
    if (op == OP_push_i16) {
        out->kind = 0;
        out->tag = JS_TAG_INT;
        out->bits = (uint32_t)(int32_t)(int16_t)get_u16(bc + fp + 1);
        return 1;
    }
    if (op == OP_push_i32) {
        out->kind = 0;
        out->tag = JS_TAG_INT;
        out->bits = get_u32(bc + fp + 1);
        return 1;
    }
    if (op == OP_push_false || op == OP_push_true) {
        out->kind = 0;
        out->tag = JS_TAG_BOOL;
        out->bits = (op == OP_push_true) ? 1u : 0u;
        return 1;
    }
    if (op == OP_undefined) {
        out->kind = 0;
        out->tag = JS_TAG_UNDEFINED;
        out->bits = 0u;
        return 1;
    }
    if (op == OP_null) {
        out->kind = 0;
        out->tag = JS_TAG_NULL;
        out->bits = 0u;
        return 1;
    }
    if ((op == OP_push_const8 || op == OP_push_const) && b && b->cpool) {
        uint32_t ci = (op == OP_push_const8) ? bc[fp + 1] : get_u32(bc + fp + 1);
        if (ci < (uint32_t)b->cpool_count) {
            JSValue cv = b->cpool[ci];
            int32_t ctag = JS_VALUE_GET_TAG(cv);
            if (ctag == JS_TAG_INT || ctag == JS_TAG_BOOL) {
                out->kind = 0;
                out->tag = ctag;
                out->bits = (uint32_t)JS_VALUE_GET_INT(cv);
                return 1;
            }
            if (ctag == JS_TAG_NULL || ctag == JS_TAG_UNDEFINED) {
                out->kind = 0;
                out->tag = ctag;
                out->bits = 0u;
                return 1;
            }
            if (ctag == JS_TAG_FLOAT64) {
                JSFloat64Union fu;
                fu.d = JS_VALUE_GET_FLOAT64(cv);
                out->kind = 0;
                out->tag = JS_TAG_FLOAT64;
                out->bits = fu.u64;
                return 1;
            }
            if (ctag == JS_TAG_STRING) {
                out->kind = 0;
                out->is_ref = 1;
                out->tag = JS_TAG_STRING;
                out->bits = (uint64_t)(uintptr_t)JS_VALUE_GET_STRING(cv);
                return 1;
            }
        }
        return 0;
    }
    if ((op >= OP_get_loc0 && op <= OP_get_loc3) || op == OP_get_loc8 || op == OP_get_loc) {
        uint32_t idx = (op == OP_get_loc8)  ? bc[fp + 1]
                       : (op == OP_get_loc) ? get_u16(bc + fp + 1)
                                            : (uint32_t)(op - OP_get_loc0);
        if (b && idx < (uint32_t)b->var_count) {
            out->kind = 1;
            out->slot = (uint16_t)idx;
            return 1;
        }
        return 0;
    }
    if ((op >= OP_get_arg0 && op <= OP_get_arg3) || op == OP_get_arg) {
        uint32_t idx = (op == OP_get_arg) ? get_u16(bc + fp + 1) : (uint32_t)(op - OP_get_arg0);
        if (b && idx < (uint32_t)b->arg_count) {
            out->kind = 2;
            out->slot = (uint16_t)idx;
            return 1;
        }
        return 0;
    }
    return 0;
}

static __maybe_unused int tjit_slow_define_field(TJitState *st, uint32_t atom);

static int tjit_fill_fused_objlit_fields(TJitState *st, const TJitObjLitSite *site)
{
    JSContext *ctx = st->ctx;
    const JSFunctionBytecode *b = st->b;
    const uint8_t *bc = b->byte_code_buf;
    uint32_t p = (uint32_t)(st->pc - bc) + 1u;
    for (uint32_t k = 0; k < site->count; k++) {
        int fop = bc[p];
        int fsz = tc_opcode_size(fop);
        uint32_t def_pc = p + (uint32_t)fsz;
        TJitObjLitFieldSpec fs;
        memset(&fs, 0, sizeof(fs));
        (void)tjit_decode_objlit_pure_push(b, bc, p, def_pc, &fs);
        JSValue fv;
        if (fs.kind == 1) {
            fv = JS_DupValue(ctx, st->var_buf[fs.slot]);
        } else if (fs.kind == 2) {
            fv = JS_DupValue(ctx, st->arg_buf[fs.slot]);
        } else if (fs.is_ref) {
            JSString *sp = (JSString *)(uintptr_t)fs.bits;
            JS_REF_COUNT(sp)++;
            fv = JS_MKPTR(JS_TAG_STRING, sp);
        } else if (fs.tag == JS_TAG_FLOAT64) {
            JSFloat64Union fu;
            fu.u64 = fs.bits;
            fv = __JS_NewFloat64(fu.d);
        } else {
            fv = JS_MKVAL(fs.tag, (int32_t)fs.bits);
        }
        if (likely(JS_VALUE_GET_TAG(st->sp[-1]) == JS_TAG_OBJECT && site->shape != NULL &&
                   JS_VALUE_GET_OBJ(st->sp[-1])->shape == site->shape)) {
            JS_VALUE_GET_OBJ(st->sp[-1])->prop[k].u.value = fv;
        } else {
            *st->sp++ = fv;
            st->pc = (uint8_t *)(bc + def_pc);
            if (unlikely(tjit_slow_define_field(st, get_u32(bc + def_pc + 1u))))
                return 1;
        }
        p = def_pc + 5u;
    }
    return 0;
}

static __maybe_unused int tjit_fast_objlit_alloc(TJitState *st, TJitObjLitSite *site)
{
    JSContext *ctx = st->ctx;
#ifdef QJS_PROPERTY_IC
    static const uint32_t kBktCap[6] = {0u, 2u, 4u, 8u, 16u, 28u};
    JSShape *sh = site->shape;
    if (likely(sh != NULL && site->realm == ctx &&
               JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_OBJECT]) == JS_TAG_OBJECT &&
               JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) == site->proto)) {
        js_property_ic_acquire_shape_ref(sh);
        uint32_t alloc_cap = (uint32_t)sh->prop_size;
        if (site->count == 0u && site->pool_bkt >= 1u && site->pool_bkt <= 5u &&
            kBktCap[site->pool_bkt] > alloc_cap)
            alloc_cap = kBktCap[site->pool_bkt];
        JSValue o = tjit_alloc_object_with_cap(ctx, sh, alloc_cap);
        if (unlikely(JS_IsException(o))) {
            tjit_ensure_leaf_sf_pc(st, 1);
            return 1;
        }
        *st->sp++ = o;
        return site->fused_all_pure ? tjit_fill_fused_objlit_fields(st, site) : 0;
    }
    if (!sh && JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_OBJECT]) == JS_TAG_OBJECT) {
        uint32_t n = site->count;
        JSObject *oproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
        if (n == 0u) {
            JSShape *esh = find_hashed_shape_proto(ctx->rt, oproto);
            if (likely(esh != NULL && (esh->is_hashed & 1u) && esh->prop_count == 0 &&
                       !esh->deleted_prop_count && esh->proto == oproto &&
                       js_property_ic_shape_refs(esh) < JS_IC_MAX_SHAPE_REFS)) {
                if (oproto)
                    oproto->is_prototype = true;
                uint8_t want_bkt = site->pool_bkt;
                if (want_bkt == 0u || want_bkt > 5u)
                    want_bkt = tjit_objlit_classify_bkt(esh);
                site->pool_bkt = want_bkt;
                site->realm = ctx;
                site->proto = oproto;
                site->shape = js_dup_shape(esh);
                js_property_ic_set_shape_refs(esh, js_property_ic_shape_refs(esh) + 1);
                js_property_ic_acquire_shape_ref(esh);
                uint32_t alloc_cap = (want_bkt >= 1u && want_bkt <= 5u) ? kBktCap[want_bkt]
                                                                        : (uint32_t)esh->prop_size;
                JSValue o = tjit_alloc_object_with_cap(ctx, esh, alloc_cap);
                if (unlikely(JS_IsException(o))) {
                    tjit_ensure_leaf_sf_pc(st, 1);
                    return 1;
                }
                *st->sp++ = o;
                return 0;
            }
        }
        JSShape *esh0 = (n > 0u) ? find_hashed_shape_proto(ctx->rt, oproto) : NULL;
        JSValue o = (esh0 != NULL) ? tjit_alloc_object_with_cap(ctx, js_dup_shape(esh0), n)
                                   : JS_NewObject(ctx);
        if (unlikely(JS_IsException(o))) {
            tjit_ensure_leaf_sf_pc(st, 1);
            return 1;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (unlikely(JS_DefinePropertyValue(ctx, o, (JSAtom)site->atoms[i], JS_UNDEFINED,
                                                JS_PROP_C_W_E) < 0)) {
                JS_FreeValue(ctx, o);
                tjit_ensure_leaf_sf_pc(st, 1);
                return 1;
            }
        }
        JSObject *p = JS_VALUE_GET_OBJ(o);
        JSShape *nsh = p->shape;
        if (likely(!p->is_exotic && p->extensible && !p->is_prototype && (nsh->is_hashed & 1u) &&
                   nsh->prop_count == (int)n && !nsh->deleted_prop_count &&
                   nsh->proto == JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]) &&
                   js_property_ic_shape_refs(nsh) < JS_IC_MAX_SHAPE_REFS)) {
            if (nsh->proto)
                nsh->proto->is_prototype = true;
            site->pool_bkt = tjit_objlit_classify_bkt(nsh);
            site->realm = ctx;
            site->proto = nsh->proto;
            site->shape = js_dup_shape(nsh);
            js_property_ic_set_shape_refs(nsh, js_property_ic_shape_refs(nsh) + 1);
            if (n > 0u && ctx->rt->tjit_rt)
                ctx->rt->tjit_rt->norm_sh_cache[TJIT_NORM_SH_SLOT(nsh)] = nsh;
        }
        *st->sp++ = o;
        return site->fused_all_pure ? tjit_fill_fused_objlit_fields(st, site) : 0;
    }
#endif
    JSValue o = JS_NewObject(ctx);
    if (unlikely(JS_IsException(o))) {
        tjit_ensure_leaf_sf_pc(st, 1);
        return 1;
    }
    *st->sp++ = o;
    return site->fused_all_pure ? tjit_fill_fused_objlit_fields(st, site) : 0;
}

static __maybe_unused uint8_t *tjit_ensure_objlit_alloc_stub(TJitRuntime *jrt)
{
/* A64_GUARD_SINGLE_STUB */
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    if (jrt->objlit_alloc_stub)
        return jrt->objlit_alloc_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t nozero_entry_lbl = tb_new_label(c), common_entry_lbl = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);
    int32_t b0 = tb_new_label(c), have_bkt = tb_new_label(c);
    int32_t try_ext = tb_new_label(c), popped = tb_new_label(c), clr_lp = tb_new_label(c),
            clr_dn = tb_new_label(c);

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    size_t ext_boff = tjit_bf_layout()->obj_ext_off, f32_boff = tjit_bf_layout()->obj_tflags32_off;
    uint8_t ext_bval = tjit_bf_layout()->obj_ext_mask,
            f32_bmask = tjit_bf_layout()->obj_tflags32_mask;

    /* Entry 1 (`objlit_alloc_stub`): clears prop[0..prop_count-1] to JS_UNDEFINED */
    x_arch_entry(c);
    x_xor32_rr(c, X_RDX, X_RDX);
    x_jmp(c, common_entry_lbl);

    /* Entry 2 (`objlit_alloc_nozero_stub`): caller atomically fills all prop[0..count-1] via returned R8 = p->prop */
    tb_bind(c, nozero_entry_lbl);
    x_arch_entry(c);
    x_mov_ri32(c, X_RDX, 2);

    tb_bind(c, common_entry_lbl);
    /* Inputs: R12 = ctx, R13 = sp, RSI = TJitObjLitSite *site, EDX = 0 or 2 */
    x_mov_rm(c, X_RCX, X_RSI, offsetof(TJitObjLitSite, shape));
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_RSI, offsetof(TJitObjLitSite, realm), X_R12);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, class_proto));
    x_cmp32_mi(c, X_RAX, (int32_t)(JS_CLASS_OBJECT * sizeof(JSValue) + 8), JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RAX, X_RAX, (int32_t)(JS_CLASS_OBJECT * sizeof(JSValue)));
    x_cmp64_mr(c, X_RSI, offsetof(TJitObjLitSite, proto), X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    if (jrt->owner_rt)
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_R8, X_R12, offsetof(JSContext, rt));
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, fast_pool_ok), 0);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mi32(c, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);

    /* AD3: O(1) precomputed site->pool_bkt (0=prom_obj_pool, 1..5=obj_pool[0..4]); pack (nozero|is_acyclic) into ESI */
    int32_t popped_zero_lbl = tb_new_label(c), not_zero_lbl = tb_new_label(c);
    x_movzx8_rm(c, X_RDI, X_RSI, offsetof(TJitObjLitSite, pool_bkt));
    x_movzx8_rm(c, X_RSI, X_RSI, offsetof(TJitObjLitSite, is_acyclic));
    x_or32_rr(c, X_RSI, X_RDX);
    x_test32_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_NE, not_zero_lbl);
    x_mov32_rm(c, X_RDX, X_R9, offsetof(TJitRuntime, prom_obj_pool_n));
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_E, b0);
    x_sub32_ri(c, X_RDX, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, prom_obj_pool_n), X_RDX);
    x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, prom_obj_pool));
    x_mov_rm_idx(c, X_RAX, X_R11, X_RDX, 3, 0);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, prop), 0);
    x_jmp(c, popped_zero_lbl);

    tb_bind(c, not_zero_lbl);
    x_cmp32_ri(c, X_RDI, 5);
    x_jcc(c, X_CC_A, miss_lbl);
    x_lea(c, X_RAX, X_RDI, -1);
    x_jmp(c, have_bkt);
    tb_bind(c, b0);
    x_xor32_rr(c, X_RAX, X_RAX);
    tb_bind(c, have_bkt);
    int32_t pop_bkt_lp = tb_new_label(c);
    x_xor32_rr(c, X_RDX, X_RDX);
    tb_bind(c, pop_bkt_lp);
    x_mov32_rr(c, X_R10, X_RAX);
    x_shl64_ri(c, X_R10, 2);
    x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool_n));
    x_add64_rr(c, X_R11, X_R10);
    x_mov32_rm(c, X_RDI, X_R11, 0);
    x_test32_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, try_ext);
    x_sub32_ri(c, X_RDI, 1);
    x_mov32_mr(c, X_R11, 0, X_RDI);
    x_shl64_ri(c, X_RAX, 14);
    x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool));
    x_add64_rr(c, X_R11, X_RAX);
    x_mov_rm_idx(c, X_RAX, X_R11, X_RDI, 3, 0);
    x_jmp(c, popped);

    tb_bind(c, try_ext);
    x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, obj_pool_ext_n));
    x_add64_rr(c, X_R11, X_R10);
    x_mov32_rm(c, X_RDI, X_R11, 0);
    x_test32_rr(c, X_RDI, X_RDI);
    int32_t got_ext = tb_new_label(c);
    x_jcc(c, X_CC_NE, got_ext);
    x_cmp32_ri(c, X_RAX, 4);
    x_jcc(c, X_CC_AE, miss_lbl);
    x_cmp32_ri(c, X_RDX, 2);
    x_jcc(c, X_CC_AE, miss_lbl);
    x_add32_ri(c, X_RAX, 1);
    x_add32_ri(c, X_RDX, 1);
    x_jmp(c, pop_bkt_lp);
    tb_bind(c, got_ext);
    x_sub32_ri(c, X_RDI, 1);
    x_mov32_mr(c, X_R11, 0, X_RDI);
    x_mov_rm_idx(c, X_R11, X_R9, X_RAX, 3, offsetof(TJitRuntime, obj_pool_ext));
    x_mov_rm_idx(c, X_RAX, X_R11, X_RDI, 3, 0);

    int32_t fix_pw_lbl = tb_new_label(c), pw_done_lbl = tb_new_label(c);
    int32_t clr_many_lbl = tb_new_label(c), clr_tail = tb_new_label(c);
    tb_bind(c, popped);
    tb_bind(c, popped_zero_lbl);
    x_test8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_NE, fix_pw_lbl);
    tb_bind(c, pw_done_lbl);
    x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
    x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 1);
    x_mov8_mi(c, X_RAX, (int32_t)ext_boff, ext_bval);
    x_and8_mi(c, X_RAX, (int32_t)f32_boff, f32_bmask);
    x_mov16_mi(c, X_RAX, offsetof(JSObject, class_id), JS_CLASS_OBJECT);
    x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_RAX, offsetof(JSObject, shape), X_RCX);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, first_weak_ref), 0);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, u.opaque), 0);

    x_mov_rm(c, X_R9, X_RAX, offsetof(JSObject, prop));
    x_test32_ri(c, X_RSI, 2);
    x_jcc(c, X_CC_NE, clr_dn);
    x_mov32_rm(c, X_RDI, X_RCX, offsetof(JSShape, prop_count));
    x_test32_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, clr_dn);
    x_mov_ri32(c, X_RCX, JS_TAG_UNDEFINED);
    x_movd_xr(c, 0, X_RCX);
    x_pshufd(c, 0, 0, 0xcf);
    x_cmp32_ri(c, X_RDI, 4);
    x_jcc(c, X_CC_A, clr_many_lbl);
    x_movdqu_mr(c, X_R9, 0, 0);
    x_cmp32_ri(c, X_RDI, 1);
    x_jcc(c, X_CC_E, clr_dn);
    x_movdqu_mr(c, X_R9, 16, 0);
    x_cmp32_ri(c, X_RDI, 2);
    x_jcc(c, X_CC_E, clr_dn);
    x_movdqu_mr(c, X_R9, 32, 0);
    x_cmp32_ri(c, X_RDI, 3);
    x_jcc(c, X_CC_E, clr_dn);
    x_movdqu_mr(c, X_R9, 48, 0);
    tb_bind(c, clr_dn);

    x_lea(c, X_RDI, X_R8, offsetof(JSRuntime, gc_obj_list));
    x_mov_rm(c, X_RDX, X_RDI, offsetof(struct list_head, prev));
    x_mov_mr(c, X_RAX, offsetof(struct list_head, next), X_RDI);
    x_mov_mr(c, X_RAX, offsetof(struct list_head, prev), X_RDX);
    x_mov_mr(c, X_RDX, offsetof(struct list_head, next), X_RAX);
    x_mov_mr(c, X_RDI, offsetof(struct list_head, prev), X_RAX);

    x_mov_mr(c, X_R13, 0, X_RAX);
    x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
    x_add64_ri(c, X_R13, 16);
    x_mov_rr(c, X_R8, X_R9); /* Return R8 = p->prop for zero-check fused OP_define_field stores */
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, fix_pw_lbl);
    x_and8_mi(c, X_RCX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
    x_mov_rm(c, X_RDX, X_RCX, offsetof(JSShape, proto));
    x_add32_mi(c, X_RDX, TJIT_RC_OFF, 1);
    x_jmp(c, pw_done_lbl);

    tb_bind(c, clr_many_lbl);
    x_movdqu_mr(c, X_R9, 0, 0);
    x_movdqu_mr(c, X_R9, 16, 0);
    x_movdqu_mr(c, X_R9, 32, 0);
    x_movdqu_mr(c, X_R9, 48, 0);
    x_lea(c, X_RDX, X_R9, 64);
    x_sub32_ri(c, X_RDI, 4);
    x_cmp32_ri(c, X_RDI, 2);
    x_jcc(c, X_CC_B, clr_tail);
    tb_bind(c, clr_lp);
    x_movdqu_mr(c, X_RDX, 0, 0);
    x_movdqu_mr(c, X_RDX, 16, 0);
    x_add64_ri(c, X_RDX, 32);
    x_sub32_ri(c, X_RDI, 2);
    x_cmp32_ri(c, X_RDI, 2);
    x_jcc(c, X_CC_AE, clr_lp);
    x_test32_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, clr_dn);
    tb_bind(c, clr_tail);
    x_movdqu_mr(c, X_RDX, 0, 0);
    x_jmp(c, clr_dn);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "objlit_alloc_stub");
    if (rx) {
        jrt->objlit_alloc_stub = rx;
        jrt->objlit_alloc_nozero_stub = rx + buf.labels[nozero_entry_lbl];
    }
    tb_free(&buf);
    return rx;
#else
    return NULL;
#endif
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused uint8_t *tjit_ensure_array_from_small_stub(TJitRuntime *jrt)
{
/* A64_GUARD_SINGLE_STUB */
#ifdef __x86_64__
    if (!jrt)
        return NULL;
    if (jrt->array_from_small_stub)
        return jrt->array_from_small_stub;
#if defined(QJS_PROPERTY_IC) && !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) &&  \
    !defined(ENABLE_DUMPS) && !defined(QJS_DEBUGGER)
    const TJitBitfieldLayout *bf = tjit_bf_layout();
    if (bf->obj_exotic_off != bf->obj_ext_off || bf->obj_fast_arr_off != bf->obj_ext_off)
        return NULL;
    uint8_t arr_ext_bval =
        (uint8_t)(bf->obj_ext_mask | bf->obj_exotic_mask | bf->obj_fast_arr_mask);
    size_t ext_boff = bf->obj_ext_off;
    size_t f32_boff = bf->obj_tflags32_off;
    uint8_t f32_bmask = bf->obj_tflags32_mask;

    JSMallocBlockHeader dh;
    memset(&dh, 0, sizeof(dh));
    dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
    int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                          (int32_t)offsetof(JSMallocBlockHeader, user_data);
    uint8_t gc_byte_val = ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t miss_lbl = tb_new_label(c);
    int32_t fix_pw_lbl = tb_new_label(c), pw_done_lbl = tb_new_label(c);
    int32_t push_arr_lbl = tb_new_label(c);

    /* Inputs: R12 = ctx, R13 = sp, ESI = argc (0..4) */
    x_arch_entry(c);
    if (jrt->owner_rt)
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)jrt->owner_rt);
    else
        x_mov_rm(c, X_R8, X_R12, offsetof(JSContext, rt));
    x_cmp8_mi(c, X_R8, offsetof(JSRuntime, fast_pool_ok), 0);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mi32(c, X_R8, offsetof(JSRuntime, malloc_state.malloc_limit), 0);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)jrt);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, arr_pool_ctx), X_R12);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, array_shape));
    x_test64_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_cmp64_mr(c, X_R9, offsetof(TJitRuntime, arr_pool_ash), X_RCX);
    x_jcc(c, X_CC_NE, miss_lbl);

    x_mov32_rm(c, X_RDX, X_R9, offsetof(TJitRuntime, arr_pool_n));
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_E, miss_lbl);
    x_sub32_ri(c, X_RDX, 1);
    x_mov32_mr(c, X_R9, offsetof(TJitRuntime, arr_pool_n), X_RDX);
    x_lea(c, X_R11, X_R9, offsetof(TJitRuntime, arr_pool));
    x_mov_rm_idx(c, X_RAX, X_R11, X_RDX, 3, 0);

    x_test8_mi(c, X_RCX, offsetof(JSShape, is_hashed), JS_IC_PROTO_WEAK);
    x_jcc(c, X_CC_NE, fix_pw_lbl);
    tb_bind(c, pw_done_lbl);

    x_mov8_mi(c, X_RAX, gc_byte_off, gc_byte_val);
    x_mov32_mi32(c, X_RAX, TJIT_RC_OFF, 1);
    x_mov8_mi(c, X_RAX, (int32_t)ext_boff, arr_ext_bval);
    x_and8_mi(c, X_RAX, (int32_t)f32_boff, f32_bmask);
    x_mov16_mi(c, X_RAX, offsetof(JSObject, class_id), JS_CLASS_ARRAY);
    x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_RAX, offsetof(JSObject, shape), X_RCX);
    x_mov_mi32(c, X_RAX, offsetof(JSObject, first_weak_ref), 0);
    x_mov32_mr(c, X_RAX, offsetof(JSObject, u.array.count), X_RSI);

    /* p->prop[0].u.value = js_int32(argc) */
    x_mov_rm(c, X_R10, X_RAX, offsetof(JSObject, prop));
    x_mov_mr(c, X_R10, (int32_t)offsetof(JSProperty, u.value), X_RSI);
    x_mov_mi32(c, X_R10, (int32_t)(offsetof(JSProperty, u.value) + 8), JS_TAG_INT);

    /* Link into rt->gc_obj_list tail */
    x_lea(c, X_RDI, X_R8, offsetof(JSRuntime, gc_obj_list));
    x_mov_rm(c, X_RDX, X_RDI, offsetof(struct list_head, prev));
    x_mov_mr(c, X_RAX, offsetof(struct list_head, next), X_RDI);
    x_mov_mr(c, X_RAX, offsetof(struct list_head, prev), X_RDX);
    x_mov_mr(c, X_RDX, offsetof(struct list_head, next), X_RAX);
    x_mov_mr(c, X_RDI, offsetof(struct list_head, prev), X_RAX);

    /* Copy argc (0..4) elements from [R13 - argc*16] to p->u.array.u.values */
    x_test32_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, push_arr_lbl);
    x_mov32_rr(c, X_R10, X_RSI);
    x_shl64_ri(c, X_R10, 4);
    x_sub64_rr(c, X_R13, X_R10);
    x_mov_rm(c, X_R11, X_RAX, offsetof(JSObject, u.array.u.values));
    x_movdqu_rm(c, 0, X_R13, 0);
    x_movdqu_mr(c, X_R11, 0, 0);
    x_cmp32_ri(c, X_RSI, 1);
    x_jcc(c, X_CC_E, push_arr_lbl);
    x_movdqu_rm(c, 0, X_R13, 16);
    x_movdqu_mr(c, X_R11, 16, 0);
    x_cmp32_ri(c, X_RSI, 2);
    x_jcc(c, X_CC_E, push_arr_lbl);
    x_movdqu_rm(c, 0, X_R13, 32);
    x_movdqu_mr(c, X_R11, 32, 0);
    x_cmp32_ri(c, X_RSI, 3);
    x_jcc(c, X_CC_E, push_arr_lbl);
    x_movdqu_rm(c, 0, X_R13, 48);
    x_movdqu_mr(c, X_R11, 48, 0);

    tb_bind(c, push_arr_lbl);
    x_mov_mr(c, X_R13, 0, X_RAX);
    x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
    x_add64_ri(c, X_R13, 16);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, fix_pw_lbl);
    x_and8_mi(c, X_RCX, offsetof(JSShape, is_hashed), (uint8_t)~JS_IC_PROTO_WEAK);
    x_mov_rm(c, X_RDX, X_RCX, offsetof(JSShape, proto));
    x_add32_mi(c, X_RDX, TJIT_RC_OFF, 1);
    x_jmp(c, pw_done_lbl);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "array_from_small_stub");
    if (rx)
        jrt->array_from_small_stub = rx;
    tb_free(&buf);
    return rx;
#else
    return NULL;
#endif
#else
    (void)jrt;
    return NULL;
#endif
}

static __maybe_unused int tjit_slow_object(TJitState *st, uint32_t pre_cap)
{
    JSContext *ctx = st->ctx;
    JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
    JSShape *sh = find_hashed_shape_proto(ctx->rt, proto);
    JSValue o;
    if (likely(sh != NULL)) {
        o = tjit_alloc_object_with_cap(ctx, js_dup_shape(sh), pre_cap);
    } else {
        o = JS_NewObject(ctx);
    }
    if (unlikely(JS_IsException(o))) {
        tjit_ensure_leaf_sf_pc(st, 1);
        return 1;
    }
    *st->sp++ = o;
    return 0;
}

static __maybe_unused int tjit_slow_define_field(TJitState *st, uint32_t atom)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    JSValue *sp = st->sp;
    JSValue obj = sp[-2];
    JSValue val = sp[-1];
    if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(obj);
        JSShape *sh = p->shape;
        if (likely(!p->is_exotic && p->extensible && !p->is_prototype && sh->is_hashed &&
                   !sh->deleted_prop_count && !__JS_AtomIsTaggedInt((JSAtom)atom))) {
            TJitRuntime *jrt = rt->tjit_rt;
            if (likely(jrt && jrt->mega_trans_cache && rt->property_ic_epoch != 0)) {
                TJitMegaTransEntry *tc = (TJitMegaTransEntry *)jrt->mega_trans_cache;
                uint32_t tidx = (uint32_t)((((uintptr_t)sh >> 5) ^ (atom * 0x9e3779b1u)) &
                                           (TJIT_MEGA_TRANS_SIZE - 1u));
                TJitMegaTransEntry *te = &tc[tidx];
                if (likely(te->old_shape == (void *)sh && te->atom == atom &&
                           te->epoch == rt->property_ic_epoch)) {
                    JSShape *new_sh = (JSShape *)te->new_shape;
                    if (new_sh->prop_size != sh->prop_size) {
                        size_t need = sizeof(p->prop[0]) * (size_t)new_sh->prop_size;
                        if (tjit_obj_prop_usable_bytes(rt, p) < need) {
                            JSProperty *new_prop = tjit_realloc_obj_prop(ctx, p, need);
                            if (unlikely(!new_prop))
                                goto slow;
                            p->prop = new_prop;
                        }
                    }
                    p->prop[te->slot].u.value = val;
                    p->shape = js_dup_shape(new_sh);
                    js_free_shape(rt, sh);
                    st->sp = sp - 1;
                    return 0;
                }
            }
            JSProperty *pr = NULL;
            if (likely(sh->prop_count == 0 || !find_own_property(&pr, p, (JSAtom)atom))) {
                JSShape *new_sh = find_hashed_shape_prop(rt, sh, (JSAtom)atom, JS_PROP_C_W_E);
                if (likely(new_sh != NULL && new_sh->prop_count == sh->prop_count + 1)) {
                    if (new_sh->prop_size != sh->prop_size) {
                        size_t need = sizeof(p->prop[0]) * (size_t)new_sh->prop_size;
                        if (tjit_obj_prop_usable_bytes(rt, p) < need) {
                            JSProperty *new_prop = tjit_realloc_obj_prop(ctx, p, need);
                            if (unlikely(!new_prop))
                                goto slow;
                            p->prop = new_prop;
                        }
                    }
                    if (likely(jrt != NULL))
                        tjit_record_mega_trans(rt, jrt, sh, new_sh, atom);
                    p->prop[new_sh->prop_count - 1].u.value = val;
                    p->shape = js_dup_shape(new_sh);
                    js_free_shape(rt, sh);
                    st->sp = sp - 1;
                    return 0;
                }
            }
        }
    }
slow:
    tjit_ensure_leaf_sf_pc(st, 5);
    int ret = JS_DefinePropertyValue(ctx, obj, (JSAtom)atom, val, JS_PROP_C_W_E | JS_PROP_THROW);
    st->sp = sp - 1;
    if (unlikely(ret < 0)) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    return 0;
}

static __maybe_unused int tjit_slow_array_from(TJitState *st, int argc)
{
    JSContext *ctx = st->ctx;
    JSRuntime *rt = ctx->rt;
    JSValue *sp = st->sp;
    JSValue *base = sp - argc;
    TJitRuntime *jrt = rt->tjit_rt;
    JSShape *ash = ctx->array_shape;
    if (likely((uint32_t)argc <= 16u && jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && TJIT_NO_DUMP_FREE(rt) && ash != NULL &&
               ash->is_hashed && ash->prop_count == 1 &&
               get_shape_prop(ash)[0].atom == JS_ATOM_length &&
               (get_shape_prop(ash)[0].flags & (JS_PROP_TMASK | JS_PROP_WRITABLE)) ==
                   JS_PROP_WRITABLE)) {
        if (unlikely(jrt->arr_pool_ctx != (void *)ctx)) {
            while (jrt->arr_pool_n > 0) {
                JSObject *oldp = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
                js_free_rt(rt, oldp->u.array.u.values);
                if (!tjit_obj_inline_prop_current(oldp))
                    js_free_rt(rt, oldp->prop);
                js_free_rt(rt, oldp);
            }
            jrt->arr_pool_ctx = ctx;
            jrt->arr_pool_ash = NULL;
        }
        jrt->arr_pool_ash = ash;
        JSObject *p = NULL;
        int from_arr_pool = 0;
        int alloc_cap = (argc <= 8) ? 8 : 16;
        if (likely(jrt->arr_pool_n > 0 &&
                   (argc <= 8 ||
                    ((JSObject *)jrt->arr_pool[jrt->arr_pool_n - 1u])->u.array.u1.size >= argc))) {
            p = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
            p->shape = js_dup_shape(ash);
            from_arr_pool = 1;
        } else {
            size_t need_b = sizeof(JSObject) +
                            sizeof(JSProperty) * (ash->prop_size ? ash->prop_size : 1) +
                            (size_t)alloc_cap * sizeof(JSValue);
            if (unlikely(rt->malloc_state.malloc_size + need_b + 128u > rt->malloc_gc_threshold))
                js_trigger_gc(rt, need_b);
            p = (JSObject *)js_malloc(ctx, sizeof(JSObject));
            if (unlikely(!p))
                goto slow_arr_fb;
            p->prop = (JSProperty *)js_malloc(ctx, sizeof(JSProperty) *
                                                       (ash->prop_size ? ash->prop_size : 1));
            if (unlikely(!p->prop)) {
                js_free(ctx, p);
                goto slow_arr_fb;
            }
            p->u.array.u.values = (JSValue *)js_malloc(ctx, (size_t)alloc_cap * sizeof(JSValue));
            if (unlikely(!p->u.array.u.values)) {
                js_free(ctx, p->prop);
                js_free(ctx, p);
                goto slow_arr_fb;
            }
            p->shape = js_dup_shape(ash);
        }
        p->class_id = JS_CLASS_ARRAY;
        p->extensible = true;
        p->free_mark = 0;
        p->is_exotic = 1;
        p->fast_array = 1;
        p->is_constructor = 0;
        p->is_uncatchable_error = 0;
        p->tmp_mark = 0;
        p->is_HTMLDDA = 0;
        p->is_prototype = 0;
        p->turbo_obj_flags = from_arr_pool ? (p->turbo_obj_flags & 32u) : 0;
        p->first_weak_ref = NULL;
        if (!from_arr_pool)
            p->u.array.u1.size = alloc_cap;
        p->u.array.count = (uint32_t)argc;
        p->prop[0].u.value = js_int32(argc);
        if (argc > 0)
            memcpy(p->u.array.u.values, base, (size_t)argc * sizeof(JSValue));
        JS_REF_COUNT(p) = 1;
        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        base[0] = JS_MKPTR(JS_TAG_OBJECT, p);
        st->sp = base + 1;
        return 0;
    }
slow_arr_fb:
    tjit_ensure_leaf_sf_pc(st, 3);
    JSValue arr = JS_NewArrayFrom(ctx, argc, base);
    st->sp = base;
    if (unlikely(JS_IsException(arr)))
        return 1;
    base[0] = arr;
    st->sp = base + 1;
    return 0;
}

static __maybe_unused int tjit_slow_get_var_ref(TJitState *st, int idx)
{
    JSValue val = JS_DupValue(st->ctx, *st->var_refs[idx]->pvalue);
    *st->sp++ = val;
    return 0;
}

static __maybe_unused int tjit_slow_put_var_ref(TJitState *st, int idx, int is_set)
{
    JSValue *sp = st->sp;
    JSValue val = is_set ? JS_DupValue(st->ctx, sp[-1]) : sp[-1];
    if (!is_set)
        st->sp = sp - 1;
    JS_FreeValue(st->ctx, *st->var_refs[idx]->pvalue);
    *st->var_refs[idx]->pvalue = val;
    return 0;
}

static __maybe_unused int tjit_slow_lnot(TJitState *st)
{
    JSValue *sp = st->sp;
    int r = JS_ToBoolFree(st->ctx, sp[-1]);
    sp[-1] = JS_NewBool(st->ctx, !r);
    return 0;
}

static __maybe_unused int tjit_slow_call_tail(TJitState *st, int argc, int is_method)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + 1;
    JSValue *call_argv = sp - argc;
    JSValue func_obj = call_argv[-1];
    JSValue this_val = is_method ? call_argv[-2] : JS_UNDEFINED;
    JSValue ret;
    int drc = tjit_direct_call_js(ctx, func_obj, this_val, argc, call_argv, &ret);
    if (drc < 0) {
        ret = JS_CallInternal(ctx, func_obj, this_val, JS_UNDEFINED, argc, call_argv, 0);
        drc = JS_IsException(ret) ? 1 : 0;
    }
    if (unlikely(drc != 0))
        return 1;
    for (int i = 0; i < argc; i++) {
        if (JS_VALUE_HAS_REF_COUNT(call_argv[i]))
            JS_FreeValue(ctx, call_argv[i]);
    }
    if (JS_VALUE_HAS_REF_COUNT(func_obj))
        JS_FreeValue(ctx, func_obj);
    if (is_method) {
        if (JS_VALUE_HAS_REF_COUNT(this_val))
            JS_FreeValue(ctx, this_val);
        st->sp = call_argv - 2;
    } else {
        st->sp = call_argv - 1;
    }
    while (unlikely(st->sp > st->stack_buf)) {
        JSValue v = *--st->sp;
        if (JS_VALUE_HAS_REF_COUNT(v))
            JS_FreeValue(ctx, v);
    }
    st->result = ret;
    return 0;
}

static __maybe_unused int tjit_scan_objlit_ex(const uint8_t *bc, uint32_t bc_len,
                                              const uint8_t *boundaries, uint32_t obj_pos,
                                              TJitObjLitPlan *out, uint8_t *out_acyclic)
{
    uint32_t start = obj_pos + 1u;
    uint32_t max_end = start + 256u;
    if (max_end > bc_len)
        max_end = bc_len;
    int16_t sp_at[257];
    for (uint32_t i = 0; i <= max_end - start; i++)
        sp_at[i] = -2;
    int32_t cur_sp = 0;
    uint32_t max_fwd_tgt = start;
    uint32_t cnt = 0;
    uint32_t valid_cnt = 0;
    int all_prim = 1;
    int last_was_prim = 0;

    for (uint32_t scan = start; scan < max_end;) {
        uint32_t rel = scan - start;
        if (boundaries[scan >> 3] & (1u << (scan & 7u))) {
            if (sp_at[rel] < 0)
                break;
            if (cur_sp >= 0 && cur_sp != sp_at[rel])
                break;
            cur_sp = sp_at[rel];
            last_was_prim = 0;
        } else if (cur_sp < 0) {
            break;
        }
        int op = bc[scan];
        if (op >= OP_COUNT)
            break;
        int sz = tc_opcode_size(op);
        if (sz <= 0 || scan + (uint32_t)sz > max_end)
            break;
        uint32_t nscan = scan + (uint32_t)sz;

        if (op == OP_return || op == OP_return_undef || op == OP_return_async || op == OP_throw ||
            op == OP_throw_error || op == OP_catch || op == OP_gosub || op == OP_ret ||
            op == OP_nip_catch || op == OP_eval || op == OP_apply_eval || op == OP_tail_call ||
            op == OP_tail_call_method || op == OP_copy_data_properties || op == OP_set_proto ||
            op == OP_for_in_start || op == OP_for_of_start || op == OP_for_await_of_start ||
            op == OP_for_in_next || op == OP_for_of_next || op == OP_iterator_close ||
            op == OP_iterator_call || op == OP_yield || op == OP_yield_star ||
            op == OP_async_yield_star || op == OP_await)
            break;

        if (op == OP_define_field && cur_sp == 1) {
            uint32_t atom = get_u32(bc + scan + 1);
            if (__JS_AtomIsTaggedInt((JSAtom)atom) || atom == JS_ATOM___proto__)
                break;
            int dup_atom = 0;
            for (uint32_t k = 0; k < cnt; k++) {
                if (out->atoms[k] == atom) {
                    dup_atom = 1;
                    break;
                }
            }
            if (dup_atom || cnt >= 12u)
                break;
            if (!last_was_prim)
                all_prim = 0;
            out->atoms[cnt] = atom;
            out->def_pos[cnt] = scan;
            cnt++;
            cur_sp = 0;
            last_was_prim = 0;
            if (nscan >= max_fwd_tgt)
                valid_cnt = cnt;
            scan = nscan;
            continue;
        }

        int npop = tc_op_npop[op];
        int npush = tc_op_npush[op];
        if (op == OP_call || op == OP_call_constructor || op == OP_call_method ||
            op == OP_array_from)
            npop += (int)get_u16(bc + scan + 1);
        else if (op >= OP_call0 && op <= OP_call3)
            npop += (op - OP_call0);

        if (cur_sp < npop)
            break;
        if ((op == OP_dup && cur_sp < 1) || ((op == OP_swap || op == OP_insert2) && cur_sp < 2) ||
            ((op == OP_dup1 || op == OP_insert3 || op == OP_perm3 || op == OP_rot3l ||
              op == OP_rot3r) &&
             cur_sp < 3) ||
            ((op == OP_dup2 || op == OP_dup3 || op == OP_insert4 || op == OP_perm4 ||
              op == OP_perm5 || op == OP_rot4l || op == OP_rot5l || op == OP_swap2) &&
             cur_sp < 5))
            break;

        {
            int is_p =
                ((op >= OP_push_minus1 && op <= OP_push_7) || op == OP_push_i8 ||
                 op == OP_push_i16 || op == OP_push_i32 || op == OP_push_true ||
                 op == OP_push_false || op == OP_push_empty_string || op == OP_push_atom_value ||
                 op == OP_push_bigint_i32 || op == OP_add || op == OP_sub || op == OP_mul ||
                 op == OP_div || op == OP_mod || op == OP_shl || op == OP_sar || op == OP_shr ||
                 op == OP_and || op == OP_xor || op == OP_or || op == OP_neg || op == OP_plus ||
                 op == OP_not || op == OP_lnot || op == OP_typeof || op == OP_is_undefined ||
                 op == OP_is_null || op == OP_is_undefined_or_null ||
                 op == OP_typeof_is_undefined || op == OP_typeof_is_function ||
                 (op >= OP_lt && op <= OP_strict_neq));
            last_was_prim = ((cur_sp - npop + npush) == 1 && is_p);
        }

        int32_t next_sp = cur_sp - npop + npush;
        int32_t tgt = tc_branch_target(bc, scan, op);
        if (tgt >= 0) {
            all_prim = 0;
            if ((uint32_t)tgt <= scan || (uint32_t)tgt > max_end)
                break;
            uint32_t trel = (uint32_t)tgt - start;
            if (sp_at[trel] == -2)
                sp_at[trel] = (int16_t)next_sp;
            else if (sp_at[trel] != next_sp)
                break;
            if ((uint32_t)tgt > max_fwd_tgt)
                max_fwd_tgt = (uint32_t)tgt;
            cur_sp = (op == OP_goto || op == OP_goto8 || op == OP_goto16) ? -1 : next_sp;
        } else {
            cur_sp = next_sp;
        }
        scan = nscan;
    }

    out->obj_pos = obj_pos;
    out->count = valid_cnt;
    if (out_acyclic)
        *out_acyclic = (uint8_t)(valid_cnt > 0u && all_prim && valid_cnt == cnt ? 1 : 0);
    return 1;
}
