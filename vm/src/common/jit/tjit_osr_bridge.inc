/* QuickJS-Turbo TJIT Submodule: Tier-2 Direct Call Bridge, Loop-Backedge Zero-Copy OSR & Coroutine Pools */
static void tjit_sanitize_suspended_coro_stack(JSRuntime *rt, JSFunctionBytecode *b,
                                               JSStackFrame *sf);
static int tjit_finish_exec_state(JSContext *ctx, JSRuntime *rt, TJitRuntime *jrt,
                                  JSFunctionBytecode *b, JSStackFrame *sf, TJitCode *jc,
                                  TJitState *st, JSValue *exec_sbuf, JSValue *stack_buf,
                                  JSValue *local_sbuf, int use_local_sbuf, uint8_t ro_args,
                                  JSValue **psp, uint8_t **ppc, JSValue *pret)
{
    if (unlikely(st->exit_kind != TJIT_EXIT_RETURN)) {
        for (JSValue *p = exec_sbuf; p < st->sp; p++) {
            uint32_t ptag = (uint32_t)JS_VALUE_GET_TAG(*p);
            if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_GOSUB_BASE)) {
                *p = JS_NewInt32(ctx, (int32_t)(ptag & 0x1ffffu));
            } else if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_CATCH_BASE)) {
                *p = JS_MKVAL(JS_TAG_CATCH_OFFSET, (int32_t)(ptag & 0x1ffffu));
            } else if (unlikely(ptag == TJIT_TAG_BORROWED_SELF)) {
                *p = (st->exit_kind == TJIT_EXIT_EXCEPTION) ? JS_UNDEFINED
                                                            : JS_DupValue(ctx, st->func_obj);
            }
        }
        for (JSValue *p = exec_sbuf; p + 1 < st->sp; p++) {
            if (unlikely(JS_VALUE_GET_TAG(p[1]) == TJIT_TAG_FAST_ARR_ITER)) {
                if (st->exit_kind == TJIT_EXIT_EXCEPTION && tjit_iter_proto_no_return(ctx, jrt) &&
                    p + 2 < st->sp && JS_VALUE_GET_TAG(p[2]) == JS_TAG_CATCH_OFFSET &&
                    JS_VALUE_GET_INT(p[2]) == 0) {
                    JS_FreeValue(ctx, p[0]);
                    p[0] = JS_UNDEFINED;
                    p[1] = JS_UNDEFINED;
                    p[2] = JS_UNDEFINED;
                } else {
                    JSValue saved_exc = JS_UNINITIALIZED;
                    if (st->exit_kind == TJIT_EXIT_EXCEPTION) {
                        saved_exc = rt->current_exception;
                        rt->current_exception = JS_UNINITIALIZED;
                    }
                    if (tjit_materialize_fast_arr_iter(ctx, p) < 0 &&
                        st->exit_kind != TJIT_EXIT_EXCEPTION)
                        st->exit_kind = TJIT_EXIT_EXCEPTION;
                    if (!JS_IsUninitialized(saved_exc))
                        JS_Throw(ctx, saved_exc);
                }
            }
        }
        if (use_local_sbuf) {
            while ((st->sp - local_sbuf) > (ptrdiff_t)b->stack_size) {
                st->sp--;
                JS_FreeValue(ctx, *st->sp);
            }
            ptrdiff_t nsp = st->sp - local_sbuf;
            if (nsp > 0)
                memcpy(stack_buf, local_sbuf, (size_t)nsp * sizeof(JSValue));
            st->sp = stack_buf + nsp;
        }
    } else if (use_local_sbuf) {
        st->sp = stack_buf;
    }
    *psp = st->sp;
    *ppc = st->pc;
    if (st->exit_kind == TJIT_EXIT_RETURN) {
        if (unlikely(jc->bailout_streak))
            jc->bailout_streak = 0;
        *pret = st->result;
        return 1;
    }
    if (st->exit_kind == TJIT_EXIT_EXCEPTION) {
        if (sf->cur_pc >= b->byte_code_buf && sf->cur_pc <= b->byte_code_buf + b->byte_code_len)
            *ppc = (uint8_t *)sf->cur_pc;
        return 2;
    }
#ifdef QJS_DEBUGGER
    if (st->exit_kind == TJIT_EXIT_DEBUG_BAILOUT) {
        if (!qjs_debug_has_frame(rt, sf) && qjs_debug_needs_bailout(rt)) {
            QJSDebugResumeState rs;
            rs.sf = sf;
            rs.b = b;
            rs.var_buf = st->var_buf;
            rs.arg_buf = st->arg_buf;
            rs.stack_buf = stack_buf;
            rs.sp = st->sp;
            rs.pc = st->pc;
            rs.var_refs = st->var_refs;
            rs.this_obj = st->this_obj;
            rs.func_obj = st->func_obj;
            rs.new_target = st->new_target;
            rs.argc = st->argc;
            rs.argv = st->argv;
            rs.is_readonly_args =
                (ro_args ||
                 (b->arg_count > 0 && st->arg_buf == (JSValue *)st->argv && b->tjit_code &&
                  (((TJitCode *)b->tjit_code)->flags & TJIT_FLAG_NO_PUT_ARG)))
                    ? 1u
                    : 0u;
            JSValue dbg_ret =
                JS_CallInternalDebug(ctx, JS_MKPTR(JS_TAG_INT, &rs), st->this_obj, st->new_target,
                                     st->argc, st->argv, QJS_DEBUG_CALL_FLAG_RESUME);
            *psp = rs.sp;
            *ppc = rs.pc;
            *pret = dbg_ret;
            return (b->func_kind != JS_FUNC_NORMAL) ? 3 : 1;
        }
        return 0;
    }
#endif
    if (st->exit_kind != TJIT_EXIT_DEBUG_BAILOUT) {
        jrt->bailouts++;
        if (++jc->bailout_streak >= 32) {
            jc->disabled = 1;
            tjit_unbind_code_frame_kind(b, jc);
            b->tjit_hotness = UINT32_MAX;
        }
    }
    return 0;
}

static __attribute__((noinline)) int
tjit_try_exec(JSContext *ctx, JSContext *caller_ctx, JSFunctionBytecode *b, JSStackFrame *sf,
              JSValue *var_buf, JSValue *arg_buf, JSValue *stack_buf, JSValue **psp, uint8_t **ppc,
              JSVarRef **var_refs, JSValueConst this_obj, JSValueConst func_obj,
              JSValueConst new_target, int argc, JSValueConst *argv, JSValue *pret)
{
    JSRuntime *rt = ctx->rt;
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_needs_bailout(rt)))
        return 0;
#endif
    if (unlikely(!b->byte_code_buf))
        return 0;
    const int is_coro = (b->func_kind != JS_FUNC_NORMAL);
    if (unlikely(!is_coro && *ppc != b->byte_code_buf))
        return 0;
    if (unlikely(is_coro && *ppc != b->byte_code_buf && *psp > stack_buf)) {
        if (!b->tjit_code) {
            if (rt->tjit_rt && sf)
                tjit_sanitize_suspended_coro_stack(rt, b, sf);
            return 0;
        }
    }
    TJitRuntime *jrt = tjit_ensure_runtime(rt);
    if (!jrt || !jrt->enabled)
        return 0;
    TJitCode *jc = b->tjit_code;
    if (jc) {
        if (unlikely(jc->disabled))
            return 0;
        if (!is_coro && !(jc->flags & TJIT_FLAG_HAS_LOOP) &&
            (jc->bytecode_len <= 4u || (!(jc->flags & TJIT_FLAG_HAS_FCLOSURE) &&
                                        b->var_count == 0 && jc->bytecode_len <= 6u)) &&
            *ppc == b->byte_code_buf)
            return 0;
        if (!is_coro && jc->tier2_countdown > 0 && --jc->tier2_countdown == 0)
            jc = tjit_upgrade_to_tier2(ctx, b, var_refs);
    } else {
        if (b->tjit_hotness == UINT32_MAX)
            return 0; /* permanently ineligible */
        uint32_t h = ++b->tjit_hotness;
        if (!tjit_should_compile_hot(jrt, b, h))
            return 0;
        jc = tjit_compile_function_ex(ctx, b, var_refs);
        if (!jc) {
            b->tjit_hotness = UINT32_MAX;
            return 0;
        }
        tjit_bind_code(b, jc);
    }
    TJitState st;
    st.ctx = ctx;
    st.b = b;
    st.sf = sf;
    st.var_buf = var_buf;
    st.arg_buf = arg_buf;
    uint8_t *entry_pc = *ppc;
    if (is_coro) {
        if (*ppc == b->byte_code_buf) {
            entry_pc = NULL;
        } else {
            uint32_t want = (uint32_t)(*ppc - b->byte_code_buf);
            if (likely(jc->last_resume_pc_off == want)) {
                entry_pc = jc->entry + jc->last_resume_code_off;
            } else {
                const TJitResumeEntry *rtab = (const TJitResumeEntry *)jc->resume_tab;
                uint32_t lo = 0, hi = jc->resume_cnt;
                uint8_t *found_rip = NULL;
                while (lo < hi) {
                    uint32_t mid = (lo + hi) >> 1;
                    if (rtab[mid].pc_off == want) {
                        jc->last_resume_pc_off = want;
                        jc->last_resume_code_off = rtab[mid].code_off;
                        found_rip = jc->entry + rtab[mid].code_off;
                        break;
                    }
                    if (rtab[mid].pc_off < want)
                        lo = mid + 1;
                    else
                        hi = mid;
                }
                if (unlikely(!found_rip))
                    return 0;
                entry_pc = found_rip;
            }
        }
    }
    JSValue local_sbuf[24];
    int use_local_sbuf = (!is_coro && *psp == stack_buf && b->stack_size < 24);
    JSValue *exec_sbuf = use_local_sbuf ? local_sbuf : stack_buf;
    st.sp = use_local_sbuf ? local_sbuf : *psp;
    st.pc = entry_pc;
    st.result = JS_UNDEFINED;
    st.cpool = b->cpool;
    st.var_refs = var_refs;
    st.this_obj = this_obj;
    st.func_obj = is_coro ? sf->cur_func : func_obj;
    st.new_target = new_target;
    st.argv = argv;
    st.argc = argc;
    st.exit_kind = TJIT_EXIT_BAILOUT;
    st.stack_buf = exec_sbuf;

    void *prev_bo_st = jrt->top_bailout_st;
    uint8_t prev_bo_ro = jrt->top_bailout_ro_args;
    jrt->top_bailout_st = &st;
    jrt->top_bailout_ro_args = 0u;
    tjit_invoke_entry_caller(jrt, jc->entry, &st, caller_ctx);
    jrt->top_bailout_st = prev_bo_st;
    jrt->top_bailout_ro_args = prev_bo_ro;

    if (st.exit_kind == TJIT_EXIT_YIELD) {
        if (unlikely(jc->bailout_streak))
            jc->bailout_streak = 0;
        *psp = st.sp;
        *ppc = st.pc;
        *pret = st.result;
        return 3;
    }
    return tjit_finish_exec_state(ctx, rt, jrt, b, sf, jc, &st, exec_sbuf, stack_buf, local_sbuf,
                                  use_local_sbuf, 0u, psp, ppc, pret);
}

/* ---- Tier-2 Pillar A & B: Zero-Copy Direct Call Bridge & Zero-Copy Loop-Backedge OSR ---- */
static __maybe_unused __attribute__((noinline)) int
tjit_try_osr(JSContext *ctx, JSFunctionBytecode *b, JSStackFrame *sf, JSValue *var_buf,
             JSValue *arg_buf, JSValue *stack_buf, JSValue **psp, uint8_t **ppc,
             JSVarRef **var_refs, JSValueConst this_obj, JSValueConst func_obj,
             JSValueConst new_target, int argc, JSValueConst *argv, JSValue *pret)
{
    if (b->func_kind != JS_FUNC_NORMAL || *psp != stack_buf)
        return 0;
    if (*ppc < b->byte_code_buf || *ppc >= b->byte_code_buf + b->byte_code_len)
        return 0;
    JSRuntime *rt = ctx->rt;
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_use_debug_interp(rt) || qjs_debug_session_active(rt)))
        return 0;
#endif
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt || !jrt->enabled)
        return 0;
    uint32_t want = (uint32_t)(*ppc - b->byte_code_buf);
    TJitCode *jc = b->tjit_code;
    if (!jc) {
        if (b->tjit_hotness == UINT32_MAX || b->byte_code_len <= 0 || b->byte_code_len > 8192 ||
            b->func_name == JS_ATOM__eval_ || b->func_name == JS_ATOM_eval)
            return 0;
        const uint8_t *lbc = b->byte_code_buf;
        uint32_t llen = (uint32_t)b->byte_code_len;
        int is_loop_hdr = 0;
        for (uint32_t p0 = 0; p0 < llen;) {
            int lop = lbc[p0];
            int lsz = tc_opcode_size(lop);
            if (lsz <= 0 || p0 + (uint32_t)lsz > llen)
                break;
            int32_t ltgt = tc_branch_target(lbc, p0, lop);
            if (ltgt == (int32_t)want && (uint32_t)ltgt <= p0) {
                int is_destr =
                    ((lop == OP_goto8 || lop == OP_goto16 || lop == OP_goto) && want + 2u <= llen &&
                     lbc[want] == OP_dup && lbc[want + 1] == OP_to_object);
                if (!is_destr) {
                    is_loop_hdr = 1;
                    break;
                }
            }
            p0 += (uint32_t)lsz;
        }
        if (!is_loop_hdr)
            return 0;
        jc = tjit_compile_function_ex(ctx, b, var_refs);
        if (!jc) {
            b->tjit_hotness = UINT32_MAX;
            return 0;
        }
        tjit_bind_code(b, jc);
    } else {
        if (unlikely(jc->disabled))
            return 0;
        if (jc->tier2_countdown > 0 && --jc->tier2_countdown == 0)
            jc = tjit_upgrade_to_tier2(ctx, b, var_refs);
    }
    if (!jc->osr_entry_off || !jc->resume_tab || jc->resume_cnt == 0)
        return 0;
    uint8_t *found_rip = NULL;
    if (jc->last_resume_pc_off == want) {
        found_rip = jc->entry + jc->last_resume_code_off;
    } else {
        const TJitResumeEntry *rtab = (const TJitResumeEntry *)jc->resume_tab;
        uint32_t lo = 0, hi = jc->resume_cnt;
        while (lo < hi) {
            uint32_t mid = (lo + hi) >> 1;
            if (rtab[mid].pc_off == want) {
                jc->last_resume_pc_off = want;
                jc->last_resume_code_off = rtab[mid].code_off;
                found_rip = jc->entry + rtab[mid].code_off;
                break;
            }
            if (rtab[mid].pc_off < want)
                lo = mid + 1;
            else
                hi = mid;
        }
        if (!found_rip)
            return 0;
    }

    JSValue local_sbuf[24];
    int use_local_sbuf = (b->stack_size < 24);
    JSValue *exec_sbuf = use_local_sbuf ? local_sbuf : stack_buf;

    TJitState st;
    st.ctx = ctx;
    st.b = b;
    st.sf = sf;
    st.var_buf = var_buf;
    st.arg_buf = arg_buf;
    st.sp = exec_sbuf;
    st.pc = found_rip;
    st.result = JS_UNDEFINED;
    st.cpool = b->cpool;
    st.var_refs = var_refs;
    st.this_obj = this_obj;
    st.func_obj = func_obj;
    st.new_target = new_target;
    st.argv = argv;
    st.argc = argc;
    st.exit_kind = TJIT_EXIT_BAILOUT;
    st.stack_buf = exec_sbuf;

    void *prev_bo_st = jrt->top_bailout_st;
    uint8_t prev_bo_ro = jrt->top_bailout_ro_args;
    uint8_t osr_ro_args = (b->arg_count > 0 && arg_buf == (JSValue *)argv) ? 1u : 0u;
    jrt->top_bailout_st = &st;
    jrt->top_bailout_ro_args = osr_ro_args;
    tjit_invoke_entry_caller(jrt, jc->entry + jc->osr_entry_off, &st, ctx);
    jrt->top_bailout_st = prev_bo_st;
    jrt->top_bailout_ro_args = prev_bo_ro;

    return tjit_finish_exec_state(ctx, rt, jrt, b, sf, jc, &st, exec_sbuf, stack_buf, local_sbuf,
                                  use_local_sbuf, osr_ro_args, psp, ppc, pret);
}

static __maybe_unused __attribute__((hot)) int
tjit_linux_try_call_direct(JSContext *ctx, JSValueConst func_obj, JSValueConst this_obj,
                           JSValueConst new_target, int argc, JSValueConst *argv, int flags,
                           JSValue *pret)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (unlikely(!jrt || !jrt->enabled))
        return 0;
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_use_debug_interp(rt) || qjs_debug_session_active(rt)))
        return 0;
#endif
#ifdef ENABLE_DUMPS
    if (unlikely(check_dump_flag(rt, JS_DUMP_BYTECODE_STEP)))
        return 0;
#endif
    JSObject *p = JS_VALUE_GET_OBJ(func_obj);
    JSFunctionBytecode *cb = p->u.func.function_bytecode;
    if (unlikely(!cb->byte_code_buf))
        return 0;
    JSContext *callee_ctx = cb->realm;
    TJitCode *jc = cb->tjit_code;
    if (unlikely(!jc)) {
        if (cb->tjit_hotness == UINT32_MAX)
            return 0;
        uint32_t h = ++cb->tjit_hotness;
        if (!tjit_should_compile_hot(jrt, cb, h))
            return 0;
        jc = tjit_compile_function_ex(callee_ctx, cb, p->u.func.var_refs);
        if (!jc) {
            cb->tjit_hotness = UINT32_MAX;
            return 0;
        }
        tjit_bind_code(cb, jc);
    } else {
        if (unlikely(jc->disabled))
            return 0;
        if (!(jc->flags & TJIT_FLAG_HAS_LOOP) &&
            (jc->bytecode_len <= 4u || (!(jc->flags & TJIT_FLAG_HAS_FCLOSURE) &&
                                        cb->var_count == 0 && jc->bytecode_len <= 6u)))
            return 0;
        if (unlikely(jc->tier2_countdown > 0) && --jc->tier2_countdown == 0)
            jc = tjit_upgrade_to_tier2(callee_ctx, cb, p->u.func.var_refs);
    }
    if (unlikely(!(jc->flags & TJIT_FLAG_FAST_CALL) ||
                 ((jc->flags & TJIT_FLAG_NEEDS_FULL_STATE) && !(jc->flags & TJIT_FLAG_HAS_LOOP))))
        return 0;

    const int needs_full = (jc->flags & TJIT_FLAG_NEEDS_FULL_STATE) != 0;
    int vc = cb->var_count;
    int ss = cb->stack_size < 20 ? 20 : cb->stack_size;
    int ac = cb->arg_count;
    int vrc = ((jc->flags & TJIT_FLAG_HAS_FCLOSURE) || needs_full) ? cb->var_ref_count : 0;
    int need_arg_copy = (argc < ac) ||
                        ((flags & JS_CALL_FLAG_COPY_ARGV) && !(jc->flags & TJIT_FLAG_NO_PUT_ARG)) ||
                        (needs_full && !cb->is_strict_mode && ac > 0);
    int alloc_ac = need_arg_copy ? (argc > ac ? argc : ac) : 0;
    size_t fbytes =
        (size_t)(vc + ss + alloc_ac) * sizeof(JSValue) + (size_t)vrc * sizeof(JSVarRef *);
    if (unlikely(js_check_stack_overflow(rt, fbytes + 2048 * TJIT_STACK_MARGIN_SCALE)))
        return 0;
    if (unlikely(--callee_ctx->interrupt_counter <= 0)) {
        if (__js_poll_interrupts(callee_ctx)) {
            *pret = JS_EXCEPTION;
            return 1;
        }
    }

    JSValue small_buf[24];
    JSValue *frame_buf = (likely(!need_arg_copy && vrc == 0 && vc + ss <= 24))
                             ? small_buf
                             : (JSValue *)alloca(fbytes ? fbytes : sizeof(JSValue));
    JSValue *arg_buf = (JSValue *)argv;
    JSValue *var_buf = frame_buf;
    if (unlikely(need_arg_copy)) {
        arg_buf = frame_buf;
        for (int i = 0; i < argc; i++)
            arg_buf[i] = JS_DupValue(ctx, argv[i]);
        for (int i = argc; i < alloc_ac; i++)
            arg_buf[i] = JS_UNDEFINED;
        var_buf = frame_buf + alloc_ac;
    }
    JSValue *stack_buf = var_buf + vc;
    for (int i = 0; i < vc; i++)
        var_buf[i] = JS_UNDEFINED;
    JSVarRef **frame_vrefs = NULL;
    if (unlikely(vrc != 0)) {
        frame_vrefs = (JSVarRef **)(stack_buf + ss);
        for (int i = 0; i < vrc; i++)
            frame_vrefs[i] = NULL;
    }

    typedef struct TJitLazyEntryFrame {
        uint8_t sf_buf[sizeof(JSStackFrame)];
        TJitState cst;
        uint64_t pad[3];
        void *caller_st;
        void *caller_pc;
    } TJitLazyEntryFrame;
    _Static_assert(offsetof(TJitLazyEntryFrame, cst) == sizeof(JSStackFrame), "lazy sf offset");
    _Static_assert(offsetof(TJitLazyEntryFrame, caller_st) - offsetof(TJitLazyEntryFrame, cst) ==
                       184,
                   "caller_st off");
    _Static_assert(offsetof(TJitLazyEntryFrame, caller_pc) - offsetof(TJitLazyEntryFrame, cst) ==
                       192,
                   "caller_pc off");

    TJitLazyEntryFrame lframe;
    lframe.caller_st = NULL;
    lframe.caller_pc = NULL;
    lframe.cst.ctx = callee_ctx;
    lframe.cst.b = cb;
    lframe.cst.var_buf = var_buf;
    lframe.cst.arg_buf = arg_buf;
    lframe.cst.sp = stack_buf;
    lframe.cst.pc = NULL;
    lframe.cst.stack_buf = stack_buf;
    lframe.cst.cpool = cb->cpool;
    lframe.cst.var_refs = p->u.func.var_refs;
    lframe.cst.this_obj = this_obj;
    lframe.cst.argv = argv;
    lframe.cst.argc = argc;
    lframe.cst.func_obj = func_obj;
    lframe.cst.new_target = new_target;
    lframe.cst.exit_kind = TJIT_EXIT_BAILOUT;

    if (likely(vrc == 0 && !(jc->flags & (TJIT_FLAG_HAS_FCLOSURE | TJIT_FLAG_NEEDS_FULL_STATE)))) {
        lframe.cst.sf = NULL;
    } else {
        JSStackFrame *sf = (JSStackFrame *)lframe.sf_buf;
        sf->prev_frame = rt->current_stack_frame;
        sf->cur_func = func_obj;
        sf->arg_buf = arg_buf;
        sf->var_buf = var_buf;
        sf->var_refs = frame_vrefs;
        sf->cur_pc = cb->byte_code_buf;
        sf->var_ref_count = (uint16_t)vrc;
        sf->arg_count = (uint16_t)(need_arg_copy ? alloc_ac : argc);
        sf->is_strict_mode = cb->is_strict_mode;
        sf->is_constructor = (flags & JS_CALL_FLAG_CONSTRUCTOR) != 0 || !JS_IsUndefined(new_target);
        sf->cur_sp = NULL;
        sf->cur_gc_obj = NULL;
        rt->current_stack_frame = sf;
        lframe.cst.sf = sf;
#ifdef QJS_DEBUGGER
        tjit_dbg_record_elided_argc(jrt, sf, cb, var_buf, arg_buf, argc);
#endif
    }

    tjit_invoke_entry_caller(jrt, jc->entry, &lframe.cst, ctx);

    if (unlikely(lframe.cst.exit_kind != TJIT_EXIT_RETURN)) {
        if (lframe.cst.sf == NULL)
            tjit_lazy_init_leaf_sf(&lframe.cst);
        tjit_capture_backtrace_if_needed(callee_ctx);
        tjit_unwind_stack_vals(callee_ctx, lframe.cst.sp, stack_buf);
    }
    if (unlikely(lframe.cst.sf != NULL)) {
        if (unlikely(lframe.cst.sf->var_ref_count != 0))
            tjit_close_var_refs_fast(rt, lframe.cst.sf);
        rt->current_stack_frame = lframe.cst.sf->prev_frame;
    }
    if (!(jc->flags & TJIT_FLAG_NO_REF_LOCALS)) {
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
    *pret = likely(lframe.cst.exit_kind == TJIT_EXIT_RETURN) ? lframe.cst.result : JS_EXCEPTION;
    return 1;
}

/* ---- FP-4 & FP-5: Direct TJIT Coroutine Resume & Pooled AsyncGenerator/Promise Helpers ---- */
static __maybe_unused int tjit_try_create_iter_result(JSContext *ctx, JSShape *ish, JSValue val,
                                                      bool done, JSValue *out)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && TJIT_NO_DUMP_FREE(rt) &&
               (jrt->obj_pool_n[0] > 0 || jrt->obj_pool_ext_n[0] > 0))) {
        JSObject *p = (jrt->obj_pool_n[0] > 0)
                          ? (JSObject *)jrt->obj_pool[0][--jrt->obj_pool_n[0]]
                          : (JSObject *)jrt->obj_pool_ext[0][--jrt->obj_pool_ext_n[0]];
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
        p->shape = js_dup_shape(ish);
        p->prop[0].u.value = val;
        p->prop[1].u.value = js_bool(done);
        JS_REF_COUNT(p) = 1;
        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        *out = JS_MKPTR(JS_TAG_OBJECT, p);
        return 1;
    }
    return 0;
}

static int tjit_try_recycle_prom_obj(JSRuntime *rt, JSObject *p)
{
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->prom_obj_pool_n < 1024u &&
               TJIT_NO_DUMP_FREE(rt) && TJIT_NOT_INLINE_PROP(p))) {
        JSMallocBlockHeader *ob = container_of(p, JSMallocBlockHeader, user_data);
        if (likely(ob->u.block_idx != JS_ARENA_FREE_NIL &&
                   ob->block_size_idx < JS_ARENA_BLOCK_SIZE_COUNT && p->prop == NULL)) {
            ob->gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
            ob->hybrid_young = 0;
            ob->mark = 0;
            JS_REF_COUNT(p) = 0;
            jrt->prom_obj_pool[jrt->prom_obj_pool_n++] = p;
            return 1;
        }
    }
    return 0;
}

static inline __attribute__((hot)) JSValue tjit_try_alloc_prom_obj(JSContext *ctx)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && jrt->prom_obj_pool_n > 0 &&
               !rt->malloc_state.malloc_limit && JS_IsObject(ctx->class_proto[JS_CLASS_PROMISE]) &&
               TJIT_NO_DUMP_FREE(rt))) {
        JSObject *proto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_PROMISE]);
        JSShape *sh = find_hashed_shape_proto(rt, proto);
        if (likely(sh && sh->prop_size == 0 && sh->prop_count == 0)) {
            JSObject *p = (JSObject *)jrt->prom_obj_pool[--jrt->prom_obj_pool_n];
            p->class_id = JS_CLASS_PROMISE;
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
            p->shape = js_dup_shape(sh);
            JS_REF_COUNT(p) = 1;
            add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
            return JS_MKPTR(JS_TAG_OBJECT, p);
        }
    }
    return JS_NewObjectProtoClass(ctx, ctx->class_proto[JS_CLASS_PROMISE], JS_CLASS_PROMISE);
}

static void *tjit_alloc_prom_data(JSContext *ctx, size_t sz)
{
#ifndef FORCE_GC_AT_MALLOC
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && jrt->prom_data_pool_n > 0 &&
               !rt->malloc_state.malloc_limit)) {
        void *s = jrt->prom_data_pool[--jrt->prom_data_pool_n];
        memset(s, 0, sz);
        return s;
    }
#endif
    return js_mallocz(ctx, sz);
}

static int tjit_try_recycle_prom_data(JSRuntime *rt, void *s)
{
#ifndef FORCE_GC_AT_MALLOC
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->prom_data_pool_n < 1024u)) {
        jrt->prom_data_pool[jrt->prom_data_pool_n++] = s;
        return 1;
    }
#else
    (void)rt;
    (void)s;
#endif
    return 0;
}

static void *tjit_alloc_gen_data(JSContext *ctx, size_t sz, int is_async)
{
    size_t full_sz = is_async ? sz : (((sz + 15u) & ~(size_t)15u) + sizeof(TJitState));
#ifndef FORCE_GC_AT_MALLOC
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit)) {
        if (!is_async && jrt->gen_data_pool_n > 0) {
            void *p = jrt->gen_data_pool[--jrt->gen_data_pool_n];
            memset(p, 0, full_sz);
            return p;
        }
        if (is_async && jrt->agen_data_pool_n > 0) {
            void *p = jrt->agen_data_pool[--jrt->agen_data_pool_n];
            memset(p, 0, sz);
            return p;
        }
    }
#endif
    return js_mallocz(ctx, full_sz);
}

static void tjit_free_gen_data(JSRuntime *rt, void *ptr, int is_async)
{
#ifndef FORCE_GC_AT_MALLOC
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit)) {
        if (!is_async && jrt->gen_data_pool_n < 512u) {
            jrt->gen_data_pool[jrt->gen_data_pool_n++] = ptr;
            return;
        }
        if (is_async && jrt->agen_data_pool_n < 1024u) {
            jrt->agen_data_pool[jrt->agen_data_pool_n++] = ptr;
            return;
        }
    }
#endif
    js_free_rt(rt, ptr);
}

static JSValue tjit_alloc_coro_inst(JSContext *ctx, JSValueConst func_obj, int class_id)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && JS_VALUE_GET_TAG(func_obj) == JS_TAG_OBJECT &&
               TJIT_NO_DUMP_FREE(rt))) {
        JSObject *fp = JS_VALUE_GET_OBJ(func_obj);
        if (likely(!fp->is_exotic && js_class_has_bytecode(fp->class_id))) {
            JSFunctionBytecode *b = fp->u.func.function_bytecode;
            TJitCode *jc = b ? (TJitCode *)b->tjit_code : NULL;
            JSShape *fsh = fp->shape;
            JSShape *ish = NULL;
            int ish_owned = 0;
            uint32_t cidx = (uint32_t)(((uintptr_t)fp >> 5) & (TJIT_CORO_INST_CACHE_SIZE - 1u));
            if (likely(jrt->coro_inst_cache[cidx].fp == (void *)fp &&
                       jrt->coro_inst_cache[cidx].fsh == (void *)fsh &&
                       jrt->coro_inst_cache[cidx].ish != NULL &&
                       jrt->coro_inst_cache[cidx].proto_slot < (uint32_t)fsh->prop_count &&
                       get_shape_prop(fsh)[jrt->coro_inst_cache[cidx].proto_slot].atom ==
                           JS_ATOM_prototype &&
                       !(get_shape_prop(fsh)[jrt->coro_inst_cache[cidx].proto_slot].flags &
                         JS_PROP_TMASK))) {
                JSValue pv = fp->prop[jrt->coro_inst_cache[cidx].proto_slot].u.value;
                if (likely(JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(pv) == (JSObject *)jrt->coro_inst_cache[cidx].proto)) {
                    ish = (JSShape *)jrt->coro_inst_cache[cidx].ish;
                }
            }
            if (!ish && jc != NULL && jc->coro_fn_shape == fsh && jc->coro_inst_shape != NULL &&
                jc->coro_proto_slot < (uint32_t)fsh->prop_count &&
                get_shape_prop(fsh)[jc->coro_proto_slot].atom == JS_ATOM_prototype &&
                !(get_shape_prop(fsh)[jc->coro_proto_slot].flags & JS_PROP_TMASK)) {
                JSValue pv = fp->prop[jc->coro_proto_slot].u.value;
                if (likely(JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT &&
                           JS_VALUE_GET_OBJ(pv) == (JSObject *)jc->coro_inst_proto)) {
                    ish = (JSShape *)jc->coro_inst_shape;
                }
            }
            if (unlikely(!ish) && !rt->in_free && rt->gc_phase == JS_GC_PHASE_NONE) {
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, fp, JS_ATOM_prototype);
                if (prs && (prs->flags & JS_PROP_TMASK) == JS_PROP_AUTOINIT) {
                    JSValue tmp_pv = JS_GetProperty(ctx, func_obj, JS_ATOM_prototype);
                    if (unlikely(JS_IsException(tmp_pv)))
                        return JS_EXCEPTION;
                    JS_FreeValue(ctx, tmp_pv);
                    fsh = fp->shape;
                    pr = NULL;
                    prs = find_own_property(&pr, fp, JS_ATOM_prototype);
                }
                if (prs && !(prs->flags & JS_PROP_TMASK) &&
                    JS_VALUE_GET_TAG(pr->u.value) == JS_TAG_OBJECT) {
                    JSObject *proto = JS_VALUE_GET_OBJ(pr->u.value);
                    JSShape *sh0 = find_hashed_shape_proto(rt, proto);
                    if (sh0 && sh0->prop_size == 0 && sh0->prop_count == 0) {
                        sh0 = js_dup_shape(sh0);
                    } else if (!sh0) {
                        sh0 = js_new_shape2(ctx, proto, JS_PROP_INITIAL_HASH_SIZE, 0);
                    } else {
                        sh0 = js_new_shape_nohash(ctx, proto, JS_PROP_INITIAL_HASH_SIZE, 0);
                    }
                    if (likely(sh0 && sh0->prop_size == 0 && sh0->prop_count == 0)) {
                        if (unlikely(!(sh0->is_hashed & 1u))) {
                            ish = sh0;
                            ish_owned = 1;
                        } else {
                            uint32_t pslot = (uint32_t)(pr - fp->prop);
                            JSShape *old_ce_is = (JSShape *)jrt->coro_inst_cache[cidx].ish;
                            jrt->coro_inst_cache[cidx].fp = (void *)fp;
                            jrt->coro_inst_cache[cidx].fsh = (void *)fsh;
                            jrt->coro_inst_cache[cidx].proto = (void *)proto;
                            jrt->coro_inst_cache[cidx].ish = js_dup_shape(sh0);
                            jrt->coro_inst_cache[cidx].proto_slot = pslot;
                            if (old_ce_is)
                                js_free_shape(rt, old_ce_is);
                            if (jc != NULL && jc->coro_inst_shape == NULL) {
                                jc->coro_inst_shape = sh0;
                                jc->coro_fn_shape = fsh;
                                jc->coro_inst_proto = proto;
                                jc->coro_proto_slot = pslot;
                                ish = sh0;
                            } else {
                                ish = sh0;
                                ish_owned = 1;
                            }
                        }
                    } else if (sh0) {
                        js_free_shape(rt, sh0);
                    }
                }
            }
            if (likely(ish != NULL)) {
                JSShape *use_sh = ish_owned ? ish : js_dup_shape(ish);
                if (likely(jrt->prom_obj_pool_n > 0)) {
                    JSObject *p = (JSObject *)jrt->prom_obj_pool[--jrt->prom_obj_pool_n];
                    p->class_id = (uint16_t)class_id;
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
                    p->shape = use_sh;
                    JS_REF_COUNT(p) = 1;
                    add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
                    return JS_MKPTR(JS_TAG_OBJECT, p);
                }
                return JS_NewObjectFromShape(ctx, use_sh, class_id, NULL);
            }
        }
    }
    return js_create_from_ctor(ctx, func_obj, class_id);
}

static void tjit_sanitize_suspended_coro_stack(JSRuntime *rt, JSFunctionBytecode *b,
                                               JSStackFrame *sf)
{
    if (!sf->var_buf || !sf->cur_sp)
        return;
    JSContext *ctx = b->realm;
    JSValue *stack_buf = sf->var_buf + b->var_count;
    for (JSValue *p = stack_buf; p < sf->cur_sp; p++) {
        uint32_t ptag = (uint32_t)JS_VALUE_GET_TAG(*p);
        if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_GOSUB_BASE))
            *p = JS_NewInt32(ctx, (int32_t)(ptag & 0x1ffffu));
        else if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_CATCH_BASE))
            *p = JS_MKVAL(JS_TAG_CATCH_OFFSET, (int32_t)(ptag & 0x1ffffu));
    }
    for (JSValue *p = stack_buf; p + 1 < sf->cur_sp; p++) {
        if (unlikely(JS_VALUE_GET_TAG(p[1]) == TJIT_TAG_FAST_ARR_ITER)) {
            JSValue saved_exc = rt->current_exception;
            rt->current_exception = JS_UNINITIALIZED;
            tjit_materialize_fast_arr_iter(ctx, p);
            if (!JS_IsUninitialized(saved_exc)) {
                JS_FreeValueRT(rt, rt->current_exception);
                rt->current_exception = saved_exc;
            }
        }
    }
}

static inline __attribute__((hot)) JSValue tjit_try_resume_coro(JSContext *caller_ctx,
                                                                JSAsyncFunctionState *s,
                                                                int *p_done)
{
    JSRuntime *rt = caller_ctx->rt;
    JSStackFrame *sf = &s->frame;
    JSFunctionBytecode *b = NULL;
    JSObject *fn_p = NULL;
    if (likely(JS_VALUE_GET_TAG(sf->cur_func) == JS_TAG_OBJECT)) {
        fn_p = JS_VALUE_GET_OBJ(sf->cur_func);
        if (likely(js_class_has_bytecode(fn_p->class_id)))
            b = fn_p->u.func.function_bytecode;
    }
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_use_debug_interp(rt))) {
        if (b && (b->tjit_code || rt->tjit_rt))
            tjit_sanitize_suspended_coro_stack(rt, b, sf);
        return JS_UNDEFINED;
    }
#endif
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt || !jrt->enabled || unlikely(s->throw_flag)) {
        if (b && (b->tjit_code || jrt))
            tjit_sanitize_suspended_coro_stack(rt, b, sf);
        return JS_UNDEFINED;
    }
    if (unlikely(!b))
        return JS_UNDEFINED;
    if (b->byte_code_len > 16384)
        return JS_UNDEFINED;
    JSValue *coro_sbuf = sf->var_buf + b->var_count;
    TJitCode *jc = b->tjit_code;
    if (!jc) {
        if (b->tjit_hotness == UINT32_MAX) {
            tjit_sanitize_suspended_coro_stack(rt, b, sf);
            return JS_UNDEFINED;
        }
        uint32_t h = ++b->tjit_hotness;
        uint32_t thr;
        if (jrt->threshold_custom) {
            thr = jrt->threshold;
        } else if (sf->cur_sp == coro_sbuf &&
                   tjit_bc_has_backedge(b->byte_code_buf, (uint32_t)b->byte_code_len)) {
            /* Compile looping generators / async functions on initial empty-stack entry
             * (including after OP_initial_yield) so they never stay trapped in Tier-0. */
            thr = 1u;
        } else if (b->byte_code_len <= 4096) {
            if (jrt->total_bytes >= (8u << 20))
                thr = 128u;
            else if (jrt->total_bytes >= (4u << 20))
                thr = 64u;
            else if (jrt->total_bytes >= (2u << 20))
                thr = 32u;
            else
                thr = (b->func_kind == JS_FUNC_GENERATOR && b->byte_code_len <= 256) ? 2u : 3u;
        } else {
            thr = jrt->threshold;
        }
        if (h < thr || unlikely(sf->cur_pc != b->byte_code_buf && sf->cur_sp > coro_sbuf)) {
            tjit_sanitize_suspended_coro_stack(rt, b, sf);
            return JS_UNDEFINED;
        }
        jc = tjit_compile_function_ex(b->realm, b, fn_p->u.func.var_refs);
        if (!jc) {
            b->tjit_hotness = UINT32_MAX;
            return JS_UNDEFINED;
        }
        tjit_bind_code(b, jc);
    } else if (unlikely(jc->disabled)) {
        tjit_sanitize_suspended_coro_stack(rt, b, sf);
        return JS_UNDEFINED;
    } else if (unlikely(jc->tier2_countdown > 0 && sf->cur_sp == coro_sbuf &&
                        --jc->tier2_countdown == 0)) {
        jc = tjit_upgrade_to_tier2(b->realm, b, fn_p->u.func.var_refs);
    }

    if (unlikely(rt->stack_limit != 0 &&
                 (uintptr_t)__builtin_frame_address(0) <=
                     rt->stack_limit + 1024 * (TJIT_STACK_MARGIN_SCALE - 1))) {
        if (js_check_stack_overflow(rt, 0)) {
            *p_done = 1;
            return JS_ThrowStackOverflow(caller_ctx);
        }
    }
    if (likely(caller_ctx->interrupt_counter > 1)) {
        --caller_ctx->interrupt_counter;
    } else if (unlikely(js_poll_interrupts(caller_ctx))) {
        *p_done = 1;
        return JS_EXCEPTION;
    }

    uint8_t *entry_pc = NULL;
    if (sf->cur_pc != b->byte_code_buf) {
        uint32_t want = (uint32_t)(sf->cur_pc - b->byte_code_buf);
        if (likely(jc->last_resume_pc_off == want)) {
            entry_pc = jc->entry + jc->last_resume_code_off;
        } else {
            const TJitResumeEntry *rtab = (const TJitResumeEntry *)jc->resume_tab;
            uint32_t lo = 0, hi = jc->resume_cnt;
            while (lo < hi) {
                uint32_t mid = (lo + hi) >> 1;
                if (rtab[mid].pc_off == want) {
                    jc->last_resume_pc_off = want;
                    jc->last_resume_code_off = rtab[mid].code_off;
                    entry_pc = jc->entry + rtab[mid].code_off;
                    break;
                }
                if (rtab[mid].pc_off < want)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            if (unlikely(!entry_pc)) {
                tjit_sanitize_suspended_coro_stack(rt, b, sf);
                return JS_UNDEFINED;
            }
        }
    }

    JSContext *ctx = b->realm;
    JSValue *var_buf = sf->var_buf;
    JSValue *stack_buf = var_buf + b->var_count;
    JSValue *sp = sf->cur_sp;
    sf->cur_sp = NULL;
    sf->prev_frame = rt->current_stack_frame;
    rt->current_stack_frame = sf;

    TJitState st;
    st.ctx = ctx;
    st.b = b;
    st.sf = sf;
    st.var_buf = var_buf;
    st.arg_buf = sf->arg_buf;
    st.sp = sp;
    st.pc = entry_pc;
    st.result = JS_UNDEFINED;
    st.cpool = b->cpool;
    st.var_refs = fn_p->u.func.var_refs;
    st.this_obj = s->this_val;
    st.func_obj = sf->cur_func;
    st.new_target = JS_UNDEFINED;
    st.argv = vc(sf->arg_buf);
    st.argc = s->argc;
    st.exit_kind = TJIT_EXIT_BAILOUT;
    st.stack_buf = stack_buf;

    void *prev_coro_bo_st = jrt->top_bailout_st;
    uint8_t prev_coro_bo_ro = jrt->top_bailout_ro_args;
    jrt->top_bailout_st = &st;
    jrt->top_bailout_ro_args = 0u;
    tjit_invoke_entry_caller(jrt, jc->entry, &st, caller_ctx);
    jrt->top_bailout_st = prev_coro_bo_st;
    jrt->top_bailout_ro_args = prev_coro_bo_ro;

    if (likely(st.exit_kind == TJIT_EXIT_YIELD)) {
        if (unlikely(jc->bailout_streak))
            jc->bailout_streak = 0;
        sf->cur_pc = st.pc;
        sf->cur_sp = st.sp;
        rt->current_stack_frame = sf->prev_frame;
        *p_done = 1;
        return st.result;
    }

    for (JSValue *p = stack_buf; p < st.sp; p++) {
        uint32_t ptag = (uint32_t)JS_VALUE_GET_TAG(*p);
        if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_GOSUB_BASE))
            *p = JS_NewInt32(ctx, (int32_t)(ptag & 0x1ffffu));
        else if (unlikely((ptag & ~0x1ffffu) == TJIT_TAG_CATCH_BASE))
            *p = JS_MKVAL(JS_TAG_CATCH_OFFSET, (int32_t)(ptag & 0x1ffffu));
    }
    for (JSValue *p = stack_buf; p + 1 < st.sp; p++) {
        if (unlikely(JS_VALUE_GET_TAG(p[1]) == TJIT_TAG_FAST_ARR_ITER)) {
            if (st.exit_kind == TJIT_EXIT_EXCEPTION && tjit_iter_proto_no_return(ctx, jrt) &&
                p + 2 < st.sp && JS_VALUE_GET_TAG(p[2]) == JS_TAG_CATCH_OFFSET &&
                JS_VALUE_GET_INT(p[2]) == 0) {
                JS_FreeValue(ctx, p[0]);
                p[0] = JS_UNDEFINED;
                p[1] = JS_UNDEFINED;
                p[2] = JS_UNDEFINED;
            } else {
                JSValue saved_exc = JS_UNINITIALIZED;
                if (st.exit_kind == TJIT_EXIT_EXCEPTION) {
                    saved_exc = rt->current_exception;
                    rt->current_exception = JS_UNINITIALIZED;
                }
                if (tjit_materialize_fast_arr_iter(ctx, p) < 0 &&
                    st.exit_kind != TJIT_EXIT_EXCEPTION)
                    st.exit_kind = TJIT_EXIT_EXCEPTION;
                if (!JS_IsUninitialized(saved_exc))
                    JS_Throw(ctx, saved_exc);
            }
        }
    }

    if (st.exit_kind == TJIT_EXIT_EXCEPTION) {
        JSValue *usp = st.sp;
        if (!JS_IsUncatchableError(rt->current_exception)) {
            while (usp > stack_buf) {
                JSValue val = *--usp;
                JS_FreeValue(ctx, val);
                if (JS_VALUE_GET_TAG(val) == JS_TAG_CATCH_OFFSET) {
                    int cpos = JS_VALUE_GET_INT(val);
                    if (cpos == 0) {
                        JS_FreeValue(ctx, usp[-1]);
                        usp--;
                        JS_IteratorClose(ctx, usp[-1], true);
                    }
                }
            }
        }
        sf->cur_pc =
            (sf->cur_pc >= b->byte_code_buf && sf->cur_pc <= b->byte_code_buf + b->byte_code_len)
                ? (uint8_t *)sf->cur_pc
                : st.pc;
        sf->cur_sp = usp;
        rt->current_stack_frame = sf->prev_frame;
        *p_done = 1;
        return JS_EXCEPTION;
    }

    /* Bailout: restore suspended state cleanly and let JS_CVMResumeEntry continue in interpreter! */
    if (st.exit_kind != TJIT_EXIT_DEBUG_BAILOUT) {
        jrt->bailouts++;
        if (++jc->bailout_streak >= 32) {
            jc->disabled = 1;
            tjit_unbind_code_frame_kind(b, jc);
            b->tjit_hotness = UINT32_MAX;
        }
    }
    sf->cur_pc = st.pc;
    sf->cur_sp = st.sp;
    rt->current_stack_frame = sf->prev_frame;
    return JS_UNDEFINED;
}

static void *tjit_alloc_coro_frame_buf(JSContext *ctx, size_t sz)
{
#ifndef FORCE_GC_AT_MALLOC
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
               !rt->malloc_state.malloc_limit && sz <= 512u)) {
        int bkt = (sz <= 256u) ? 0 : 1;
        if (likely(jrt->coro_buf_pool_n[bkt] > 0))
            return jrt->coro_buf_pool[bkt][--jrt->coro_buf_pool_n[bkt]];
        return js_malloc(ctx, bkt == 0 ? 256u : 512u);
    }
#endif
    return js_malloc(ctx, sz);
}

static void tjit_free_coro_frame_buf(JSRuntime *rt, void *ptr)
{
#ifndef FORCE_GC_AT_MALLOC
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && ptr != NULL)) {
        size_t usz = js_arena_usable_size(rt, ptr);
        if (usz >= 256u && usz <= 1024u) {
            int bkt = (usz >= 512u) ? 1 : 0;
            if (likely(jrt->coro_buf_pool_n[bkt] < 1024u)) {
                jrt->coro_buf_pool[bkt][jrt->coro_buf_pool_n[bkt]++] = ptr;
                return;
            }
        }
    }
#endif
    js_free_rt(rt, ptr);
}

static void *tjit_alloc_afunc_data(JSContext *ctx, size_t sz)
{
#ifndef FORCE_GC_AT_MALLOC
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && jrt->afunc_data_pool_n > 0 &&
               !rt->malloc_state.malloc_limit)) {
        void *p = jrt->afunc_data_pool[--jrt->afunc_data_pool_n];
        memset(p, 0, sz);
        return p;
    }
#endif
    return js_mallocz(ctx, sz);
}

static void tjit_free_afunc_data(JSRuntime *rt, void *ptr)
{
#ifndef FORCE_GC_AT_MALLOC
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->afunc_data_pool_n < 512u)) {
        jrt->afunc_data_pool[jrt->afunc_data_pool_n++] = ptr;
        return;
    }
#endif
    js_free_rt(rt, ptr);
}

static void *tjit_alloc_job2(JSContext *ctx)
{
#ifndef FORCE_GC_AT_MALLOC
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && jrt->job2_pool_n > 0 &&
               !rt->malloc_state.malloc_limit))
        return jrt->job2_pool[--jrt->job2_pool_n];
#endif
    return js_malloc(ctx, sizeof(JSJobEntry) + 2 * sizeof(JSValue));
}

static __maybe_unused int tjit_recycle_job2(JSRuntime *rt, void *e)
{
#ifndef FORCE_GC_AT_MALLOC
    TJitRuntime *jrt = rt->tjit_rt;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) && !rt->in_free &&
               !rt->malloc_state.malloc_limit && jrt->job2_pool_n < 1024u)) {
        jrt->job2_pool[jrt->job2_pool_n++] = e;
        return 1;
    }
#else
    (void)rt;
    (void)e;
#endif
    return 0;
}

static JSValue tjit_create_pair_array_fast(JSContext *ctx, JSValueConst k, JSValueConst v)
{
#if !defined(FORCE_GC_AT_MALLOC)
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    JSShape *ash = ctx->array_shape;
    if (likely(jrt && jrt->enabled && qjs_tjit_pools_allowed(rt) &&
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
        JSObject *p = NULL;
        int from_arr_pool = 0;
        if (likely(jrt->arr_pool_n > 0)) {
            p = (JSObject *)jrt->arr_pool[--jrt->arr_pool_n];
            p->shape = js_dup_shape(ash);
            from_arr_pool = 1;
        } else {
            js_trigger_gc(rt, sizeof(JSObject) + sizeof(JSProperty) + 8u * sizeof(JSValue));
            p = (JSObject *)js_malloc(ctx, sizeof(JSObject));
            if (unlikely(!p))
                goto fb_pair;
            p->prop = (JSProperty *)js_malloc(ctx, sizeof(JSProperty) *
                                                       (ash->prop_size ? ash->prop_size : 1));
            if (unlikely(!p->prop)) {
                js_free(ctx, p);
                goto fb_pair;
            }
            p->u.array.u.values = (JSValue *)js_malloc(ctx, 8u * sizeof(JSValue));
            if (unlikely(!p->u.array.u.values)) {
                js_free(ctx, p->prop);
                js_free(ctx, p);
                goto fb_pair;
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
        p->u.array.u1.size = 8;
        p->u.array.count = 2;
        p->prop[0].u.value = js_int32(2);
        p->u.array.u.values[0] = js_dup(k);
        p->u.array.u.values[1] = js_dup(v);
        JS_REF_COUNT(p) = 1;
        add_gc_object(rt, &p->header, JS_GC_OBJ_TYPE_JS_OBJECT);
        return JS_MKPTR(JS_TAG_OBJECT, p);
    }
fb_pair:;
#endif
    {
        JSValueConst args[2] = {k, v};
        return js_create_array(ctx, 2, args);
    }
}

static __maybe_unused int qjs_tjit_get_inlined_sample_frame(JSRuntime *rt,
                                                            const JSStackFrame *caller_sf,
                                                            const JSStackFrame *inner_sf,
                                                            JSFunctionBytecode **out_cb,
                                                            uint32_t *out_cpc)
{
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (!jrt || !caller_sf || !out_cb || !out_cpc)
        return 0;
    if (JS_VALUE_GET_TAG(caller_sf->cur_func) != JS_TAG_OBJECT)
        return 0;
    JSObject *cp = JS_VALUE_GET_OBJ(caller_sf->cur_func);
    if (!js_class_has_bytecode(cp->class_id))
        return 0;
    JSFunctionBytecode *cb_outer = cp->u.func.function_bytecode;
    TJitCode *jc = cb_outer ? cb_outer->tjit_code : NULL;
    if (!jc || !jc->inl_calls || jc->inl_call_cnt == 0 || jc->inl_epoch != jrt->bc_free_epoch)
        return 0;
    if (!caller_sf->cur_pc || !cb_outer->byte_code_buf ||
        caller_sf->cur_pc <= cb_outer->byte_code_buf ||
        caller_sf->cur_pc > cb_outer->byte_code_buf + cb_outer->byte_code_len)
        return 0;
    uint32_t pc_off = (uint32_t)(caller_sf->cur_pc - cb_outer->byte_code_buf - 1);
    const TJitInlineCallSite *sites = (const TJitInlineCallSite *)jc->inl_calls;
    const TJitInlineCallSite *match = NULL;
    if (jc->active_inl_call > 0 && jc->active_inl_call <= jc->inl_call_cnt) {
        const TJitInlineCallSite *cand = &sites[jc->active_inl_call - 1u];
        if (cand->caller_call_pos == pc_off)
            match = cand;
    }
    if (!match) {
        for (uint16_t i = 0; i < jc->inl_call_cnt; i++) {
            if (sites[i].caller_call_pos == pc_off) {
                match = &sites[i];
                break;
            }
        }
    }
    if (!match || !match->callee_b)
        return 0;
    JSFunctionBytecode *inl_b = (JSFunctionBytecode *)match->callee_b;
    if (inner_sf && JS_VALUE_GET_TAG(inner_sf->cur_func) == JS_TAG_OBJECT) {
        JSObject *ip = JS_VALUE_GET_OBJ(inner_sf->cur_func);
        if (js_class_has_bytecode(ip->class_id) && ip->u.func.function_bytecode == inl_b)
            return 0; /* non-inlined fallback already created a real frame */
    }
    *out_cb = inl_b;
    *out_cpc = match->callee_call_pos;
    return 1;
}

static inline __maybe_unused int tjit_linux_should_tier_up(JSFunctionBytecode *b)
{
    if (unlikely(!b->byte_code_buf))
        return 0;
    JSRuntime *rt = b->realm->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt || !jrt->enabled)
        return 0;
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_needs_bailout(rt)))
        return 0;
#endif
    if (b->tjit_code) {
        TJitCode *jc = b->tjit_code;
        if (unlikely(jc->disabled))
            return 0;
        if (!(jc->flags & TJIT_FLAG_FAST_CALL) ||
            ((jc->flags & TJIT_FLAG_NEEDS_FULL_STATE) && !(jc->flags & TJIT_FLAG_HAS_LOOP)))
            return 0;
        if (!(jc->flags & TJIT_FLAG_HAS_LOOP) &&
            (jc->bytecode_len <= 4u || (!(jc->flags & TJIT_FLAG_HAS_FCLOSURE) &&
                                        b->var_count == 0 && jc->bytecode_len <= 6u)))
            return 0;
        return 1;
    }
    if (b->tjit_hotness == UINT32_MAX)
        return 0;
    uint32_t h = b->tjit_hotness + 1u;
    return tjit_should_compile_hot(jrt, b, h);
}

static inline __maybe_unused int tjit_linux_bump_and_should_tier_up(JSFunctionBytecode *b)
{
    if (unlikely(!b->byte_code_buf))
        return 0;
    JSRuntime *rt = b->realm->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt || !jrt->enabled)
        return 0;
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_needs_bailout(rt)))
        return 0;
#endif
    if (b->tjit_code) {
        TJitCode *jc = b->tjit_code;
        if (unlikely(jc->disabled))
            return 0;
        if (!(jc->flags & TJIT_FLAG_FAST_CALL) ||
            ((jc->flags & TJIT_FLAG_NEEDS_FULL_STATE) && !(jc->flags & TJIT_FLAG_HAS_LOOP)))
            return 0;
        if (!(jc->flags & TJIT_FLAG_HAS_LOOP) &&
            (jc->bytecode_len <= 4u || (!(jc->flags & TJIT_FLAG_HAS_FCLOSURE) &&
                                        b->var_count == 0 && jc->bytecode_len <= 6u)))
            return 0;
        return 1;
    }
    if (b->tjit_hotness == UINT32_MAX)
        return 0;
    uint32_t h = b->tjit_hotness + 1u;
    if (tjit_should_compile_hot(jrt, b, h))
        return 1;
    b->tjit_hotness = h;
    return 0;
}
