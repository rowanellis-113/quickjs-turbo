/* QuickJS-Turbo TJIT Submodule: Multi-Lane Direct/Proto Call RX Stubs & Spread-Call Matcher */

static __maybe_unused int tjit_proto_call_slow(TJitState *st, JSObject *recv, JSObject *mo,
                                               int argc, JSValue *out_ret)
{
    JSContext *ctx = st->ctx;
    if (unlikely(st->sf == NULL))
        tjit_lazy_init_leaf_sf(st);
    st->sf->cur_pc = st->pc + 1;
    JSValue *call_argv = st->sp - argc;
    if (mo->class_id == JS_CLASS_C_FUNCTION && mo->u.cfunc.cproto == JS_CFUNC_generic &&
        mo->u.cfunc.c_function.generic == js_function_call && mo->u.cfunc.realm == ctx) {
        JSValue new_this = (argc >= 1) ? call_argv[0] : JS_UNDEFINED;
        int sub_argc = (argc >= 1) ? (argc - 1) : 0;
        JSValue *sub_argv = (argc >= 1) ? (call_argv + 1) : call_argv;
        JSValue recv_val = JS_MKPTR(JS_TAG_OBJECT, recv);
        JS_REF_COUNT(recv)++;
        JSValue uret = JS_UNDEFINED;
        int urc = -1;
        if (recv->class_id == JS_CLASS_C_FUNCTION && recv->u.cfunc.realm == ctx) {
            urc = tjit_invoke_cfunc_unwrapped(ctx, st, recv_val, recv, new_this, sub_argc, sub_argv,
                                              &uret);
        } else {
            urc = tjit_direct_call_coro_fn(ctx, recv_val, new_this, sub_argc, sub_argv, &uret);
            if (urc < 0)
                urc = tjit_direct_call_js(ctx, recv_val, new_this, sub_argc, sub_argv, &uret);
        }
        tjit_dec_or_free_val(ctx, recv_val);
        if (urc >= 0) {
            if (unlikely(urc != 0))
                return 1;
            for (int i = 0; i < argc; i++)
                tjit_dec_or_free_val(ctx, call_argv[i]);
            st->sp = call_argv;
            *out_ret = uret;
            return 0;
        }
    }
    JSValue func_val = JS_MKPTR(JS_TAG_OBJECT, mo);
    JSValue this_val = JS_MKPTR(JS_TAG_OBJECT, recv);
    JS_REF_COUNT(mo)++;
    JS_REF_COUNT(recv)++;
    JSValue ret;
    int drc = tjit_direct_call_coro_fn(ctx, func_val, this_val, argc, call_argv, &ret);
    if (drc < 0)
        drc = tjit_direct_call_js(ctx, func_val, this_val, argc, call_argv, &ret);
    if (drc < 0)
        drc = tjit_direct_call_cfunc(ctx, func_val, this_val, argc, call_argv, &ret);
    if (drc < 0) {
        ret = JS_CallInternal(ctx, func_val, this_val, JS_UNDEFINED, argc, call_argv, 0);
        drc = JS_IsException(ret) ? 1 : 0;
    }
    tjit_dec_or_free_val(ctx, func_val);
    tjit_dec_or_free_val(ctx, this_val);
    if (unlikely(drc != 0))
        return 1;
    for (int i = 0; i < argc; i++)
        tjit_dec_or_free_val(ctx, call_argv[i]);
    st->sp = call_argv;
    *out_ret = ret;
    return 0;
}

/* A64_GUARD_CALL_STUBS */
#ifdef __x86_64__
static __maybe_unused void tjit_emit_unlink_lazy_sf(TJitBuf *c, int32_t st_off)
{
    int32_t su_done = tb_new_label(c), su_unl = tb_new_label(c);
    x_mov_rm(c, X_RDI, X_RSP, st_off + (int32_t)offsetof(TJitState, sf));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, su_done);
    x_movzx16_rm(c, X_RAX, X_RDI, offsetof(JSStackFrame, var_ref_count));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, su_unl);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_RDI, X_RSP, st_off + (int32_t)offsetof(TJitState, sf));
    tb_bind(c, su_unl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSStackFrame, prev_frame));
    x_mov_mr(c, X_RAX, offsetof(JSRuntime, current_stack_frame), X_RDI);
    tb_bind(c, su_done);
}

static __maybe_unused void tjit_emit_decref_val_loop(TJitBuf *c, int32_t cold_free_lbl)
{
    int32_t chk4 = tb_new_label(c), step1 = tb_new_label(c), tail = tb_new_label(c);
    int32_t lp1 = tb_new_label(c), nx1 = tb_new_label(c), done = tb_new_label(c);
    tb_bind(c, chk4);
    x_cmp32_ri(c, X_RCX, 4);
    x_jcc(c, X_CC_B, tail);
    x_mov32_rm(c, X_RAX, X_RDI, 8);
    x_or32_rm(c, X_RAX, X_RDI, 24);
    x_or32_rm(c, X_RAX, X_RDI, 40);
    x_or32_rm(c, X_RAX, X_RDI, 56);
    x_jcc(c, X_CC_S, step1);
    x_add64_ri(c, X_RDI, 64);
    x_sub32_ri(c, X_RCX, 4);
    x_jcc(c, X_CC_NE, chk4);
    x_jmp(c, done);

    tb_bind(c, step1);
    {
        int32_t s1_nx = tb_new_label(c);
        x_mov32_rm(c, X_R8, X_RDI, 8);
        x_test32_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_NS, s1_nx);
        x_mov_rm(c, X_RAX, X_RDI, 0);
        {
            const TJitBitfieldLayout *bf_d = tjit_bf_layout();
            int32_t do_sub = tb_new_label(c);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
            x_jcc(c, X_CC_L, cold_free_lbl);
            x_jcc(c, X_CC_G, do_sub);
            x_cmp32_ri(c, X_R8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, do_sub);
            x_test8_mi(c, X_RAX, (int32_t)bf_d->obj_tflags1_off, bf_d->obj_tflags1_mask);
            x_jcc(c, X_CC_NE, cold_free_lbl);
            tb_bind(c, do_sub);
        }
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        tb_bind(c, s1_nx);
        x_add64_ri(c, X_RDI, 16);
        x_sub32_ri(c, X_RCX, 1);
        x_jmp(c, chk4);
    }

    tb_bind(c, tail);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, done);
    tb_bind(c, lp1);
    x_mov32_rm(c, X_R8, X_RDI, 8);
    x_test32_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_NS, nx1);
    x_mov_rm(c, X_RAX, X_RDI, 0);
    {
        const TJitBitfieldLayout *bf_d = tjit_bf_layout();
        int32_t do_sub = tb_new_label(c);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_L, cold_free_lbl);
        x_jcc(c, X_CC_G, do_sub);
        x_cmp32_ri(c, X_R8, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, do_sub);
        x_test8_mi(c, X_RAX, (int32_t)bf_d->obj_tflags1_off, bf_d->obj_tflags1_mask);
        x_jcc(c, X_CC_NE, cold_free_lbl);
        tb_bind(c, do_sub);
    }
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, nx1);
    x_add64_ri(c, X_RDI, 16);
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, lp1);
    tb_bind(c, done);
}

static inline void tjit_emit_load_undef_xmm0(TJitBuf *c)
{
    x_mov_ri32(c, X_RAX, JS_TAG_UNDEFINED);
    x_movd_xr(c, 0, X_RAX);
    x_pshufd(c, 0, 0, 0xcf);
}

static inline void tjit_emit_var_init_movdqu2(TJitBuf *c, int ptr_reg, int cnt_reg)
{
    int32_t v_done = tb_new_label(c), v_lp2 = tb_new_label(c), v_tail = tb_new_label(c);
    x_cmp32_ri(c, cnt_reg, 2);
    x_jcc(c, X_CC_B, v_tail);
    tb_bind(c, v_lp2);
    x_movdqu_mr(c, ptr_reg, 0, 0);
    x_movdqu_mr(c, ptr_reg, 16, 0);
    x_add64_ri(c, ptr_reg, 32);
    x_sub32_ri(c, cnt_reg, 2);
    x_cmp32_ri(c, cnt_reg, 2);
    x_jcc(c, X_CC_AE, v_lp2);
    tb_bind(c, v_tail);
    x_test32_rr(c, cnt_reg, cnt_reg);
    x_jcc(c, X_CC_E, v_done);
    x_movdqu_mr(c, ptr_reg, 0, 0);
    x_add64_ri(c, ptr_reg, 16);
    tb_bind(c, v_done);
}

/* Materializes arbitrary borrowed argv[0..ESI-1] (bit 2), func_obj [argv-16] (bit 4),
 * and this_obj [argv-32] (bit 8), using only RAX & RDI as clobbered scratch (saving RCX),
 * then masks EDX &= 1. */
static inline void tjit_emit_materialize_borrowed_asm(TJitBuf *c, int argv_reg)
{
    int32_t nb_lbl = tb_new_label(c), chk_th = tb_new_label(c), chk_av = tb_new_label(c);
    int32_t av_lp = tb_new_label(c), av_nx = tb_new_label(c), bd_lbl = tb_new_label(c);
    x_cmp32_ri(c, X_RDX, 1);
    x_jcc(c, X_CC_BE, nb_lbl);
    x_test32_ri(c, X_RDX, 4);
    x_jcc(c, X_CC_E, chk_th);
    x_cmp32_mi(c, argv_reg, -8, 0);
    x_jcc(c, X_CC_GE, chk_th);
    x_mov_rm(c, X_RAX, argv_reg, -16);
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);

    tb_bind(c, chk_th);
    x_test32_ri(c, X_RDX, 8);
    x_jcc(c, X_CC_E, chk_av);
    x_cmp32_mi(c, argv_reg, -24, 0);
    x_jcc(c, X_CC_GE, chk_av);
    x_mov_rm(c, X_RAX, argv_reg, -32);
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);

    tb_bind(c, chk_av);
    x_test32_ri(c, X_RDX, 2);
    x_jcc(c, X_CC_E, bd_lbl);
    x_test32_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, bd_lbl);
    x_push(c, X_RCX);
    if (argv_reg != X_RDI)
        x_mov_rr(c, X_RDI, argv_reg);
    x_mov32_rr(c, X_RCX, X_RSI);
    tb_bind(c, av_lp);
    x_cmp32_mi(c, X_RDI, 8, 0);
    x_jcc(c, X_CC_GE, av_nx);
    x_mov_rm(c, X_RAX, X_RDI, 0);
    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, av_nx);
    x_add64_ri(c, X_RDI, 16);
    x_sub32_ri(c, X_RCX, 1);
    x_jcc(c, X_CC_NE, av_lp);
    x_pop(c, X_RCX);

    tb_bind(c, bd_lbl);
    x_and32_ri(c, X_RDX, 1);
    tb_bind(c, nb_lbl);
}

static __maybe_unused void tjit_emit_thin_state_fields(TJitBuf *c, int32_t st_off, int set_arg_buf)
{
    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, ctx), X_R12);
    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, b), X_R11);
    x_mov_mi32(c, X_RSP, st_off + (int32_t)offsetof(TJitState, sf), 0);
    if (set_arg_buf)
        x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, arg_buf), X_R9);
    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, sp), X_RSP);
    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, stack_buf), X_RSP);
    x_mov_rm(c, X_RCX, X_R10, offsetof(JSObject, u.func.var_refs));
    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, var_refs), X_RCX);
    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, func_obj), X_R10);
    x_mov_mi32(c, X_RSP, st_off + (int32_t)offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
    x_movdqu_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, new_target), 0);
    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, argv), X_R9);
    x_mov32_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, argc), X_RSI);
}

static __maybe_unused void tjit_emit_pcs_epilogue(TJitBuf *c, TJitRuntime *jrt, int32_t frame_sz,
                                                  int32_t var_off, int32_t st_off,
                                                  int check_pad_args, int skip_var_decref)
{
    const int32_t argc_off = st_off + 160;
    const int32_t mo_off = st_off + 168;
    const int32_t argv_off = st_off + 176;
    int32_t l_vd = tb_new_label(c), l_fvc = tb_new_label(c), l_ad = tb_new_label(c),
            l_fac = tb_new_label(c);
    int32_t l_fn1 = tb_new_label(c), l_fnok = tb_new_label(c), l_exc = tb_new_label(c);

    x_cmp32_mi(c, X_RSP, st_off + (int32_t)offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
    x_jcc(c, X_CC_NE, l_exc);

    tjit_emit_unlink_lazy_sf(c, st_off);
    if (!skip_var_decref) {
        x_mov_rm(c, X_R11, X_RSP, st_off + (int32_t)offsetof(TJitState, b));
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        if (check_pad_args) {
            int32_t no_pad = tb_new_label(c), do_pad_dec = tb_new_label(c),
                    pcs_vc_go = tb_new_label(c);
            x_mov_rm(c, X_RDI, X_RSP, st_off + (int32_t)offsetof(TJitState, arg_buf));
            x_lea(c, X_RAX, X_RSP, var_off);
            x_cmp64_rr(c, X_RDI, X_RAX);
            x_jcc(c, X_CC_NE, no_pad);
            x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
            x_add32_rr(c, X_RCX, X_RAX);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, l_vd);
            x_jmp(c, do_pad_dec);
            tb_bind(c, no_pad);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, l_vd);
            x_mov_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, tjit_code));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, pcs_vc_go);
            x_test32_mi(c, X_RAX, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
            x_jcc(c, X_CC_NE, l_vd);
            tb_bind(c, pcs_vc_go);
            tb_bind(c, do_pad_dec);
        } else {
            int32_t pcs_vc_go = tb_new_label(c);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, l_vd);
            x_mov_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, tjit_code));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, pcs_vc_go);
            x_test32_mi(c, X_RAX, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
            x_jcc(c, X_CC_NE, l_vd);
            tb_bind(c, pcs_vc_go);
        }
        x_lea(c, X_RDI, X_RSP, var_off);
        tjit_emit_decref_val_loop(c, l_fvc);
        tb_bind(c, l_vd);
    }

    x_mov_rm(c, X_R9, X_RSP, argv_off);
    x_mov_rm(c, X_RSI, X_RSP, argc_off);
    x_mov_rr(c, X_RAX, X_RSI);
    x_shr64_ri(c, X_RAX, 32);
    x_jcc(c, X_CC_NE, l_ad);
    x_test32_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, l_ad);
    x_mov_rr(c, X_RDI, X_R9);
    x_mov32_rr(c, X_RCX, X_RSI);
    tjit_emit_decref_val_loop(c, l_fac);
    tb_bind(c, l_ad);

    x_mov_rm(c, X_R10, X_RSP, mo_off);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, l_fn1);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jmp(c, l_fnok);
    tb_bind(c, l_fn1);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R10);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R9, X_RSP, argv_off);
    tb_bind(c, l_fnok);

    x_mov_rr(c, X_R13, X_R9);
    x_load_jsval(c, X_RAX, X_RDX, X_RSP, st_off + (int32_t)offsetof(TJitState, result));
    x_add64_ri(c, X_RSP, frame_sz);
    x_ret(c);

    if (!skip_var_decref) {
        tb_bind(c, l_fvc);
        x_mov_rr(c, X_RSI, X_RDI);
        x_mov32_rr(c, X_RDX, X_RCX);
        x_mov_rr(c, X_RDI, X_R12);
        tjit_emit_call_free_vals(c, jrt);
        x_jmp(c, l_vd);
    } else {
        (void)l_vd;
        (void)l_fvc;
    }

    tb_bind(c, l_fac);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov32_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_mov_rm(c, X_R9, X_RSP, argv_off);
    x_jmp(c, l_ad);

    tb_bind(c, l_exc);
    {
        int32_t nm = tb_new_label(c);
        x_mov_rm(c, X_RAX, X_RSP, argc_off);
        x_shr64_ri(c, X_RAX, 32);
        x_jcc(c, X_CC_E, nm);
        x_mov_rm(c, X_RDI, X_RSP, argv_off);
        x_mov32_rm(c, X_RSI, X_RSP, argc_off);
        x_mov_ri32(c, X_RDX, 2);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, nm);
    }
    x_lea(c, X_RDI, X_RSP, st_off);
    x_mov_rr(c, X_RSI, X_RSP);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    x_call_c_reg(c, X_RAX);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rm(c, X_RSI, X_RSP, mo_off);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, frame_sz);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_EXC_TAG);
    x_ret(c);
}

static __maybe_unused void tjit_emit_pcs_thin_lane(TJitBuf *c, TJitRuntime *jrt, int32_t lane_lbl,
                                                   int32_t next_lane_lbl, int32_t slow_lbl,
                                                   int32_t stack_pad, int32_t frame_sz,
                                                   int32_t var_off, int32_t st_off, int unroll4,
                                                   int skip_var_decref)
{
    tb_bind(c, lane_lbl);
    x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
    x_cmp32_rr(c, X_RSI, X_RAX);
    x_jcc(c, X_CC_B, next_lane_lbl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, stack_limit));
    x_add64_ri(c, X_RAX, stack_pad * TJIT_STACK_MARGIN_SCALE);
    x_cmp64_rr(c, X_RSP, X_RAX);
    x_jcc(c, X_CC_B, slow_lbl);

    x_sub64_ri(c, X_RSP, frame_sz);
    x_add32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_mov_mr(c, X_RSP, st_off + 160, X_RSI);
    x_mov_mr(c, X_RSP, st_off + 168, X_R10);
    x_mov_mr(c, X_RSP, st_off + 176, X_R9);
    x_mov_mr(c, X_RSP, st_off + 184, X_RBX);
    x_mov_mr(c, X_RSP, st_off + 192, X_RCX);

    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, this_obj), X_R8);
    x_mov_mi32(c, X_RSP, st_off + (int32_t)offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);

    x_lea(c, X_RDX, X_RSP, var_off);
    x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, var_buf), X_RDX);
    tjit_emit_load_undef_xmm0(c);
    if (unroll4 == 2) {
        /* Z3b: Zero-local prototype method lane (`var_count == 0`): zero var_count load & zero slot stores! */
    } else {
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        if (unroll4) {
            int32_t v0 = tb_new_label(c);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, v0);
            for (int k = 0; k < 4; k++) {
                x_movdqu_mr(c, X_RSP, var_off + k * 16, 0);
                if (k < 3) {
                    x_cmp32_ri(c, X_RCX, k + 1);
                    x_jcc(c, X_CC_E, v0);
                }
            }
            tb_bind(c, v0);
        } else {
            tjit_emit_var_init_movdqu2(c, X_RDX, X_RCX);
        }
    }

    tjit_emit_thin_state_fields(c, st_off, 1);
    x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitCode, entry));
    x_lea(c, X_RDI, X_RSP, st_off);
    x_call_reg(c, X_RAX);
    tjit_emit_pcs_epilogue(c, jrt, frame_sz, var_off, st_off, 0, skip_var_decref);
}

static __maybe_unused void tjit_emit_dcs_thin_epilogue(TJitBuf *c, TJitRuntime *jrt,
                                                       int32_t frame_sz, int32_t var_off,
                                                       int32_t st_off, int lazy_sf_on_exc,
                                                       int32_t *out_vd_lbl, int32_t *out_exc_lbl)
{
    const int32_t argc_off = st_off + 160;
    const int32_t mode_off = st_off + 168;
    const int32_t argv_off = st_off + 176;
    int32_t l_vd = tb_new_label(c), l_fvc = tb_new_label(c), l_ad = tb_new_label(c),
            l_fac = tb_new_label(c);
    int32_t l_rel_th = tb_new_label(c), l_res_m = tb_new_label(c), l_res_dn = tb_new_label(c);
    int32_t l_exc = tb_new_label(c);
    if (out_vd_lbl)
        *out_vd_lbl = l_vd;
    if (out_exc_lbl)
        *out_exc_lbl = l_exc;

    x_cmp32_mi(c, X_RSP, st_off + (int32_t)offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
    x_jcc(c, X_CC_NE, l_exc);

    tjit_emit_unlink_lazy_sf(c, st_off);

    x_mov32_rm(c, X_RCX, X_RSP, mode_off + 4);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, l_vd);
    x_lea(c, X_RDI, X_RSP, var_off);
    tjit_emit_decref_val_loop(c, l_fvc);
    tb_bind(c, l_vd);

    x_mov_rm(c, X_R9, X_RSP, argv_off);
    x_mov32_rm(c, X_RDX, X_RSP, mode_off);
    x_cmp32_ri(c, X_RDX, 6);
    x_jcc(c, X_CC_E, l_rel_th);
    x_cmp32_ri(c, X_RDX, 15);
    x_jcc(c, X_CC_E, l_res_m);

    x_test32_ri(c, X_RDX, 2);
    x_jcc(c, X_CC_NE, l_ad);
    x_mov32_rm(c, X_RSI, X_RSP, argc_off);
    x_test32_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, l_ad);
    x_mov_rr(c, X_RDI, X_R9);
    x_mov32_rr(c, X_RCX, X_RSI);
    tjit_emit_decref_val_loop(c, l_fac);
    tb_bind(c, l_ad);

    {
        int32_t l_fn1 = tb_new_label(c), l_fnok = tb_new_label(c), l_th1 = tb_new_label(c);
        x_test32_ri(c, X_RDX, 4);
        x_jcc(c, X_CC_NE, l_fnok);
        x_mov_rm(c, X_R10, X_R9, -16);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, l_fn1);
        x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jmp(c, l_fnok);
        tb_bind(c, l_fn1);
        x_mov_rr(c, X_RDI, X_R12);
        x_lea(c, X_RSI, X_R9, -16);
        x_mov_ri32(c, X_RDX, 1);
        tjit_emit_call_free_vals(c, jrt);
        x_mov_rm(c, X_R9, X_RSP, argv_off);
        x_mov32_rm(c, X_RDX, X_RSP, mode_off);
        tb_bind(c, l_fnok);

        x_test32_ri(c, X_RDX, 1);
        x_jcc(c, X_CC_E, l_rel_th);
        x_test32_ri(c, X_RDX, 8);
        x_jcc(c, X_CC_NE, l_res_m);
        x_cmp32_mi(c, X_R9, -24, 0);
        x_jcc(c, X_CC_GE, l_res_m);
        x_mov_rm(c, X_RAX, X_R9, -32);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, l_th1);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jmp(c, l_res_m);
        tb_bind(c, l_th1);
        x_mov_rr(c, X_RDI, X_R12);
        x_lea(c, X_RSI, X_R9, -32);
        x_mov_ri32(c, X_RDX, 1);
        tjit_emit_call_free_vals(c, jrt);
        x_mov_rm(c, X_R9, X_RSP, argv_off);
        x_jmp(c, l_res_m);
    }
    tb_bind(c, l_rel_th);
    x_load_jsval(c, X_RAX, X_RCX, X_RSP, st_off + (int32_t)offsetof(TJitState, result));
    x_store_jsval(c, X_R9, -16, X_RAX, X_RCX);
    x_mov_rr(c, X_R13, X_R9);
    x_jmp(c, l_res_dn);
    tb_bind(c, l_res_m);
    x_load_jsval(c, X_RAX, X_RCX, X_RSP, st_off + (int32_t)offsetof(TJitState, result));
    x_store_jsval(c, X_R9, -32, X_RAX, X_RCX);
    x_lea(c, X_R13, X_R9, -16);
    tb_bind(c, l_res_dn);
    x_add64_ri(c, X_RSP, frame_sz);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, l_fvc);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov32_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_jmp(c, l_vd);

    tb_bind(c, l_fac);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov32_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_mov_rm(c, X_R9, X_RSP, argv_off);
    x_mov32_rm(c, X_RDX, X_RSP, mode_off);
    x_jmp(c, l_ad);

    tb_bind(c, l_exc);
    {
        int32_t nm = tb_new_label(c);
        x_mov32_rm(c, X_RDX, X_RSP, mode_off);
        x_test32_ri(c, X_RDX, 14);
        x_jcc(c, X_CC_E, nm);
        x_mov_rm(c, X_RDI, X_RSP, argv_off);
        x_mov32_rm(c, X_RSI, X_RSP, argc_off);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, nm);
    }
    if (lazy_sf_on_exc) {
        int32_t cpe_sf = tb_new_label(c);
        x_cmp64_mi32(c, X_RSP, st_off + (int32_t)offsetof(TJitState, sf), 0);
        x_jcc(c, X_CC_NE, cpe_sf);
        x_lea(c, X_RDI, X_RSP, st_off);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, cpe_sf);
        x_mov_rm(c, X_RAX, X_RSP, argv_off);
        x_mov_mr(c, X_RSP, st_off + (int32_t)offsetof(TJitState, arg_buf), X_RAX);
    }
    x_lea(c, X_RDI, X_RSP, st_off);
    x_mov_rr(c, X_RSI, X_RSP);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, frame_sz);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);
}

static __maybe_unused uint8_t *tjit_ensure_proto_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->proto_call_stub)
        return jrt->proto_call_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t proto_slow_lbl = tb_new_label(c);
    int32_t do_t2_up = tb_new_label(c);
    int32_t after_t2 = tb_new_label(c);
    int32_t pcs_lane0 = tb_new_label(c); /* 552B Thin-Tiny (stack<=8, var<=4, arg<=8) */
    int32_t pcs_lane4 = tb_new_label(c); /* 552B Thin-Tiny Zero-Ref-Locals */
    int32_t pcs_lane5 = tb_new_label(c); /* 488B Thin-Tiny Zero-Locals (var_count == 0) */
    int32_t pcs_lane1 = tb_new_label(c); /* 872B Thin-Compact (stack<=20, var<=16, arg<=8) */
    int32_t pcs_lane2 = tb_new_label(c); /* 1704B Thin-Full (stack<=24, var<=64, arg+var<=64) */
    int32_t pcs_after_r9 = tb_new_label(c);
    int32_t pcs_borrow_entry = tb_new_label(c);
    int32_t pcs_bmat_lbl = tb_new_label(c);
    int32_t pcs_fnc_lbl = tb_new_label(c);
    int32_t pcs_bfnc_lbl = tb_new_label(c);

    /* ABI:
     *   RBX = caller TJitState*, R12 = JSContext*, R13 = caller sp (call_argv + argc*16)
     *   R8  = JSObject *recv (borrowed from caller this_obj or unaliased slot, ZERO RC churn!)
     *   R10 = JSObject *mo   (prototype method object)
     *   RSI = argc
     *   RCX = caller pc (bc + call_pos)
     * Returns:
     *   Normal: RAX = result.u64, EDX = result.tag, R13 = call_argv
     *   Exception: EDX = TJIT_MEGA_EXC_TAG, R13 unchanged (call_argv + argc*16 for caller unwind!) */
    x_arch_entry(c);
#ifdef QJS_DEBUGGER
    int32_t pcs_dbg_ok = tb_new_label(c), pcs_dbg_chk = tb_new_label(c);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
    x_jcc(c, X_CC_NE, pcs_dbg_chk);
    tb_bind(c, pcs_dbg_ok);
#endif
    /* R9 = call_argv = R13 - RSI * 16 (zero upper 32 bits of RSI for normal non-borrowed entry) */
    x_mov32_rr(c, X_RSI, X_RSI);
    x_mov32_rr(c, X_RAX, X_RSI);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rr(c, X_R9, X_R13);
    x_sub64_rr(c, X_R9, X_RAX);
    tb_bind(c, pcs_after_r9);

    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
    x_jcc(c, X_CC_E, pcs_fnc_lbl);
    x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
    x_jcc(c, X_CC_NE, proto_slow_lbl);
    x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
    x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
    x_jcc(c, X_CC_NE, proto_slow_lbl);
    int32_t pcs_t2_cd_tramp_lbl = tb_new_label(c);
    x_mov_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, tjit_code));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, proto_slow_lbl);
    tb_bind(c, after_t2);
    x_jmp_rm(c, X_RDI, offsetof(TJitCode, proto_call_entry));

    tjit_emit_pcs_thin_lane(c, jrt, pcs_lane0, pcs_lane1, proto_slow_lbl, 1536, 552, 128, 352, 1,
                            0);
    tjit_emit_pcs_thin_lane(c, jrt, pcs_lane4, pcs_lane1, proto_slow_lbl, 1536, 552, 128, 352, 1,
                            1);
    tjit_emit_pcs_thin_lane(c, jrt, pcs_lane5, pcs_lane1, proto_slow_lbl, 1536, 488, 128, 288, 2,
                            1);
    tjit_emit_pcs_thin_lane(c, jrt, pcs_lane1, pcs_lane2, proto_slow_lbl, 2048, 936, 320, 736, 0,
                            0);

    /* ---- PCS Lane 2: 1896B Thin-Full (stack<=32, var<=64, under-applied + lazy var_refs[8]) ---- */
    tb_bind(c, pcs_lane2);
    {
        int32_t l2_uok = tb_new_label(c), l2_under = tb_new_label(c);
        int32_t l2_ptrs = tb_new_label(c);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_AE, l2_uok);
        x_push(c, X_RCX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_add32_rr(c, X_RAX, X_RCX);
        x_pop(c, X_RCX);
        x_cmp32_ri(c, X_RAX, 64);
        x_jcc(c, X_CC_A, proto_slow_lbl);
        tb_bind(c, l2_uok);

        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, stack_limit));
        x_add64_ri(c, X_RAX, 4608 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rr(c, X_RSP, X_RAX);
        x_jcc(c, X_CC_B, proto_slow_lbl);

        x_sub64_ri(c, X_RSP, 1896);
        tjit_emit_load_undef_xmm0(c);
        x_add32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_mov_mr(c, X_RSP, 1856, X_RSI);
        x_mov_mr(c, X_RSP, 1864, X_R10);
        x_mov_mr(c, X_RSP, 1872, X_R9);
        x_mov_mr(c, X_RSP, 1880, X_RBX); /* 1696 + 184 */
        x_mov_mr(c, X_RSP, 1888, X_RCX); /* 1696 + 192 */

        x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, this_obj), X_R8);
        x_mov_mi32(c, X_RSP, 1696 + offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);

        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RCX);
        x_jcc(c, X_CC_B, l2_under);

        x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, arg_buf), X_R9);
        x_lea(c, X_RDX, X_RSP, 512);
        x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, var_buf), X_RDX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        tjit_emit_var_init_movdqu2(c, X_RDX, X_RCX);
        x_jmp(c, l2_ptrs);

        tb_bind(c, l2_under);
        {
            int32_t pu = tb_new_label(c), pcp = tb_new_label(c), pul = tb_new_label(c);
            x_lea(c, X_RDX, X_RSP, 512);
            x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, arg_buf), X_RDX);
            x_mov_rr(c, X_RAX, X_RCX);
            x_shl64_ri(c, X_RAX, 4);
            x_add64_rr(c, X_RAX, X_RDX);
            x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, var_buf), X_RAX);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, pu);
            x_mov_rr(c, X_R8, X_R9);
            x_mov32_rr(c, X_RAX, X_RSI);
            tb_bind(c, pcp);
            x_mov_rm(c, X_RCX, X_R8, 0);
            x_mov_mr(c, X_RDX, 0, X_RCX);
            x_mov32_rm(c, X_RCX, X_R8, 8);
            x_mov32_mr(c, X_RDX, 8, X_RCX);
            {
                int32_t nd = tb_new_label(c);
                x_test32_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_NS, nd);
                x_mov_rm(c, X_RCX, X_R8, 0);
                x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                tb_bind(c, nd);
            }
            x_add64_ri(c, X_R8, 16);
            x_add64_ri(c, X_RDX, 16);
            x_sub32_ri(c, X_RAX, 1);
            x_jcc(c, X_CC_NE, pcp);
            tb_bind(c, pu);
            x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
            x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_count));
            x_add32_rr(c, X_RCX, X_RAX);
            x_sub32_rr(c, X_RCX, X_RSI);
            tb_bind(c, pul);
            x_mov_mi32(c, X_RDX, 0, 0);
            x_mov_mi32(c, X_RDX, 8, JS_TAG_UNDEFINED);
            x_add64_ri(c, X_RDX, 16);
            x_sub32_ri(c, X_RCX, 1);
            x_jcc(c, X_CC_NE, pul);
        }

        tb_bind(c, l2_ptrs);
        tjit_emit_load_undef_xmm0(c);
        tjit_emit_thin_state_fields(c, 1696, 0);

        x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitCode, entry));
        x_lea(c, X_RDI, X_RSP, 1696);
        x_call_reg(c, X_RAX);
        tjit_emit_pcs_epilogue(c, jrt, 1896, 512, 1696, 1, 0);
    }

    tb_bind(c, pcs_t2_cd_tramp_lbl);
    {
        int32_t ptr_go = tb_new_label(c);
        x_cmp32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 0);
        x_jcc(c, X_CC_E, ptr_go);
        x_sub32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 1);
        x_jcc(c, X_CC_E, do_t2_up);
        tb_bind(c, ptr_go);
        x_movzx8_rm(c, X_RAX, X_RDI, offsetof(TJitCode, pcs_lane_idx));
        x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)&jrt->pcs_lanes[0]);
        x_mov_rm_idx(c, X_RAX, X_RDX, X_RAX, 3, 0);
        x_jmp_reg(c, X_RAX);
    }

    tb_bind(c, do_t2_up);
    x_sub64_ri(c, X_RSP, 56);
    x_mov_mr(c, X_RSP, 0, X_RSI);
    x_mov_mr(c, X_RSP, 8, X_RCX);
    x_mov_mr(c, X_RSP, 16, X_R8);
    x_mov_mr(c, X_RSP, 24, X_R9);
    x_mov_mr(c, X_RSP, 32, X_R10);
    x_mov_mr(c, X_RSP, 40, X_R11);
    x_mov_rr(c, X_RDI, X_R10);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
    x_call_c_reg(c, X_RAX);
    x_mov_rr(c, X_RDI, X_RAX);
    x_mov_rm(c, X_RSI, X_RSP, 0);
    x_mov_rm(c, X_RCX, X_RSP, 8);
    x_mov_rm(c, X_R8, X_RSP, 16);
    x_mov_rm(c, X_R9, X_RSP, 24);
    x_mov_rm(c, X_R10, X_RSP, 32);
    x_mov_rm(c, X_R11, X_RSP, 40);
    x_add64_ri(c, X_RSP, 56);
    x_jmp(c, after_t2);

    /* ---- PCS Lane 3: C Slow Fallback (tjit_proto_call_slow) ---- */
    tb_bind(c, proto_slow_lbl);
    {
        int32_t ps_exc = tb_new_label(c);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
        x_sub64_ri(c, X_RSP, 24);  /* [rsp + 0..15] = JSValue out_ret, 24 + 8 = 32B aligned! */
        x_mov_rr(c, X_RCX, X_RSI); /* arg4 = argc */
        x_mov_rr(c, X_RDX, X_R10); /* arg3 = mo */
        x_mov_rr(c, X_RSI, X_R8);  /* arg2 = recv */
        x_mov_rr(c, X_RDI, X_RBX); /* arg1 = st */
        x_mov_rr(c, X_R8, X_RSP);  /* arg5 = &out_ret */
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_proto_call_slow);
        x_call_c_reg(c, X_RAX);
        x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, sp));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, ps_exc);
        x_load_jsval(c, X_RAX, X_RDX, X_RSP, 0);
        x_add64_ri(c, X_RSP, 24);
        x_ret(c);
        tb_bind(c, ps_exc);
        x_add64_ri(c, X_RSP, 24);
        x_mov_ri32(c, X_RDX, TJIT_MEGA_EXC_TAG);
        x_ret(c);
    }
#ifdef QJS_DEBUGGER
    tb_bind(c, pcs_dbg_chk);
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);
    x_jcc(c, X_CC_NE, proto_slow_lbl);
    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
    x_jcc(c, X_CC_E, pcs_dbg_ok);
    x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
    x_jcc(c, X_CC_NE, proto_slow_lbl);
    x_jmp(c, pcs_dbg_ok);
#endif

    /* ---- C1a: Zero-RC Borrowed-Args Entry (`proto_call_borrow_stub`) ---- */
    x_align_code_nop(c, 15u);
    tb_bind(c, pcs_borrow_entry);
    x_arch_entry(c);
    {
        int32_t pb_go = tb_new_label(c);
        x_mov32_rr(c, X_RSI, X_RSI);
        x_mov32_rr(c, X_RAX, X_RSI);
        x_shl64_ri(c, X_RAX, 4);
        x_mov_rr(c, X_R9, X_R13);
        x_sub64_rr(c, X_R9, X_RAX);
#ifdef QJS_DEBUGGER
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
        x_jcc(c, X_CC_NE, pcs_bmat_lbl);
#endif
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
        x_jcc(c, X_CC_E, pcs_bfnc_lbl);
        x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
        x_jcc(c, X_CC_NE, pcs_bmat_lbl);
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
        x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
        x_jcc(c, X_CC_NE, pcs_bmat_lbl);
        x_mov_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, tjit_code));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, pcs_bmat_lbl);
        x_test32_mi(c, X_RDI, offsetof(TJitCode, flags), TJIT_FLAG_BORROW_PCS);
        x_jcc(c, X_CC_E, pcs_bmat_lbl);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_B, pcs_bmat_lbl);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, stack_limit));
        x_add64_ri(c, X_RAX, 4608 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rr(c, X_RSP, X_RAX);
        x_jcc(c, X_CC_B, pcs_bmat_lbl);
        int32_t pb_cd_nz = tb_new_label(c);
        x_cmp32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 0);
        x_jcc(c, X_CC_NE, pb_cd_nz);
        tb_bind(c, pb_go);
        x_mov_ri64(c, X_RAX, (uint64_t)1u << 32);
        x_or64_rr(c, X_RSI, X_RAX);
        x_jmp_rm(c, X_RDI, offsetof(TJitCode, proto_call_entry));

        tb_bind(c, pb_cd_nz);
        x_cmp32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 1);
        x_jcc(c, X_CC_E, pcs_bmat_lbl);
        x_sub32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 1);
        x_mov_ri64(c, X_RAX, (uint64_t)1u << 32);
        x_or64_rr(c, X_RSI, X_RAX);
        x_movzx8_rm(c, X_RAX, X_RDI, offsetof(TJitCode, pcs_lane_idx));
        x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)&jrt->pcs_lanes[0]);
        x_mov_rm_idx(c, X_RAX, X_RDX, X_RAX, 3, 0);
        x_jmp_reg(c, X_RAX);

        /* W1b: Zero-RC Function.prototype.call peeling inside proto_call_borrow_stub & proto_call_stub */
        tb_bind(c, pcs_bfnc_lbl);
        {
            int32_t pbf_obj = tb_new_label(c), pbf_go = tb_new_label(c);
            int32_t pbf_exc = tb_new_label(c), pbf_edn = tb_new_label(c);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, pcs_bmat_lbl);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)js_function_call);
            x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.c_function), X_RAX);
            x_jcc(c, X_CC_NE, pcs_bmat_lbl);
            x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.realm), X_R12);
            x_jcc(c, X_CC_NE, pcs_bmat_lbl);
            x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
            x_jcc(c, X_CC_NE, pcs_bmat_lbl);
            x_mov_rm(c, X_R11, X_R8, offsetof(JSObject, u.func.function_bytecode));
            x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
            x_jcc(c, X_CC_NE, pcs_bmat_lbl);
            x_mov_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, tjit_code));
            x_test64_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_E, pcs_bmat_lbl);
            x_test32_mi(c, X_RDI, offsetof(TJitCode, flags), TJIT_FLAG_BORROW_PCS);
            x_jcc(c, X_CC_E, pcs_bmat_lbl);
            x_cmp32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 1);
            x_jcc(c, X_CC_E, pcs_bmat_lbl);
            x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
            x_add32_ri(c, X_RAX, 1);
            x_cmp32_rr(c, X_RSI, X_RAX);
            x_jcc(c, X_CC_B, pcs_bmat_lbl);
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, stack_limit));
            x_add64_ri(c, X_RAX, 4608 * TJIT_STACK_MARGIN_SCALE);
            x_cmp64_rr(c, X_RSP, X_RAX);
            x_jcc(c, X_CC_B, pcs_bmat_lbl);
            x_mov32_rm(c, X_RDX, X_R9, 8);
            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_E, pbf_obj);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_S, pcs_bmat_lbl);
            x_test32_mi(c, X_RDI, offsetof(TJitCode, flags), TJIT_FLAG_USES_THIS);
            x_jcc(c, X_CC_NE, pcs_bmat_lbl);
            x_mov_rr(c, X_R10, X_R8);
            x_jmp(c, pbf_go);
            tb_bind(c, pbf_obj);
            x_mov_rr(c, X_R10, X_R8);
            x_mov_rm(c, X_R8, X_R9, 0);
            tb_bind(c, pbf_go);
            x_sub64_ri(c, X_RSP, 24);
            x_mov_mr(c, X_RSP, 0, X_R9);
            x_add64_ri(c, X_R9, 16);
            x_sub32_ri(c, X_RSI, 1);
            x_mov_ri64(c, X_RAX, (uint64_t)1u << 32);
            x_or64_rr(c, X_RSI, X_RAX);
            {
                int32_t pbf_cd_nz = tb_new_label(c), pbf_do_call = tb_new_label(c);
                x_cmp32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 0);
                x_jcc(c, X_CC_NE, pbf_cd_nz);
                x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitCode, proto_call_entry));
                x_jmp(c, pbf_do_call);
                tb_bind(c, pbf_cd_nz);
                x_sub32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 1);
                x_movzx8_rm(c, X_RAX, X_RDI, offsetof(TJitCode, pcs_lane_idx));
                x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)&jrt->pcs_lanes[0]);
                x_mov_rm_idx(c, X_RAX, X_RDX, X_RAX, 3, 0);
                tb_bind(c, pbf_do_call);
                x_call_reg(c, X_RAX);
            }
            x_cmp32_ri(c, X_RDX, TJIT_MEGA_EXC_TAG);
            x_jcc(c, X_CC_E, pbf_exc);
            x_sub64_ri(c, X_R13, 16);
            x_add64_ri(c, X_RSP, 24);
            x_ret(c);
            tb_bind(c, pbf_exc);
            x_mov_rm(c, X_RCX, X_RSP, 0);
            x_cmp32_mi(c, X_RCX, 8, 0);
            x_jcc(c, X_CC_GE, pbf_edn);
            x_mov_rm(c, X_RAX, X_RCX, 0);
            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            tb_bind(c, pbf_edn);
            x_add64_ri(c, X_RSP, 24);
            x_ret(c);
        }
        tb_bind(c, pcs_fnc_lbl);
        {
            int32_t pf_obj = tb_new_label(c), pf_go = tb_new_label(c);
            int32_t pf_exc = tb_new_label(c), pf_ok = tb_new_label(c), pf_free = tb_new_label(c);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, proto_slow_lbl);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)js_function_call);
            x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.c_function), X_RAX);
            x_jcc(c, X_CC_NE, proto_slow_lbl);
            x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.realm), X_R12);
            x_jcc(c, X_CC_NE, proto_slow_lbl);
            x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
            x_jcc(c, X_CC_NE, proto_slow_lbl);
            x_mov_rm(c, X_R11, X_R8, offsetof(JSObject, u.func.function_bytecode));
            x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
            x_jcc(c, X_CC_NE, proto_slow_lbl);
            x_mov_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, tjit_code));
            x_test64_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_E, proto_slow_lbl);
            x_cmp32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 1);
            x_jcc(c, X_CC_E, proto_slow_lbl);
            x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
            x_add32_ri(c, X_RAX, 1);
            x_cmp32_rr(c, X_RSI, X_RAX);
            x_jcc(c, X_CC_B, proto_slow_lbl);
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, stack_limit));
            x_add64_ri(c, X_RAX, 4608 * TJIT_STACK_MARGIN_SCALE);
            x_cmp64_rr(c, X_RSP, X_RAX);
            x_jcc(c, X_CC_B, proto_slow_lbl);
            x_mov32_rm(c, X_RDX, X_R9, 8);
            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_E, pf_obj);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_S, proto_slow_lbl);
            x_test32_mi(c, X_RDI, offsetof(TJitCode, flags), TJIT_FLAG_USES_THIS);
            x_jcc(c, X_CC_NE, proto_slow_lbl);
            x_mov_rr(c, X_R10, X_R8);
            x_jmp(c, pf_go);
            tb_bind(c, pf_obj);
            x_mov_rr(c, X_R10, X_R8);
            x_mov_rm(c, X_R8, X_R9, 0);
            tb_bind(c, pf_go);
            x_sub64_ri(c, X_RSP, 24);
            x_mov_mr(c, X_RSP, 0, X_R9);
            x_add64_ri(c, X_R9, 16);
            x_sub32_ri(c, X_RSI, 1);
            {
                int32_t pf_cd_nz = tb_new_label(c), pf_do_call = tb_new_label(c);
                x_cmp32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 0);
                x_jcc(c, X_CC_NE, pf_cd_nz);
                x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitCode, proto_call_entry));
                x_jmp(c, pf_do_call);
                tb_bind(c, pf_cd_nz);
                x_sub32_mi(c, X_RDI, offsetof(TJitCode, tier2_countdown), 1);
                x_movzx8_rm(c, X_RAX, X_RDI, offsetof(TJitCode, pcs_lane_idx));
                x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)&jrt->pcs_lanes[0]);
                x_mov_rm_idx(c, X_RAX, X_RDX, X_RAX, 3, 0);
                tb_bind(c, pf_do_call);
                x_call_reg(c, X_RAX);
            }
            x_cmp32_ri(c, X_RDX, TJIT_MEGA_EXC_TAG);
            x_jcc(c, X_CC_E, pf_exc);
            x_mov_rm(c, X_RCX, X_RSP, 0);
            x_cmp32_mi(c, X_RCX, 8, 0);
            x_jcc(c, X_CC_GE, pf_ok);
            x_mov_rm(c, X_R8, X_RCX, 0);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, pf_free);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jmp(c, pf_ok);
            tb_bind(c, pf_free);
            x_mov_mr(c, X_RSP, 8, X_RAX);
            x_mov_mr(c, X_RSP, 16, X_RDX);
            x_mov_rr(c, X_RDI, X_R12);
            x_mov_rr(c, X_RSI, X_RCX);
            x_mov_ri32(c, X_RDX, 1);
            tjit_emit_call_free_vals(c, jrt);
            x_mov_rm(c, X_RAX, X_RSP, 8);
            x_mov_rm(c, X_RDX, X_RSP, 16);
            tb_bind(c, pf_ok);
            x_sub64_ri(c, X_R13, 16);
            x_add64_ri(c, X_RSP, 24);
            x_ret(c);
            tb_bind(c, pf_exc);
            x_add64_ri(c, X_RSP, 24);
            x_ret(c);
        }

        tb_bind(c, pcs_bmat_lbl);
        x_sub64_ri(c, X_RSP, 56);
        x_mov_mr(c, X_RSP, 0, X_RSI);
        x_mov_mr(c, X_RSP, 8, X_RCX);
        x_mov_mr(c, X_RSP, 16, X_R8);
        x_mov_mr(c, X_RSP, 24, X_R9);
        x_mov_mr(c, X_RSP, 32, X_R10);
        x_mov_rr(c, X_RDI, X_R9);
        x_mov_ri32(c, X_RDX, 2);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
        x_call_c_reg(c, X_RAX);
        x_mov_rm(c, X_RSI, X_RSP, 0);
        x_mov_rm(c, X_RCX, X_RSP, 8);
        x_mov_rm(c, X_R8, X_RSP, 16);
        x_mov_rm(c, X_R9, X_RSP, 24);
        x_mov_rm(c, X_R10, X_RSP, 32);
        x_add64_ri(c, X_RSP, 56);
#ifdef QJS_DEBUGGER
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
        x_jcc(c, X_CC_NE, proto_slow_lbl);
#endif
        x_jmp(c, pcs_after_r9);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "proto_call_stub");
    if (rx) {
        jrt->proto_call_stub = rx;
        jrt->proto_call_borrow_stub = rx + buf.labels[pcs_borrow_entry];
        jrt->pcs_lanes[0] = rx + buf.labels[pcs_lane0];
        jrt->pcs_lanes[1] = rx + buf.labels[pcs_lane1];
        jrt->pcs_lanes[2] = rx + buf.labels[pcs_lane2];
        jrt->pcs_lanes[3] = rx + buf.labels[proto_slow_lbl];
        jrt->pcs_lanes[4] = rx + buf.labels[pcs_lane4];
        jrt->pcs_lanes[5] = rx + buf.labels[pcs_lane5];
        jrt->pcs_t2_cd_tramp = rx + buf.labels[pcs_t2_cd_tramp_lbl];
    }
    tb_free(&buf);
    return rx;
}

static __maybe_unused uint8_t *tjit_build_direct_call_stub_unified(TJitRuntime *jrt)
{
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t t2_entry_lbl = tb_new_label(c);
    int32_t dispatch_jc_lbl = tb_new_label(c);
    int32_t non_bc_cic = tb_new_label(c);
    int32_t do_t2_upgrade = tb_new_label(c);
    int32_t after_t2_chk = tb_new_label(c);
    int32_t try_cfunc_lbl = tb_new_label(c);
    int32_t slow_lbl = tb_new_label(c);
    int32_t dcs_go_lbl = tb_new_label(c);
    int32_t dcs_bchk_lbl = tb_new_label(c);

    int32_t lane_tiny_nothis = tb_new_label(c), lane_tiny_this = tb_new_label(c);
    int32_t lane_tiny_nr_nothis = tb_new_label(c), lane_tiny_nr_this = tb_new_label(c);
    int32_t tiny_common_fnc_lbl = tb_new_label(c), nr_common_fnc_lbl = tb_new_label(c);
    int32_t tl_vd_shared = -1, tl_exc_shared = -1;
    int32_t lane_compact = tb_new_label(c);
    int32_t lane_thin_full = tb_new_label(c);
    int32_t lane_fclosure = tb_new_label(c);
    int32_t fncall_thin_enter = tb_new_label(c);
    int32_t fncall_enter_lbl = tb_new_label(c);
    int32_t cf_is_cfunc = tb_new_label(c);
    int32_t cf_h_pop = tb_new_label(c), cf_h_push = tb_new_label(c);
    int32_t cf_h_imul = tb_new_label(c), cf_h_clz32 = tb_new_label(c);
    int32_t cf_h_minmax = tb_new_label(c), cf_h_is_array = tb_new_label(c);
    int32_t cf_h_pow2 = tb_new_label(c), cf_h_math_i32 = tb_new_label(c),
            cf_h_num_pred = tb_new_label(c);
    int32_t cf_h_math_abs = tb_new_label(c);
    int32_t cf_h_math_sqrt = tb_new_label(c);
    int32_t cf_h_charcodeat = tb_new_label(c), cf_h_fromcharcode = tb_new_label(c);
    int32_t cf_h_charat = tb_new_label(c);
    int32_t cf_h_fncall = tb_new_label(c);
    int32_t cf_h_direct_c = tb_new_label(c), cf_h_reentrant_c = tb_new_label(c);
#ifndef _WIN32
    int32_t cf_h_generic_c = tb_new_label(c);
#endif

    const int32_t OFF_STACK = 0;  /* stack_buf[24] = 384B */
    const int32_t OFF_VAR = 384;  /* pad_args + var_buf[64] = 1024B */
    const int32_t OFF_SF = 1408;  /* JSStackFrame  = 96B  */
    const int32_t OFF_CST = 1504; /* TJitState     = 160B */
    const int32_t OFF_ARGC = 1664;
    const int32_t OFF_ISM = 1672;
    const int32_t OFF_ARGV = 1680;

    /* ==== Entry 1: Tier-1 Call-IC Recording Entry (`direct_call_stub`) ==== */
    x_arch_entry(c);
#ifdef QJS_DEBUGGER
    int32_t dcs_dbg_ok1 = tb_new_label(c), dcs_dbg_chk = tb_new_label(c);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
    x_jcc(c, X_CC_NE, dcs_dbg_chk);
    tb_bind(c, dcs_dbg_ok1);
#endif
    x_mov32_rr(c, X_RAX, X_RSI);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rr(c, X_R9, X_R13);
    x_sub64_rr(c, X_R9, X_RAX);
    x_cmp32_mi(c, X_R9, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_rm(c, X_R10, X_R9, -16);
    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
    x_jcc(c, X_CC_NE, non_bc_cic);
    x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
    {
        int32_t cic_done = tb_new_label(c), cic_reset = tb_new_label(c), cic_poly = tb_new_label(c);
        int32_t cic_h1 = tb_new_label(c), cic_h2 = tb_new_label(c), cic_h3 = tb_new_label(c);
        int32_t cic_add = tb_new_label(c);
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, cic_done);
        x_cmp8_mi(c, X_R8, offsetof(TJitCallICSite, megamorphic), 0);
        x_jcc(c, X_CC_NE, cic_done);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
        x_mov_rm(c, X_RAX, X_RAX, 0);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, epoch), X_RAX);
        x_jcc(c, X_CC_NE, cic_reset);

        /* AD4a: Straight-line fall-through on monomorphic targets[0] hit + saturated short-circuit */
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 0, X_R11);
        x_jcc(c, X_CC_NE, cic_poly);
        x_cmp32_mi(c, X_R8, offsetof(TJitCallICSite, hits) + 0, 1024);
        x_jcc(c, X_CC_AE, dispatch_jc_lbl);
        x_add32_mi(c, X_R8, offsetof(TJitCallICSite, hits) + 0, 1);
        x_jmp(c, dispatch_jc_lbl);

        tb_bind(c, cic_poly);
        x_movzx8_rm(c, X_RDI, X_R8, offsetof(TJitCallICSite, count));
        x_cmp32_ri(c, X_RDI, 1);
        x_jcc(c, X_CC_LE, cic_add);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 8, X_R11);
        x_jcc(c, X_CC_E, cic_h1);
        x_cmp32_ri(c, X_RDI, 2);
        x_jcc(c, X_CC_E, cic_add);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 16, X_R11);
        x_jcc(c, X_CC_E, cic_h2);
        x_cmp32_ri(c, X_RDI, 3);
        x_jcc(c, X_CC_E, cic_add);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 24, X_R11);
        x_jcc(c, X_CC_E, cic_h3);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, megamorphic), 1);
        x_jmp(c, cic_done);

#define X64_EMIT_CIC_HIT(lbl, off, done_l)                                                         \
    tb_bind(c, lbl);                                                                               \
    x_cmp32_mi(c, X_R8, offsetof(TJitCallICSite, hits) + (off), 1024);                             \
    x_jcc(c, X_CC_AE, done_l);                                                                     \
    x_add32_mi(c, X_R8, offsetof(TJitCallICSite, hits) + (off), 1);                                \
    x_jmp(c, done_l)
        X64_EMIT_CIC_HIT(cic_h1, 4, cic_done);
        X64_EMIT_CIC_HIT(cic_h2, 8, cic_done);
        X64_EMIT_CIC_HIT(cic_h3, 12, cic_done);

        tb_bind(c, cic_reset);
        x_mov_mr(c, X_R8, offsetof(TJitCallICSite, epoch), X_RAX);
        x_mov_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 0, X_R11);
        x_mov32_mi32(c, X_R8, offsetof(TJitCallICSite, hits) + 0, 1);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, count), 1);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, megamorphic), 0);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, non_bc_seen), 0);
        x_jmp(c, cic_done);

        tb_bind(c, cic_add);
        x_lea(c, X_RAX, X_RDI, 1);
        x_mov8_mr(c, X_R8, offsetof(TJitCallICSite, count), X_RAX);
        x_mov_rr(c, X_RAX, X_RDI);
        x_shl64_ri(c, X_RAX, 3);
        x_add64_rr(c, X_RAX, X_R8);
        x_mov_mr(c, X_RAX, offsetof(TJitCallICSite, targets), X_R11);
        x_shl64_ri(c, X_RDI, 2);
        x_add64_rr(c, X_RDI, X_R8);
        x_mov32_mi32(c, X_RDI, offsetof(TJitCallICSite, hits), 1);
        tb_bind(c, cic_done);
    }
    x_jmp(c, dispatch_jc_lbl);

    /* ==== Entry 2: Tier-2 Zero-CIC Ultra-Short Entry (`direct_call_t2_stub`) ==== */
    x_align_code_nop(c, 15u);
    tb_bind(c, t2_entry_lbl);
    x_arch_entry(c);
#ifdef QJS_DEBUGGER
    int32_t dcs_dbg_ok2 = tb_new_label(c), dcs_dbg_chk2 = tb_new_label(c);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
    x_jcc(c, X_CC_NE, dcs_dbg_chk2);
    tb_bind(c, dcs_dbg_ok2);
#endif
    x_mov32_rr(c, X_RAX, X_RSI);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rr(c, X_R9, X_R13);
    x_sub64_rr(c, X_R9, X_RAX);
    x_cmp32_mi(c, X_R9, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_mov_rm(c, X_R10, X_R9, -16);
    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
    x_jcc(c, X_CC_NE, try_cfunc_lbl);
    x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));

    int32_t dcs_t2_cd_tramp_lbl = tb_new_label(c);
    /* ==== Pre-Classified 1-Jump Lane Dispatch (D1: zero steady-state countdown check, single CL0 load) ==== */
    tb_bind(c, dispatch_jc_lbl);
    x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
    x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, slow_lbl);
    tb_bind(c, after_t2_chk);
    {
        int32_t dcs_b_fast = tb_new_label(c);
        x_cmp32_ri(c, X_RDX, 1);
        x_jcc(c, X_CC_A, dcs_b_fast);
        tb_bind(c, dcs_go_lbl);
        x_jmp_rm(c, X_R8, offsetof(TJitCode, fast_call_entry));

        tb_bind(c, dcs_b_fast);
        x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_BORROW_DCS);
        x_jcc(c, X_CC_E, dcs_bchk_lbl);
        x_jmp_rm(c, X_R8, offsetof(TJitCode, fast_call_entry));
    }

    /* ==== Lane 0 & Lane 1: 552B Zero-JSStackFrame Thin-Tiny (`stack<=8, var<=4, arg<=8`, +lazy var_refs[8]) ==== */
    {
        int32_t tiny_common = tb_new_label(c), tl_v0 = tb_new_label(c);

        tb_bind(c, lane_tiny_nothis);
        x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RDI);
        x_jcc(c, X_CC_B, lane_compact);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, slow_lbl);
        x_sub64_ri(c, X_RSP, 552);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        x_jmp(c, tiny_common);

        tb_bind(c, lane_tiny_this);
        x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RDI);
        x_jcc(c, X_CC_B, lane_compact);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, slow_lbl);
        x_sub64_ri(c, X_RSP, 552);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        {
            int32_t th_u = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, th_u);
            x_load_jsval(c, X_RCX, X_RDI, X_R9, -32);
            x_store_jsval(c, X_RSP, 352 + offsetof(TJitState, this_obj), X_RCX, X_RDI);
            x_jmp(c, tiny_common);
            tb_bind(c, th_u);
            x_movdqu_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, this_obj), 0);
        }

        tb_bind(c, tiny_common);
        tb_bind(c, tiny_common_fnc_lbl);
        x_lea(c, X_RDX, X_RSP, 128);
        x_mov_mr(c, X_RSP, 352 + offsetof(TJitState, var_buf), X_RDX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_mov32_mr(c, X_RSP, 524, X_RCX);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, tl_v0);
        x_movdqu_mr(c, X_RSP, 128, 0);
        x_cmp32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_E, tl_v0);
        x_movdqu_mr(c, X_RSP, 144, 0);
        x_cmp32_ri(c, X_RCX, 2);
        x_jcc(c, X_CC_E, tl_v0);
        x_movdqu_mr(c, X_RSP, 160, 0);
        x_cmp32_ri(c, X_RCX, 3);
        x_jcc(c, X_CC_E, tl_v0);
        x_movdqu_mr(c, X_RSP, 176, 0);
        tb_bind(c, tl_v0);

        tjit_emit_thin_state_fields(c, 352, 1);

        x_lea(c, X_RDI, X_RSP, 352);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);
        tjit_emit_dcs_thin_epilogue(c, jrt, 552, 128, 352, 0, &tl_vd_shared, &tl_exc_shared);
    }

    /* ==== Lane 6 & Lane 7: Zero-Local-Decref Thin-Tiny (`TJIT_FLAG_NO_REF_LOCALS`, `var_count == 0..4`) ==== */
    {
        int32_t nr_common = tb_new_label(c), nr_v0 = tb_new_label(c);
        tb_bind(c, lane_tiny_nr_nothis);
        x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RDI);
        x_jcc(c, X_CC_B, lane_compact);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, slow_lbl);
        x_sub64_ri(c, X_RSP, 552);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov32_mi32(c, X_RSP, 524, 0);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        x_jmp(c, nr_common);

        tb_bind(c, lane_tiny_nr_this);
        x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RDI);
        x_jcc(c, X_CC_B, lane_compact);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, slow_lbl);
        x_sub64_ri(c, X_RSP, 552);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov32_mi32(c, X_RSP, 524, 0);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        {
            int32_t th_u = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, th_u);
            x_load_jsval(c, X_RCX, X_RDI, X_R9, -32);
            x_store_jsval(c, X_RSP, 352 + offsetof(TJitState, this_obj), X_RCX, X_RDI);
            x_jmp(c, nr_common);
            tb_bind(c, th_u);
            x_movdqu_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, this_obj), 0);
        }

        tb_bind(c, nr_common);
        tb_bind(c, nr_common_fnc_lbl);
        x_lea(c, X_RDX, X_RSP, 128);
        x_mov_mr(c, X_RSP, 352 + offsetof(TJitState, var_buf), X_RDX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, nr_v0);
        for (int k = 0; k < 4; k++) {
            x_movdqu_mr(c, X_RSP, 128 + k * 16, 0);
            if (k < 3) {
                x_cmp32_ri(c, X_RCX, k + 1);
                x_jcc(c, X_CC_E, nr_v0);
            }
        }
        tb_bind(c, nr_v0);

        tjit_emit_thin_state_fields(c, 352, 1);
        x_lea(c, X_RDI, X_RSP, 352);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);

        x_cmp32_mi(c, X_RSP, 352 + offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jcc(c, X_CC_NE, tl_exc_shared);
        tjit_emit_unlink_lazy_sf(c, 352);
        x_jmp(c, tl_vd_shared);
    }

    /* ==== Lane 2: 936B Zero-JSStackFrame Thin-Compact (`stack<=20, var<=16, arg<=8`, +lazy var_refs[8]) ==== */
    {
        int32_t cp_under_chk = tb_new_label(c), cp_ge_ok = tb_new_label(c),
                cp_under_init = tb_new_label(c), cp_args_ready = tb_new_label(c);
        int32_t cp_vdone = tb_new_label(c);

        tb_bind(c, lane_compact);
        x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RDI);
        x_jcc(c, X_CC_B, cp_under_chk);
        tb_bind(c, cp_ge_ok);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -2048 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, slow_lbl);

        x_sub64_ri(c, X_RSP, 936);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 896, X_RSI);
        x_mov32_mr(c, X_RSP, 904, X_RDX);
        x_mov32_mi32(c, X_RSP, 908, 0);
        x_mov_mr(c, X_RSP, 912, X_R9);
        x_mov_mr(c, X_RSP, 920, X_RBX);
        x_mov_mr(c, X_RSP, 928, X_RCX);
        {
            int32_t cp_th_u = tb_new_label(c), cp_th_ok = tb_new_label(c);
            x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_USES_THIS);
            x_jcc(c, X_CC_E, cp_th_ok);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, cp_th_u);
            x_load_jsval(c, X_RCX, X_RDI, X_R9, -32);
            x_store_jsval(c, X_RSP, 736 + offsetof(TJitState, this_obj), X_RCX, X_RDI);
            x_jmp(c, cp_th_ok);
            tb_bind(c, cp_th_u);
            x_movdqu_mr(c, X_RSP, 736 + (int32_t)offsetof(TJitState, this_obj), 0);
            tb_bind(c, cp_th_ok);
        }

        x_lea(c, X_RDX, X_RSP, 320);
        x_mov_mr(c, X_RSP, 736 + offsetof(TJitState, var_buf), X_RDX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, cp_vdone);
        {
            int32_t cp_nr_skip = tb_new_label(c);
            x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
            x_jcc(c, X_CC_NE, cp_nr_skip);
            x_mov32_mr(c, X_RSP, 908, X_RCX);
            tb_bind(c, cp_nr_skip);
        }
        tjit_emit_var_init_movdqu2(c, X_RDX, X_RCX);
        tb_bind(c, cp_vdone);

        tjit_emit_thin_state_fields(c, 736, 1);
        x_cmp32_mi(c, X_RSP, 904, 255);
        x_jcc(c, X_CC_A, cp_under_init);
        tb_bind(c, cp_args_ready);

        x_lea(c, X_RDI, X_RSP, 736);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);

        tjit_emit_dcs_thin_epilogue(c, jrt, 936, 320, 736, 1, NULL, NULL);

        tb_bind(c, cp_under_chk);
        x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_PUT_ARG);
        x_jcc(c, X_CC_E, lane_thin_full);
        x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, stack_size));
        x_cmp32_ri(c, X_RDI, 12);
        x_jcc(c, X_CC_A, lane_thin_full);
        x_or32_ri(c, X_RDX, 256);
        x_jmp(c, cp_ge_ok);

        tb_bind(c, cp_under_init);
        x_mov8_mi(c, X_RSP, 905, 0);
        {
            int32_t cpu_cp = tb_new_label(c), cpu_pd = tb_new_label(c), cpu_pl = tb_new_label(c);
            x_lea(c, X_RDX, X_RSP, 192);
            x_mov_mr(c, X_RSP, 736 + offsetof(TJitState, arg_buf), X_RDX);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, cpu_pd);
            x_mov_rr(c, X_RDI, X_R9);
            x_mov32_rr(c, X_RCX, X_RSI);
            tb_bind(c, cpu_cp);
            x_mov_rm(c, X_RAX, X_RDI, 0);
            x_mov_mr(c, X_RDX, 0, X_RAX);
            x_mov32_rm(c, X_RAX, X_RDI, 8);
            x_mov32_mr(c, X_RDX, 8, X_RAX);
            x_add64_ri(c, X_RDI, 16);
            x_add64_ri(c, X_RDX, 16);
            x_sub32_ri(c, X_RCX, 1);
            x_jcc(c, X_CC_NE, cpu_cp);
            tb_bind(c, cpu_pd);
            x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
            x_sub32_rr(c, X_RCX, X_RSI);
            tb_bind(c, cpu_pl);
            x_movdqu_mr(c, X_RDX, 0, 0);
            x_add64_ri(c, X_RDX, 16);
            x_sub32_ri(c, X_RCX, 1);
            x_jcc(c, X_CC_NE, cpu_pl);
            x_jmp(c, cp_args_ready);
        }
    }
    /* ==== Lane 3: 1896B Zero-JSStackFrame Thin-Full (`stack<=32, var<=64, arg+var<=64`, +lazy var_refs[8]) ==== */
    {
        int32_t tf_uok = tb_new_label(c), tf_under = tb_new_label(c), tf_vdone = tb_new_label(c);
        int32_t tf_ptrs = tb_new_label(c);

        tb_bind(c, lane_thin_full);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_AE, tf_uok);
        x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_add32_rr(c, X_RAX, X_RDI);
        x_cmp32_ri(c, X_RAX, 64);
        x_jcc(c, X_CC_A, slow_lbl);
        tb_bind(c, tf_uok);

        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -4608 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, slow_lbl);

        x_sub64_ri(c, X_RSP, 1896);
        x_mov32_mr(c, X_RSP, 1856, X_RSI);
        x_mov32_mr(c, X_RSP, 1864, X_RDX);
        x_mov_mr(c, X_RSP, 1872, X_R9);
        x_mov_mr(c, X_RSP, 1880, X_RBX); /* 1696 + 184 */
        x_mov_mr(c, X_RSP, 1888, X_RCX); /* 1696 + 192 */
        {
            int32_t th_u = tb_new_label(c), th_dn = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, th_u);
            x_load_jsval(c, X_RAX, X_RCX, X_R9, -32);
            x_store_jsval(c, X_RSP, 1696 + offsetof(TJitState, this_obj), X_RAX, X_RCX);
            x_jmp(c, th_dn);
            tb_bind(c, th_u);
            x_mov_mi32(c, X_RSP, 1696 + offsetof(TJitState, this_obj), 0);
            x_mov_mi32(c, X_RSP, 1696 + offsetof(TJitState, this_obj) + 8, JS_TAG_UNDEFINED);
            tb_bind(c, th_dn);
        }
        tb_bind(c, fncall_thin_enter);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mi32(c, X_RSP, 1868, 0);

        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RCX);
        x_jcc(c, X_CC_B, tf_under);

        x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, arg_buf), X_R9);
        x_lea(c, X_RDI, X_RSP, 512);
        x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, var_buf), X_RDI);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, tf_vdone);
        {
            int32_t tf_nr_skip = tb_new_label(c);
            x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
            x_jcc(c, X_CC_NE, tf_nr_skip);
            x_mov32_mr(c, X_RSP, 1868, X_RCX);
            tb_bind(c, tf_nr_skip);
        }
        tjit_emit_var_init_movdqu2(c, X_RDI, X_RCX);
        tb_bind(c, tf_vdone);
        x_jmp(c, tf_ptrs);

        tb_bind(c, tf_under);
        {
            int32_t pad_u = tb_new_label(c), pad_cp = tb_new_label(c);
            x_lea(c, X_RDI, X_RSP, 512);
            x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, arg_buf), X_RDI);
            x_mov_rr(c, X_RAX, X_RCX);
            x_shl64_ri(c, X_RAX, 4);
            x_add64_rr(c, X_RAX, X_RDI);
            x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, var_buf), X_RAX);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, pad_u);
            x_mov_rr(c, X_RDX, X_R9);
            x_mov32_rr(c, X_RAX, X_RSI);
            tb_bind(c, pad_cp);
            x_mov_rm(c, X_RCX, X_RDX, 0);
            x_mov_mr(c, X_RDI, 0, X_RCX);
            x_mov32_rm(c, X_RCX, X_RDX, 8);
            x_mov32_mr(c, X_RDI, 8, X_RCX);
            {
                int32_t nd = tb_new_label(c);
                x_test32_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_NS, nd);
                x_mov_rm(c, X_RCX, X_RDX, 0);
                x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                tb_bind(c, nd);
            }
            x_add64_ri(c, X_RDX, 16);
            x_add64_ri(c, X_RDI, 16);
            x_sub32_ri(c, X_RAX, 1);
            x_jcc(c, X_CC_NE, pad_cp);
            tb_bind(c, pad_u);
            x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
            x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_count));
            x_add32_rr(c, X_RCX, X_RAX);
            x_mov32_mr(c, X_RSP, 1868, X_RCX);
            x_sub32_rr(c, X_RCX, X_RSI);
            tjit_emit_var_init_movdqu2(c, X_RDI, X_RCX);
        }

        tb_bind(c, tf_ptrs);
        tjit_emit_thin_state_fields(c, 1696, 0);

        x_lea(c, X_RDI, X_RSP, 1696);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);

        tjit_emit_dcs_thin_epilogue(c, jrt, 1896, 512, 1696, 0, NULL, NULL);
    }

    /* ==== Lane 4: 1688B Eager-JSStackFrame `HAS_FCLOSURE` (`var_ref_count<=8, stack<=20, var<=64`) ==== */
    {
        int32_t init_var_done = tb_new_label(c);
        int32_t exc_lbl = tb_new_label(c), free_var_done = tb_new_label(c),
                free_var_c = tb_new_label(c);
        int32_t free_args_done = tb_new_label(c), free_args_c = tb_new_label(c);
        int32_t free_this_done = tb_new_label(c), under_ok = tb_new_label(c);

        tb_bind(c, lane_fclosure);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_AE, under_ok);
        x_movzx16_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_add32_rr(c, X_RAX, X_RDI);
        x_cmp32_ri(c, X_RAX, 64);
        x_jcc(c, X_CC_A, slow_lbl);
        tb_bind(c, under_ok);

        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -4608 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, slow_lbl);

        x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
        x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, sf));
        {
            int32_t fc_sf_ok = tb_new_label(c);
            x_test64_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_NE, fc_sf_ok);
            x_sub64_ri(c, X_RSP, 56);
            x_mov_mr(c, X_RSP, 0, X_RSI);
            x_mov_mr(c, X_RSP, 8, X_RDX);
            x_mov_mr(c, X_RSP, 16, X_RCX);
            x_mov_mr(c, X_RSP, 24, X_R8);
            x_mov_mr(c, X_RSP, 32, X_R9);
            x_mov_mr(c, X_RSP, 40, X_R10);
            x_mov_mr(c, X_RSP, 48, X_R11);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
            x_call_c_reg(c, X_RAX);
            x_mov_rm(c, X_RSI, X_RSP, 0);
            x_mov_rm(c, X_RDX, X_RSP, 8);
            x_mov_rm(c, X_RCX, X_RSP, 16);
            x_mov_rm(c, X_R8, X_RSP, 24);
            x_mov_rm(c, X_R9, X_RSP, 32);
            x_mov_rm(c, X_R10, X_RSP, 40);
            x_mov_rm(c, X_R11, X_RSP, 48);
            x_add64_ri(c, X_RSP, 56);
            x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, sf));
            tb_bind(c, fc_sf_ok);
        }
        x_lea(c, X_RCX, X_RCX, 1);
        x_mov_mr(c, X_RDI, offsetof(JSStackFrame, cur_pc), X_RCX);

        x_sub64_ri(c, X_RSP, 1688);
        x_mov_mr(c, X_RSP, OFF_ARGC, X_RSI);
        x_mov_mr(c, X_RSP, OFF_ISM, X_RDX);
        x_mov_mr(c, X_RSP, OFF_ARGV, X_R9);
        {
            int32_t this_is_undef = tb_new_label(c), this_done = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, this_is_undef);
            x_load_jsval(c, X_RAX, X_RCX, X_R9, -32);
            x_store_jsval(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj), X_RAX, X_RCX);
            x_jmp(c, this_done);
            tb_bind(c, this_is_undef);
            x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj), 0);
            x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, this_obj) + 8, JS_TAG_UNDEFINED);
            tb_bind(c, this_done);
        }
        tb_bind(c, fncall_enter_lbl);
        tjit_emit_load_undef_xmm0(c);

        int32_t under_init = tb_new_label(c), frame_ptrs_done = tb_new_label(c);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RCX);
        x_jcc(c, X_CC_B, under_init);

        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, arg_buf), X_R9);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, arg_buf), X_R9);
        x_mov16_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, arg_count), X_RSI);
        x_lea(c, X_RDI, X_RSP, OFF_VAR);
        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, var_buf), X_RDI);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_buf), X_RDI);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        tjit_emit_var_init_movdqu2(c, X_RDI, X_RCX);
        tb_bind(c, init_var_done);
        x_jmp(c, frame_ptrs_done);

        tb_bind(c, under_init);
        {
            int32_t pad_u = tb_new_label(c), pad_cp = tb_new_label(c), pad_ul = tb_new_label(c);
            x_lea(c, X_RDI, X_RSP, OFF_VAR);
            x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, arg_buf), X_RDI);
            x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, arg_buf), X_RDI);
            x_mov16_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, arg_count), X_RCX);
            x_mov_rr(c, X_RAX, X_RCX);
            x_shl64_ri(c, X_RAX, 4);
            x_add64_rr(c, X_RAX, X_RDI);
            x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, var_buf), X_RAX);
            x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_buf), X_RAX);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, pad_u);
            x_mov_rr(c, X_RDX, X_R9);
            x_mov32_rr(c, X_RAX, X_RSI);
            tb_bind(c, pad_cp);
            x_mov_rm(c, X_RCX, X_RDX, 0);
            x_mov_mr(c, X_RDI, 0, X_RCX);
            x_mov32_rm(c, X_RCX, X_RDX, 8);
            x_mov32_mr(c, X_RDI, 8, X_RCX);
            {
                int32_t nd = tb_new_label(c);
                x_test32_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_NS, nd);
                x_mov_rm(c, X_RCX, X_RDX, 0);
                x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                tb_bind(c, nd);
            }
            x_add64_ri(c, X_RDX, 16);
            x_add64_ri(c, X_RDI, 16);
            x_sub32_ri(c, X_RAX, 1);
            x_jcc(c, X_CC_NE, pad_cp);
            tb_bind(c, pad_u);
            x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
            x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, var_count));
            x_add32_rr(c, X_RCX, X_RAX);
            x_sub32_rr(c, X_RCX, X_RSI);
            tb_bind(c, pad_ul);
            x_mov_mi32(c, X_RDI, 0, 0);
            x_mov_mi32(c, X_RDI, 8, JS_TAG_UNDEFINED);
            x_add64_ri(c, X_RDI, 16);
            x_sub32_ri(c, X_RCX, 1);
            x_jcc(c, X_CC_NE, pad_ul);
            x_mov_rm(c, X_RDX, X_RSP, OFF_ISM);
        }
        tb_bind(c, frame_ptrs_done);

        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, current_stack_frame));
        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, prev_frame), X_RDI);
        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, cur_func), X_R10);
        x_mov_mi32(c, X_RSP, OFF_SF + offsetof(JSStackFrame, cur_func) + 8, JS_TAG_OBJECT);
        {
            int32_t vrc_no_init = tb_new_label(c), vrc_iloop = tb_new_label(c),
                    vrc_idone = tb_new_label(c);
            x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_ref_count));
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, vrc_no_init);
            x_mov32_rm(c, X_RDI, X_R8, offsetof(TJitCode, flags));
            x_and32_ri(c, X_RDI, TJIT_FLAG_HAS_FCLOSURE);
            x_jcc(c, X_CC_E, vrc_no_init);
            x_mov16_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, var_ref_count), X_RCX);
            x_lea(c, X_RDI, X_RSP, 320);
            x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, var_refs), X_RDI);
            tb_bind(c, vrc_iloop);
            x_mov_mi32(c, X_RDI, 0, 0);
            x_add64_ri(c, X_RDI, 8);
            x_sub32_ri(c, X_RCX, 1);
            x_jcc(c, X_CC_NE, vrc_iloop);
            x_jmp(c, vrc_idone);
            tb_bind(c, vrc_no_init);
            x_mov_mi32(c, X_RSP, OFF_SF + offsetof(JSStackFrame, var_refs), 0);
            x_mov16_mi(c, X_RSP, OFF_SF + offsetof(JSStackFrame, var_ref_count), 0);
            tb_bind(c, vrc_idone);
        }
        x_mov_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, byte_code_buf));
        x_mov_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, cur_pc), X_RCX);
        {
            size_t sm_off = tjit_bf_layout()->fb_strict_off;
            uint8_t sm_mask = tjit_bf_layout()->fb_strict_mask;
            x_test8_mi(c, X_R11, (int32_t)sm_off, sm_mask);
            x_setcc(c, X_CC_NE, X_RCX);
            x_mov8_mr(c, X_RSP, OFF_SF + offsetof(JSStackFrame, is_strict_mode), X_RCX);
        }
        x_mov8_mi(c, X_RSP, OFF_SF + offsetof(JSStackFrame, is_constructor), 0);
        x_mov_mi32(c, X_RSP, OFF_SF + offsetof(JSStackFrame, cur_sp), 0);
        x_mov_mi32(c, X_RSP, OFF_SF + offsetof(JSStackFrame, cur_gc_obj), 0);
        x_lea(c, X_RDI, X_RSP, OFF_SF);
        x_mov_mr(c, X_RAX, offsetof(JSRuntime, current_stack_frame), X_RDI);

        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, ctx), X_R12);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, b), X_R11);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, sf), X_RDI);
        x_lea(c, X_RAX, X_RSP, OFF_STACK);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, sp), X_RAX);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, stack_buf), X_RAX);
        x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, var_refs), X_RAX);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, argv), X_R9);
        x_mov32_mr(c, X_RSP, OFF_CST + offsetof(TJitState, argc), X_RSI);
        x_mov_mr(c, X_RSP, OFF_CST + offsetof(TJitState, func_obj), X_R10);
        x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
        x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target), 0);
        x_mov_mi32(c, X_RSP, OFF_CST + offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);

        x_lea(c, X_RDI, X_RSP, OFF_CST);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);

        x_cmp32_mi(c, X_RSP, OFF_CST + offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jcc(c, X_CC_NE, exc_lbl);

        {
            int32_t vrc_done = tb_new_label(c), vrc_scan = tb_new_label(c),
                    vrc_call = tb_new_label(c);
            x_movzx16_rm(c, X_RCX, X_RSP, OFF_SF + offsetof(JSStackFrame, var_ref_count));
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, vrc_done);
            x_lea(c, X_RDI, X_RSP, 320);
            tb_bind(c, vrc_scan);
            x_cmp32_mi(c, X_RDI, 0, 0);
            x_jcc(c, X_CC_NE, vrc_call);
            x_cmp32_mi(c, X_RDI, 4, 0);
            x_jcc(c, X_CC_NE, vrc_call);
            x_add64_ri(c, X_RDI, 8);
            x_sub32_ri(c, X_RCX, 1);
            x_jcc(c, X_CC_NE, vrc_scan);
            x_jmp(c, vrc_done);
            tb_bind(c, vrc_call);
            x_mov_rr(c, X_RDI, X_R12);
            x_lea(c, X_RSI, X_RSP, OFF_SF);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);
            x_call_c_reg(c, X_RAX);
            tb_bind(c, vrc_done);
        }

        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RDI, X_RSP, OFF_SF + offsetof(JSStackFrame, prev_frame));
        x_mov_mr(c, X_RAX, offsetof(JSRuntime, current_stack_frame), X_RDI);

        x_mov_rm(c, X_R11, X_RSP, OFF_CST + offsetof(TJitState, b));
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        {
            int32_t no_pad_add = tb_new_label(c), do_fv = tb_new_label(c),
                    fc_vc_go = tb_new_label(c);
            x_mov_rm(c, X_RDI, X_RSP, OFF_CST + offsetof(TJitState, arg_buf));
            x_lea(c, X_RAX, X_RSP, OFF_VAR);
            x_cmp64_rr(c, X_RDI, X_RAX);
            x_jcc(c, X_CC_NE, no_pad_add);
            x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
            x_add32_rr(c, X_RCX, X_RAX);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, free_var_done);
            x_jmp(c, do_fv);
            tb_bind(c, no_pad_add);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, free_var_done);
            x_mov_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, tjit_code));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, fc_vc_go);
            x_test32_mi(c, X_RAX, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
            x_jcc(c, X_CC_NE, free_var_done);
            tb_bind(c, fc_vc_go);
            tb_bind(c, do_fv);
        }
        x_lea(c, X_RDI, X_RSP, OFF_VAR);
        tjit_emit_decref_val_loop(c, free_var_c);
        tb_bind(c, free_var_done);

        x_mov_rm(c, X_R9, X_RSP, OFF_ARGV);
        x_mov_rm(c, X_RSI, X_RSP, OFF_ARGC);
        x_mov_rm(c, X_RDX, X_RSP, OFF_ISM);

        x_test32_ri(c, X_RDX, 2);
        x_jcc(c, X_CC_NE, free_args_done);
        x_test32_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, free_args_done);
        x_mov_rr(c, X_RDI, X_R9);
        x_mov32_rr(c, X_RCX, X_RSI);
        tjit_emit_decref_val_loop(c, free_args_c);
        tb_bind(c, free_args_done);

        {
            int32_t fn_rc1 = tb_new_label(c), fn_done = tb_new_label(c), th_rc1 = tb_new_label(c);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, fn_done);
            x_mov_rm(c, X_R10, X_R9, -16);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, fn_rc1);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jmp(c, fn_done);
            tb_bind(c, fn_rc1);
            x_mov_rr(c, X_RDI, X_R12);
            x_lea(c, X_RSI, X_R9, -16);
            x_mov_ri32(c, X_RDX, 1);
            tjit_emit_call_free_vals(c, jrt);
            x_mov_rm(c, X_R9, X_RSP, OFF_ARGV);
            x_mov_rm(c, X_RDX, X_RSP, OFF_ISM);
            tb_bind(c, fn_done);

            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, free_this_done);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, free_this_done);
            x_mov32_rm(c, X_R8, X_R9, -24);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_NS, free_this_done);
            x_mov_rm(c, X_RAX, X_R9, -32);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, th_rc1);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jmp(c, free_this_done);
            tb_bind(c, th_rc1);
            x_mov_rr(c, X_RDI, X_R12);
            x_lea(c, X_RSI, X_R9, -32);
            x_mov_ri32(c, X_RDX, 1);
            tjit_emit_call_free_vals(c, jrt);
            x_mov_rm(c, X_R9, X_RSP, OFF_ARGV);
            x_mov_rm(c, X_RDX, X_RSP, OFF_ISM);
        }
        tb_bind(c, free_this_done);

        x_load_jsval(c, X_RAX, X_RCX, X_RSP, OFF_CST + offsetof(TJitState, result));
        {
            int32_t res_method = tb_new_label(c), res_done = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_NE, res_method);
            x_store_jsval(c, X_R9, -16, X_RAX, X_RCX);
            x_mov_rr(c, X_R13, X_R9);
            x_jmp(c, res_done);
            tb_bind(c, res_method);
            x_store_jsval(c, X_R9, -32, X_RAX, X_RCX);
            x_lea(c, X_R13, X_R9, -16);
            tb_bind(c, res_done);
        }
        x_add64_ri(c, X_RSP, 1688);
        x_mov_ri32(c, X_RAX, 0);
        x_ret(c);

        tb_bind(c, free_var_c);
        x_mov_rr(c, X_RSI, X_RDI);
        x_mov32_rr(c, X_RDX, X_RCX);
        x_mov_rr(c, X_RDI, X_R12);
        tjit_emit_call_free_vals(c, jrt);
        x_jmp(c, free_var_done);

        tb_bind(c, free_args_c);
        x_mov_rr(c, X_RSI, X_RDI);
        x_mov32_rr(c, X_RDX, X_RCX);
        x_mov_rr(c, X_RDI, X_R12);
        tjit_emit_call_free_vals(c, jrt);
        x_mov_rm(c, X_R9, X_RSP, OFF_ARGV);
        x_mov_rm(c, X_RDX, X_RSP, OFF_ISM);
        x_jmp(c, free_args_done);

        tb_bind(c, exc_lbl);
        {
            int32_t nm = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_RSP, OFF_ISM);
            x_test32_ri(c, X_RDX, 14);
            x_jcc(c, X_CC_E, nm);
            x_mov_rm(c, X_RDI, X_RSP, OFF_ARGV);
            x_mov32_rm(c, X_RSI, X_RSP, OFF_ARGC);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
            x_call_c_reg(c, X_RAX);
            tb_bind(c, nm);
        }
        x_lea(c, X_RDI, X_RSP, OFF_CST);
        x_lea(c, X_RSI, X_RSP, OFF_STACK);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
        x_call_c_reg(c, X_RAX);
        x_add64_ri(c, X_RSP, 1688);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
    }

    /* Universal C-Builtin Fast Lanes: Borrow-Preserving O(1) 256-Slot Dispatch + Pure-ASM Lanes */
    tb_bind(c, try_cfunc_lbl);
    {
        JSShapeProperty dp_wr;
        memset(&dp_wr, 0, sizeof(dp_wr));
        dp_wr.flags = JS_PROP_WRITABLE;
        uint32_t wr_mask = 0;
        memcpy(&wr_mask, &dp_wr, 4);
        size_t fa_o = tjit_bf_layout()->obj_fast_arr_off, ex_o = tjit_bf_layout()->obj_ext_off;
        uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask, ex_m = tjit_bf_layout()->obj_ext_mask;

        int32_t cf_h_bound = tb_new_label(c), cf_h_gen_fn = tb_new_label(c),
                cf_fn_rc_ok = tb_new_label(c);
        int32_t cf_scalar_i32_commit = tb_new_label(c);
        x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
        x_jcc(c, X_CC_E, cf_is_cfunc);
        x_cmp32_ri(c, X_RAX, JS_CLASS_BOUND_FUNCTION);
        x_jcc(c, X_CC_E, cf_h_bound);
        x_cmp32_ri(c, X_RAX, JS_CLASS_GENERATOR_FUNCTION);
        x_jcc(c, X_CC_E, cf_h_gen_fn);
        x_jmp(c, slow_lbl);

        tb_bind(c, cf_is_cfunc);
        x_arch_entry(c);
        x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.realm), X_R12);
        x_jcc(c, X_CC_NE, slow_lbl);
        x_test32_ri(c, X_RDX, 4);
        x_jcc(c, X_CC_NE, cf_fn_rc_ok);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, slow_lbl);
        tb_bind(c, cf_fn_rc_ok);

        /* O(1) dispatch via 256-slot 32-byte open-addressed table (loads slot->c_handler into R8) */
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
        {
            int32_t cf_probe = tb_new_label(c), cf_hit = tb_new_label(c), cf_miss = tb_new_label(c);
            int32_t cf_miss_go = tb_new_label(c);
            x_mov_rr(c, X_RAX, X_R11);
            x_shr64_ri(c, X_RAX, 4);
            x_mov_rr(c, X_RDI, X_R11);
            x_shr64_ri(c, X_RDI, 12);
            x_xor32_rr(c, X_RAX, X_RDI);
            x_and32_ri(c, X_RAX, TJIT_DCS_CFUNC_TAB_MASK);
            x_shl32_ri(c, X_RAX, 5);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)&jrt->dcs_cfunc_tab[0]);
            tb_bind(c, cf_probe);
            x_mov_rm_idx(c, X_R8, X_RDI, X_RAX, 0, 0);
            x_cmp64_rr(c, X_R8, X_R11);
            x_jcc(c, X_CC_E, cf_hit);
            x_test64_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_E, cf_miss);
            x_add32_ri(c, X_RAX, 32);
            x_and32_ri(c, X_RAX, TJIT_DCS_CFUNC_TAB_MASK * 32);
            x_jmp(c, cf_probe);

            tb_bind(c, cf_hit);
            x_mov_rm_idx(c, X_R8, X_RDI, X_RAX, 0, 16);
            x_mov_rm_idx(c, X_RAX, X_RDI, X_RAX, 0, 8);
            x_jmp_reg(c, X_RAX);

            tb_bind(c, cf_miss);
            x_movzx8_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.cproto));
            x_cmp32_ri(c, X_RAX, JS_CFUNC_generic);
#ifndef _WIN32
            {
                int32_t cf_not_gen = tb_new_label(c);
                x_jcc(c, X_CC_NE, cf_not_gen);
                x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
                x_jmp(c, cf_h_generic_c);
                tb_bind(c, cf_not_gen);
            }
#else
            x_jcc(c, X_CC_E, cf_miss_go);
#endif
            x_cmp32_ri(c, X_RAX, JS_CFUNC_generic_magic);
            x_jcc(c, X_CC_E, cf_miss_go);
            x_cmp32_ri(c, X_RAX, JS_CFUNC_f_f);
            x_jcc(c, X_CC_E, cf_miss_go);
            x_cmp32_ri(c, X_RAX, JS_CFUNC_f_f_f);
            x_jcc(c, X_CC_E, cf_miss_go);
            x_cmp32_ri(c, X_RAX, JS_CFUNC_constructor_or_func);
            x_jcc(c, X_CC_E, cf_miss_go);
            x_jmp(c, slow_lbl);
            tb_bind(c, cf_miss_go);
            x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
            x_jmp(c, cf_h_reentrant_c);
        }

        /* 1) Pure-ASM Math.imul(int32, int32), Math.clz32(int32), Math.min/max(int32, int32) */
        tb_bind(c, cf_h_imul);
        x_arch_entry(c);
        x_cmp32_ri(c, X_RSI, 2);
        x_jcc(c, X_CC_NE, cf_h_direct_c);
        x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
        x_jcc(c, X_CC_NE, cf_h_direct_c);
        x_cmp32_mi(c, X_R9, 24, JS_TAG_INT);
        x_jcc(c, X_CC_NE, cf_h_direct_c);
        x_mov32_rm(c, X_RAX, X_R9, 0);
        x_mov32_rm(c, X_RDI, X_R9, 16);
        x_imul32_rr(c, X_RAX, X_RDI);
        x_jmp(c, cf_scalar_i32_commit);

        tb_bind(c, cf_h_clz32);
        x_arch_entry(c);
        {
            int32_t clz_nz = tb_new_label(c);
            x_cmp32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_mov32_rm(c, X_RDI, X_R9, 0);
            x_test32_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_NE, clz_nz);
            x_mov_ri32(c, X_RAX, 32);
            x_jmp(c, cf_scalar_i32_commit);
            tb_bind(c, clz_nz);
            x_bsr64_rr(c, X_RAX, X_RDI);
            x_xor32_ri(c, X_RAX, 31);
            x_jmp(c, cf_scalar_i32_commit);
        }

        int32_t cf_minmax_f64 = tb_new_label(c);
        tb_bind(c, cf_h_minmax);
        x_arch_entry(c);
        {
            int32_t mm_max = tb_new_label(c), mm_keep = tb_new_label(c);
            x_cmp32_ri(c, X_RSI, 2);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, cf_minmax_f64);
            x_cmp32_mi(c, X_R9, 24, JS_TAG_INT);
            x_jcc(c, X_CC_NE, cf_minmax_f64);
            x_mov32_rm(c, X_RAX, X_R9, 0);
            x_mov32_rm(c, X_RDI, X_R9, 16);
            x_movzx16_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.magic));
            x_test32_rr(c, X_R11, X_R11);
            x_jcc(c, X_CC_NE, mm_max);
            x_cmp32_rr(c, X_RAX, X_RDI);
            x_jcc(c, X_CC_LE, mm_keep);
            x_mov32_rr(c, X_RAX, X_RDI);
            x_jmp(c, cf_scalar_i32_commit);
            tb_bind(c, mm_max);
            x_cmp32_rr(c, X_RAX, X_RDI);
            x_jcc(c, X_CC_GE, mm_keep);
            x_mov32_rr(c, X_RAX, X_RDI);
            tb_bind(c, mm_keep);
        }

        /* Shared Borrow-Aware Int32 Scalar Return (EAX = int32 result, all consumed argv are non-ref Int32) */
        tb_bind(c, cf_scalar_i32_commit);
        {
            int32_t sc_free_call = tb_new_label(c), sc_th_done = tb_new_label(c),
                    sc_fn_done = tb_new_label(c);
            int32_t sc_fn_done_f = tb_new_label(c);
            x_mov32_rr(c, X_RAX, X_RAX);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, sc_fn_done_f);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            tb_bind(c, sc_fn_done_f);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, sc_free_call);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, sc_th_done);
            x_cmp32_mi(c, X_R9, -24, 0);
            x_jcc(c, X_CC_GE, sc_th_done);
            x_mov_rm(c, X_RDI, X_R9, -32);
            x_cmp32_mi(c, X_RDI, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            x_cmp64_rr(c, X_RDI, X_R10);
            x_jcc(c, X_CC_E, cf_h_direct_c);
            x_sub32_mi(c, X_RDI, TJIT_RC_OFF, 1);
            tb_bind(c, sc_th_done);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, sc_fn_done);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            tb_bind(c, sc_fn_done);
            x_mov_mr(c, X_R9, -32, X_RAX);
            x_mov_mi32(c, X_R9, -24, JS_TAG_INT);
            x_lea(c, X_R13, X_R9, -16);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);

            tb_bind(c, sc_free_call);
            {
                int32_t sc_fn_f = tb_new_label(c);
                x_test32_ri(c, X_RDX, 4);
                x_jcc(c, X_CC_NE, sc_fn_f);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                tb_bind(c, sc_fn_f);
            }
            x_mov_mr(c, X_R9, -16, X_RAX);
            x_mov_mi32(c, X_R9, -8, JS_TAG_INT);
            x_mov_rr(c, X_R13, X_R9);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);
        }

        /* 1a-ext) Pure-ASM Math.floor/ceil/trunc(int32 & f64) + Math.round(int32), Math.abs, Math.pow(2, int32), Date.prototype.getTime() */
        int32_t cf_scalar_f64_commit = tb_new_label(c);
        int32_t cf_number_f64_commit = tb_new_label(c);
        tb_bind(c, cf_h_math_i32);
        x_arch_entry(c);
        {
            int32_t mi_f64 = tb_new_label(c), mi_chk_ceil = tb_new_label(c);
            int32_t mi_chk_trunc = tb_new_label(c), mi_commit = tb_new_label(c);
            x_cmp32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, mi_f64);
            x_mov32_rm(c, X_RAX, X_R9, 0);
            x_jmp(c, cf_scalar_i32_commit);

            /* AE4a: Pure-ASM SSE4.1 ROUNDSD Float64 Math.floor / Math.ceil / Math.trunc (preserves R8 for Math.round fallback!) */
            tb_bind(c, mi_f64);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)js_math_floor);
            x_cmp64_rr(c, X_R11, X_RDI);
            x_jcc(c, X_CC_NE, mi_chk_ceil);
            x_roundsd_rm(c, 0, X_R9, 0, 0x09);
            x_jmp(c, mi_commit);

            tb_bind(c, mi_chk_ceil);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)js_math_ceil);
            x_cmp64_rr(c, X_R11, X_RDI);
            x_jcc(c, X_CC_NE, mi_chk_trunc);
            x_roundsd_rm(c, 0, X_R9, 0, 0x0A);
            x_jmp(c, mi_commit);

            tb_bind(c, mi_chk_trunc);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)js_math_trunc);
            x_cmp64_rr(c, X_R11, X_RDI);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_roundsd_rm(c, 0, X_R9, 0, 0x0B);

            tb_bind(c, mi_commit);
            x_movq_rx(c, X_RAX, 0);
            x_jmp(c, cf_number_f64_commit);
        }
        tb_bind(c, cf_h_math_abs);
        x_arch_entry(c);
        {
            int32_t abs_pos = tb_new_label(c), abs_f64 = tb_new_label(c);
            x_cmp32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, abs_f64);
            x_mov32_rm(c, X_RAX, X_R9, 0);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_GE, abs_pos);
            x_cmp32_ri(c, X_RAX, (int32_t)0x80000000u);
            x_jcc(c, X_CC_E, cf_h_direct_c);
            x_neg32(c, X_RAX);
            tb_bind(c, abs_pos);
            x_jmp(c, cf_scalar_i32_commit);

            /* AD4a: Pure-ASM Float64 Math.abs(x) with exact js_number(d) canonicalization (incl. -0.0 -> Int32(0)) */
            tb_bind(c, abs_f64);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_mov_rm(c, X_RAX, X_R9, 0);
            x_shl64_ri(c, X_RAX, 1);
            x_shr64_ri(c, X_RAX, 1);
            x_movq_xr(c, 0, X_RAX);
            x_jmp(c, cf_number_f64_commit);
        }

        /* Pure-ASM SSE2 SQRTSD Math.sqrt(x) lane */
        tb_bind(c, cf_h_math_sqrt);
        x_arch_entry(c);
        {
            int32_t sq_f64 = tb_new_label(c), sq_do = tb_new_label(c);
            x_cmp32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, sq_f64);
            x_cvtsi2sd_rm(c, 0, X_R9, 0);
            x_jmp(c, sq_do);

            tb_bind(c, sq_f64);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_movsd_rm(c, 0, X_R9, 0);

            tb_bind(c, sq_do);
            x_sqrtsd(c, 0, 0);
            x_movq_rx(c, X_RAX, 0);
            x_jmp(c, cf_number_f64_commit);
        }

        /* AD4a: Pure-ASM Float64 & Mixed Int32/Float64 Math.min(a, b) / Math.max(a, b) (IEEE-754 -0.0 & NaN exact) */
        tb_bind(c, cf_minmax_f64);
        {
            int32_t a_i32 = tb_new_label(c), a_ok = tb_new_label(c);
            int32_t b_i32 = tb_new_label(c), b_ok = tb_new_label(c);
            int32_t mm_is_max = tb_new_label(c), mm_eq_min = tb_new_label(c),
                    mm_eq_max = tb_new_label(c);
            int32_t mm_pick_b = tb_new_label(c), mm_nan = tb_new_label(c);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, a_i32);
            x_movsd_rm(c, 0, X_R9, 0);
            x_jmp(c, a_ok);
            tb_bind(c, a_i32);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cvtsi2sd_rm(c, 0, X_R9, 0);
            tb_bind(c, a_ok);

            x_cmp32_mi(c, X_R9, 24, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, b_i32);
            x_movsd_rm(c, 1, X_R9, 16);
            x_jmp(c, b_ok);
            tb_bind(c, b_i32);
            x_cmp32_mi(c, X_R9, 24, JS_TAG_INT);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cvtsi2sd_rm(c, 1, X_R9, 16);
            tb_bind(c, b_ok);

            x_movq_rx(c, X_RAX, 0);
            x_movq_rx(c, X_RDI, 1);
            x_ucomisd(c, 0, 1);
            x_jcc(c, X_CC_P, mm_nan);
            x_movzx16_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.magic));
            x_test32_rr(c, X_R11, X_R11);
            x_jcc(c, X_CC_NE, mm_is_max);
            x_ucomisd(c, 0, 1);
            x_jcc(c, X_CC_E, mm_eq_min);
            x_jcc(c, X_CC_B, cf_number_f64_commit);
            x_jmp(c, mm_pick_b);
            tb_bind(c, mm_eq_min);
            x_or64_rr(c, X_RAX, X_RDI); /* min(-0.0, +0.0) -> -0.0 */
            x_movq_xr(c, 0, X_RAX);
            x_jmp(c, cf_number_f64_commit);

            tb_bind(c, mm_is_max);
            x_ucomisd(c, 0, 1);
            x_jcc(c, X_CC_E, mm_eq_max);
            x_jcc(c, X_CC_A, cf_number_f64_commit);
            tb_bind(c, mm_pick_b);
            x_mov_rr(c, X_RAX, X_RDI);
            x_movapd_xx(c, 0, 1);
            x_jmp(c, cf_number_f64_commit);
            tb_bind(c, mm_eq_max);
            x_pand(c, 0, 1); /* max(-0.0, +0.0) -> bits_a & bits_b = +0.0 */
            x_movq_rx(c, X_RAX, 0);
            x_jmp(c, cf_number_f64_commit);

            tb_bind(c, mm_nan);
            x_mov_ri64(c, X_RAX, 0x7ff8000000000000ULL);
            x_jmp(c, cf_scalar_f64_commit);
        }

        /* Canonical js_number(d): RAX = double bits, XMM0 = double -> Int32 iff bits(double(int32(d))) == bits(d) */
        tb_bind(c, cf_number_f64_commit);
        {
            x_cvttsd2si(c, X_RDI, 0);
            x_cvtsi2sd(c, 1, X_RDI);
            x_movq_rx(c, X_R11, 1);
            x_cmp64_rr(c, X_R11, X_RAX);
            x_jcc(c, X_CC_NE, cf_scalar_f64_commit);
            x_mov32_rr(c, X_RAX, X_RDI);
            x_jmp(c, cf_scalar_i32_commit);
        }

        tb_bind(c, cf_h_pow2);
        x_arch_entry(c);
        {
            int32_t p2_chk_f64 = tb_new_label(c), p2_base_ok = tb_new_label(c),
                    p2_f64_exp = tb_new_label(c);
            x_cmp32_ri(c, X_RSI, 2);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cmp32_mi(c, X_R9, 24, JS_TAG_INT);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, p2_chk_f64);
            x_cmp32_mi(c, X_R9, 0, 2);
            x_jcc(c, X_CC_E, p2_base_ok);
            x_jmp(c, cf_h_direct_c);
            tb_bind(c, p2_chk_f64);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_mov_ri64(c, X_RAX, 0x4000000000000000ULL);
            x_cmp64_mr(c, X_R9, 0, X_RAX);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            tb_bind(c, p2_base_ok);
            x_push(c, X_RCX);
            x_mov32_rm(c, X_RCX, X_R9, 16);
            x_cmp32_ri(c, X_RCX, 30);
            x_jcc(c, X_CC_A, p2_f64_exp);
            x_mov_ri32(c, X_RAX, 1);
            x_shl32_cl(c, X_RAX);
            x_pop(c, X_RCX);
            x_jmp(c, cf_scalar_i32_commit);
            tb_bind(c, p2_f64_exp);
            x_lea(c, X_RAX, X_RCX, 1022);
            x_pop(c, X_RCX);
            x_cmp32_ri(c, X_RAX, 2045);
            x_jcc(c, X_CC_A, cf_h_direct_c);
            x_add32_ri(c, X_RAX, 1);
            x_shl64_ri(c, X_RAX, 52);
            x_jmp(c, cf_scalar_f64_commit);
        }

        tb_bind(c, cf_scalar_f64_commit);
        {
            int32_t sf_free = tb_new_label(c), sf_th_dn = tb_new_label(c);
            int32_t sf_fn_dn = tb_new_label(c), sf_fn_dnf = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, sf_free);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, sf_fn_dn);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            tb_bind(c, sf_fn_dn);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, sf_th_dn);
            x_cmp32_mi(c, X_R9, -24, 0);
            x_jcc(c, X_CC_GE, sf_th_dn);
            x_mov_rm(c, X_RDI, X_R9, -32);
            x_cmp32_mi(c, X_RDI, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            x_cmp64_rr(c, X_RDI, X_R10);
            x_jcc(c, X_CC_E, cf_h_direct_c);
            x_sub32_mi(c, X_RDI, TJIT_RC_OFF, 1);
            tb_bind(c, sf_th_dn);
            {
                int32_t sf_fn_m = tb_new_label(c);
                x_test32_ri(c, X_RDX, 4);
                x_jcc(c, X_CC_NE, sf_fn_m);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                tb_bind(c, sf_fn_m);
            }
            x_mov_mr(c, X_R9, -32, X_RAX);
            x_mov_mi32(c, X_R9, -24, JS_TAG_FLOAT64);
            x_lea(c, X_R13, X_R9, -16);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);
            tb_bind(c, sf_free);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, sf_fn_dnf);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            tb_bind(c, sf_fn_dnf);
            x_mov_mr(c, X_R9, -16, X_RAX);
            x_mov_mi32(c, X_R9, -8, JS_TAG_FLOAT64);
            x_mov_rr(c, X_R13, X_R9);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);
        }

        /* AD4a: Pure-ASM Zero-Frame String.prototype.charCodeAt & String.fromCharCode */
        tb_bind(c, cf_h_charcodeat);
        x_arch_entry(c);
        {
            JSString dk_m, dk_s;
            memset(&dk_m, 0, sizeof(dk_m));
            dk_m.kind = 3;
            memset(&dk_s, 0, sizeof(dk_s));
            dk_s.kind = JS_STRING_KIND_SLICE;
            uint32_t kind_mask = 0, kind_slice = 0;
            memcpy(&kind_mask, (const uint8_t *)&dk_m + 4, 4);
            memcpy(&kind_slice, (const uint8_t *)&dk_s + 4, 4);

            int32_t cca_zero_arg = tb_new_label(c), cca_have_idx = tb_new_label(c);
            int32_t cca_kind_ok = tb_new_label(c), cca_n_norm = tb_new_label(c);
            int32_t cca_wide = tb_new_label(c), cca_w_norm = tb_new_label(c),
                    cca_oob = tb_new_label(c);

            int32_t cca_try_rope = tb_new_label(c), cca_have_str = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, cf_h_direct_c);
            x_mov_rm(c, X_R11, X_R9, -32);
            x_cmp32_mi(c, X_R9, -24, JS_TAG_STRING);
            x_jcc(c, X_CC_E, cca_have_str);
            x_cmp32_mi(c, X_R9, -24, JS_TAG_STRING_ROPE);
            x_jcc(c, X_CC_NE, cca_try_rope);
            x_cmp32_mi(c, X_R11, (int32_t)(offsetof(JSStringRope, right) + 8), JS_TAG_STRING);
            x_jcc(c, X_CC_NE, cca_try_rope);
            x_mov_rm(c, X_RAX, X_R11, (int32_t)offsetof(JSStringRope, right));
            x_cmp32_mi(c, X_RAX, 0, 0);
            x_jcc(c, X_CC_NE, cca_try_rope);
            x_cmp32_mi(c, X_R11, (int32_t)(offsetof(JSStringRope, left) + 8), JS_TAG_STRING);
            x_jcc(c, X_CC_NE, cca_try_rope);
            x_mov_rm(c, X_R11, X_R11,
                     (int32_t)offsetof(JSStringRope, left)); /* linearized flat JSString *s */
            x_jmp(c, cca_have_str);
            tb_bind(c, cca_try_rope);
            x_jmp(c, cf_h_direct_c);
            tb_bind(c, cca_have_str);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, cca_zero_arg);
            x_cmp32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_mov32_rm(c, X_RDI, X_R9, 0);
            x_jmp(c, cca_have_idx);
            tb_bind(c, cca_zero_arg);
            x_xor32_rr(c, X_RDI, X_RDI);
            tb_bind(c, cca_have_idx);
            x_mov32_rm(c, X_RAX, X_R11, 4);
            x_and32_ri(c, X_RAX, (int32_t)kind_mask);
            x_jcc(c, X_CC_E, cca_kind_ok);
            x_cmp32_ri(c, X_RAX, (int32_t)kind_slice);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            tb_bind(c, cca_kind_ok);

            x_mov32_rm(c, X_RAX, X_R11, 0); /* bit 31 = is_wide_char, bits 0..30 = len */
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_S, cca_wide);
            x_cmp32_rr(c, X_RDI, X_RAX);
            x_jcc(c, X_CC_AE, cca_oob);
            x_mov32_rm(c, X_RAX, X_R11, 4);
            x_and32_ri(c, X_RAX, (int32_t)kind_mask);
            x_jcc(c, X_CC_E, cca_n_norm);
            x_mov32_rm(c, X_RAX, X_R11,
                       (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
            x_add64_rr(c, X_RDI, X_RAX);
            x_mov_rm(c, X_R11, X_R11,
                     (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
            tb_bind(c, cca_n_norm);
            x_add64_rr(c, X_R11, X_RDI);
            x_movzx8_rm(c, X_RAX, X_R11, (int32_t)sizeof(JSString));
            x_jmp(c, cf_scalar_i32_commit);

            tb_bind(c, cca_wide);
            x_and32_ri(c, X_RAX, 0x7fffffff);
            x_cmp32_rr(c, X_RDI, X_RAX);
            x_jcc(c, X_CC_AE, cca_oob);
            x_shl64_ri(c, X_RDI, 1);
            x_mov32_rm(c, X_RAX, X_R11, 4);
            x_and32_ri(c, X_RAX, (int32_t)kind_mask);
            x_jcc(c, X_CC_E, cca_w_norm);
            x_mov32_rm(c, X_RAX, X_R11,
                       (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
            x_add64_rr(c, X_RDI, X_RAX);
            x_mov_rm(c, X_R11, X_R11,
                     (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
            tb_bind(c, cca_w_norm);
            x_add64_rr(c, X_R11, X_RDI);
            x_movzx16_rm(c, X_RAX, X_R11, (int32_t)sizeof(JSString));
            x_jmp(c, cf_scalar_i32_commit);

            tb_bind(c, cca_oob);
            x_mov_ri64(c, X_RAX, 0x7ff8000000000000ULL);
            x_jmp(c, cf_scalar_f64_commit);
        }

        tb_bind(c, cf_h_fromcharcode);
        x_arch_entry(c);
        {
            void **lc = tjit_ensure_latin1_chars(jrt);
            int32_t fcc_free = tb_new_label(c), fcc_th_dn = tb_new_label(c);
            int32_t fcc_fn1 = tb_new_label(c), fcc_fn2 = tb_new_label(c);
            if (!lc) {
                x_jmp(c, cf_h_direct_c);
            } else {
                x_cmp32_ri(c, X_RSI, 1);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_movzx16_rm(c, X_RDI, X_R9, 0);
                x_cmp32_ri(c, X_RDI, 255);
                x_jcc(c, X_CC_A, cf_h_direct_c);
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)lc);
                x_mov_rm_idx(c, X_RAX, X_R11, X_RDI, 3, 0);
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, cf_h_direct_c);

                {
                    int32_t fcc_fn_chk = tb_new_label(c);
                    x_test32_ri(c, X_RDX, 4);
                    x_jcc(c, X_CC_NE, fcc_fn_chk);
                    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, cf_h_direct_c);
                    tb_bind(c, fcc_fn_chk);
                }
                x_test32_ri(c, X_RDX, 1);
                x_jcc(c, X_CC_E, fcc_free);
                x_test32_ri(c, X_RDX, 8);
                x_jcc(c, X_CC_NE, fcc_th_dn);
                x_cmp32_mi(c, X_R9, -24, 0);
                x_jcc(c, X_CC_GE, fcc_th_dn);
                x_mov_rm(c, X_RDI, X_R9, -32);
                x_cmp32_mi(c, X_RDI, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, cf_h_direct_c);
                x_cmp64_rr(c, X_RDI, X_R10);
                x_jcc(c, X_CC_E, cf_h_direct_c);
                x_sub32_mi(c, X_RDI, TJIT_RC_OFF, 1);
                tb_bind(c, fcc_th_dn);
                x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_test32_ri(c, X_RDX, 4);
                x_jcc(c, X_CC_NE, fcc_fn1);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                tb_bind(c, fcc_fn1);
                x_mov_mr(c, X_R9, -32, X_RAX);
                x_mov_mi32(c, X_R9, -24, JS_TAG_STRING);
                x_lea(c, X_R13, X_R9, -16);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_ret(c);

                tb_bind(c, fcc_free);
                x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_test32_ri(c, X_RDX, 4);
                x_jcc(c, X_CC_NE, fcc_fn2);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                tb_bind(c, fcc_fn2);
                x_mov_mr(c, X_R9, -16, X_RAX);
                x_mov_mi32(c, X_R9, -8, JS_TAG_STRING);
                x_mov_rr(c, X_R13, X_R9);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_ret(c);
            }
        }

        /* AK2c: Pure-ASM Zero-Frame String.prototype.charAt & 1-char Latin-1 indexOf / includes */
        tb_bind(c, cf_h_charat);
        x_arch_entry(c);
        {
            void **lc = tjit_ensure_latin1_chars(jrt);
            JSString dk_m, dk_s;
            memset(&dk_m, 0, sizeof(dk_m));
            dk_m.kind = 3;
            memset(&dk_s, 0, sizeof(dk_s));
            dk_s.kind = JS_STRING_KIND_SLICE;
            uint32_t kind_mask = 0, kind_slice = 0;
            memcpy(&kind_mask, (const uint8_t *)&dk_m + 4, 4);
            memcpy(&kind_slice, (const uint8_t *)&dk_s + 4, 4);
            if (!lc) {
                x_jmp(c, cf_h_direct_c);
            } else {
                int32_t ca_zero = tb_new_label(c), ca_idx = tb_new_label(c),
                        ca_kok = tb_new_label(c);
                int32_t ca_norm = tb_new_label(c), ca_oob = tb_new_label(c),
                        ca_have = tb_new_label(c);
                int32_t ca_th_dn = tb_new_label(c), ca_fn_dn = tb_new_label(c);
                int32_t ca_have_str = tb_new_label(c);
                x_test32_ri(c, X_RDX, 1);
                x_jcc(c, X_CC_E, cf_h_direct_c);
                x_mov_rm(c, X_R11, X_R9, -32);
                x_cmp32_mi(c, X_R9, -24, JS_TAG_STRING);
                x_jcc(c, X_CC_E, ca_have_str);
                x_cmp32_mi(c, X_R9, -24, JS_TAG_STRING_ROPE);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_cmp32_mi(c, X_R11, (int32_t)(offsetof(JSStringRope, right) + 8), JS_TAG_STRING);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_mov_rm(c, X_RAX, X_R11, (int32_t)offsetof(JSStringRope, right));
                x_cmp32_mi(c, X_RAX, 0, 0);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_cmp32_mi(c, X_R11, (int32_t)(offsetof(JSStringRope, left) + 8), JS_TAG_STRING);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_mov_rm(c, X_R11, X_R11, (int32_t)offsetof(JSStringRope, left));
                tb_bind(c, ca_have_str);
                x_test32_rr(c, X_RSI, X_RSI);
                x_jcc(c, X_CC_E, ca_zero);
                x_cmp32_ri(c, X_RSI, 1);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_mov32_rm(c, X_RDI, X_R9, 0);
                x_jmp(c, ca_idx);
                tb_bind(c, ca_zero);
                x_xor32_rr(c, X_RDI, X_RDI);
                tb_bind(c, ca_idx);
                x_mov32_rm(c, X_RAX, X_R11, 4);
                x_and32_ri(c, X_RAX, (int32_t)kind_mask);
                x_jcc(c, X_CC_E, ca_kok);
                x_cmp32_ri(c, X_RAX, (int32_t)kind_slice);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                tb_bind(c, ca_kok);

                x_mov32_rm(c, X_RAX, X_R11, 0);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_S, cf_h_direct_c);
                x_cmp32_rr(c, X_RDI, X_RAX);
                x_jcc(c, X_CC_AE, ca_oob);
                x_mov32_rm(c, X_RAX, X_R11, 4);
                x_and32_ri(c, X_RAX, (int32_t)kind_mask);
                x_jcc(c, X_CC_E, ca_norm);
                x_mov32_rm(c, X_RAX, X_R11,
                           (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
                x_add64_rr(c, X_RDI, X_RAX);
                x_mov_rm(c, X_R11, X_R11,
                         (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
                tb_bind(c, ca_norm);
                x_add64_rr(c, X_R11, X_RDI);
                x_movzx8_rm(c, X_RDI, X_R11, (int32_t)sizeof(JSString));
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)lc);
                x_mov_rm_idx(c, X_RAX, X_R11, X_RDI, 3, 0);
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, cf_h_direct_c);
                x_jmp(c, ca_have);

                tb_bind(c, ca_oob);
                x_mov_rm(c, X_R11, X_R12, offsetof(JSContext, rt));
                x_mov_rm(c, X_R11, X_R11, offsetof(JSRuntime, atom_array));
                x_mov_rm(c, X_RAX, X_R11, (int32_t)(JS_ATOM_empty_string * sizeof(void *)));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, cf_h_direct_c);

                tb_bind(c, ca_have);
                x_test32_ri(c, X_RDX, 8);
                x_jcc(c, X_CC_NE, ca_th_dn);
                x_mov_rm(c, X_RDI, X_R9, -32);
                x_cmp32_mi(c, X_RDI, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, cf_h_direct_c);
                x_sub32_mi(c, X_RDI, TJIT_RC_OFF, 1);
                tb_bind(c, ca_th_dn);
                x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_test32_ri(c, X_RDX, 4);
                x_jcc(c, X_CC_NE, ca_fn_dn);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                tb_bind(c, ca_fn_dn);
                x_mov_mr(c, X_R9, -32, X_RAX);
                x_mov_mi32(c, X_R9, -24, JS_TAG_STRING);
                x_lea(c, X_R13, X_R9, -16);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_ret(c);
            }
        }

        /* 1b) Pure-ASM Array.isArray(x) */
        tb_bind(c, cf_h_is_array);
        x_arch_entry(c);
        {
            int32_t ia_not_obj = tb_new_label(c), ia_arg_noref = tb_new_label(c);
            int32_t ia_arg_done = tb_new_label(c);
            int32_t ia_free_call = tb_new_label(c), ia_th_done = tb_new_label(c);
            int32_t ia_fn_ok = tb_new_label(c);
            int32_t ia_fn1 = tb_new_label(c), ia_fn2 = tb_new_label(c);
            int32_t ia_dec_arg1 = tb_new_label(c), ia_dec_arg2 = tb_new_label(c);
            x_cmp32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, cf_h_direct_c);
            x_mov32_rm(c, X_RDI, X_R9, 8);
            x_cmp32_ri(c, X_RDI, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, ia_not_obj);
            x_mov_rm(c, X_R11, X_R9, 0);
            x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_PROXY);
            x_jcc(c, X_CC_E, slow_lbl);
            x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
            x_setcc(c, X_CC_E, X_RAX);
            x_movzx8_rr(c, X_RAX, X_RAX);
            x_test32_ri(c, X_RDX, 2);
            x_jcc(c, X_CC_NE, ia_arg_noref);
            x_cmp32_mi(c, X_R11, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            x_cmp64_rr(c, X_R11, X_R10);
            x_jcc(c, X_CC_E, cf_h_direct_c);
            x_jmp(c, ia_arg_done);

            tb_bind(c, ia_not_obj);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_test32_ri(c, X_RDX, 2);
            x_jcc(c, X_CC_NE, ia_arg_noref);
            x_test32_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_NS, ia_arg_noref);
            x_mov_rm(c, X_R11, X_R9, 0);
            x_cmp32_mi(c, X_R11, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            x_cmp64_rr(c, X_R11, X_R10);
            x_jcc(c, X_CC_E, cf_h_direct_c);
            x_jmp(c, ia_arg_done);

            tb_bind(c, ia_arg_noref);
            x_xor32_rr(c, X_R11, X_R11);

            /* All bailouts happen BEFORE any ref_count decrement (X_R11 = owned arg0 ptr or 0). */
            tb_bind(c, ia_arg_done);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, ia_fn_ok);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            tb_bind(c, ia_fn_ok);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, ia_free_call);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, ia_th_done);
            x_cmp32_mi(c, X_R9, -24, 0);
            x_jcc(c, X_CC_GE, ia_th_done);
            x_mov_rm(c, X_RDI, X_R9, -32);
            x_cmp32_mi(c, X_RDI, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, cf_h_direct_c);
            x_cmp64_rr(c, X_RDI, X_R10);
            x_jcc(c, X_CC_E, cf_h_direct_c);
            x_cmp64_rr(c, X_RDI, X_R11);
            x_jcc(c, X_CC_E, cf_h_direct_c);
            x_sub32_mi(c, X_RDI, TJIT_RC_OFF, 1);
            tb_bind(c, ia_th_done);
            x_test64_rr(c, X_R11, X_R11);
            x_jcc(c, X_CC_E, ia_dec_arg1);
            x_sub32_mi(c, X_R11, TJIT_RC_OFF, 1);
            tb_bind(c, ia_dec_arg1);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, ia_fn1);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            tb_bind(c, ia_fn1);
            x_mov_mr(c, X_R9, -32, X_RAX);
            x_mov_mi32(c, X_R9, -24, JS_TAG_BOOL);
            x_lea(c, X_R13, X_R9, -16);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);

            tb_bind(c, ia_free_call);
            x_test64_rr(c, X_R11, X_R11);
            x_jcc(c, X_CC_E, ia_dec_arg2);
            x_sub32_mi(c, X_R11, TJIT_RC_OFF, 1);
            tb_bind(c, ia_dec_arg2);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, ia_fn2);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            tb_bind(c, ia_fn2);
            x_mov_mr(c, X_R9, -16, X_RAX);
            x_mov_mi32(c, X_R9, -8, JS_TAG_BOOL);
            x_mov_rr(c, X_R13, X_R9);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);

            /* AE4b: Pure-ASM Zero-Frame Number.isInteger / Number.isFinite / Number.isNaN */
            tb_bind(c, cf_h_num_pred);
            x_arch_entry(c);
            {
                int32_t np_f64 = tb_new_label(c), np_chk_fin = tb_new_label(c);
                int32_t np_chk_nan = tb_new_label(c), np_int_false = tb_new_label(c);
                x_cmp32_ri(c, X_RSI, 1);
                x_jcc(c, X_CC_NE, cf_h_direct_c);
                x_mov32_rm(c, X_RDI, X_R9, 8);
                x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
                x_test32_rr(c, X_RDI, X_RDI);
                x_jcc(c, X_CC_NE, np_f64);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)js_number_isNaN);
                x_cmp64_rr(c, X_R11, X_RAX);
                x_setcc(c, X_CC_NE, X_RAX);
                x_movzx8_rr(c, X_RAX, X_RAX);
                x_jmp(c, ia_arg_noref);

                tb_bind(c, np_f64);
                x_cmp32_ri(c, X_RDI, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, ia_not_obj);
                x_mov_rm(c, X_RDI, X_R9, 0);
                x_shl64_ri(c, X_RDI, 1);
                x_mov_ri64(c, X_RAX, 0xFFE0000000000000ULL);
                x_cmp64_rr(c, X_RDI, X_RAX);

                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)js_number_isInteger);
                x_cmp64_rr(c, X_R11, X_RAX);
                x_jcc(c, X_CC_NE, np_chk_fin);
                x_mov_ri64(c, X_RAX, 0xFFE0000000000000ULL);
                x_cmp64_rr(c, X_RDI, X_RAX);
                x_jcc(c, X_CC_AE, np_int_false);
                x_movsd_rm(c, 0, X_R9, 0);
                x_roundsd_rr(c, 1, 0, 0x0B);
                x_ucomisd(c, 0, 1);
                x_setcc(c, X_CC_E, X_RAX);
                x_movzx8_rr(c, X_RAX, X_RAX);
                x_jmp(c, ia_arg_noref);
                tb_bind(c, np_int_false);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_jmp(c, ia_arg_noref);

                tb_bind(c, np_chk_fin);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)js_number_isFinite);
                x_cmp64_rr(c, X_R11, X_RAX);
                x_jcc(c, X_CC_NE, np_chk_nan);
                x_mov_ri64(c, X_RAX, 0xFFE0000000000000ULL);
                x_cmp64_rr(c, X_RDI, X_RAX);
                x_setcc(c, X_CC_B, X_RAX);
                x_movzx8_rr(c, X_RAX, X_RAX);
                x_jmp(c, ia_arg_noref);

                tb_bind(c, np_chk_nan);
                x_mov_ri64(c, X_RAX, 0xFFE0000000000000ULL);
                x_cmp64_rr(c, X_RDI, X_RAX);
                x_setcc(c, X_CC_A, X_RAX);
                x_movzx8_rr(c, X_RAX, X_RAX);
                x_jmp(c, ia_arg_noref);
            }
        }

        /* 3) Borrow-Aware Array.prototype.pop() dense fast_array */
        tb_bind(c, cf_h_pop);
        x_arch_entry(c);
        {
            int32_t pop_empty = tb_new_label(c), pop_th_ok = tb_new_label(c);
            int32_t pop_fn1 = tb_new_label(c), pop_th1 = tb_new_label(c);
            int32_t pop_fn2 = tb_new_label(c), pop_th2 = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, slow_lbl);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.magic));
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_cmp32_mi(c, X_R9, -24, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_mov_rm(c, X_R8, X_R9, -32);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, pop_th_ok);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            tb_bind(c, pop_th_ok);
            x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
            x_jcc(c, X_CC_E, slow_lbl);
            x_test8_mi(c, X_R8, (int32_t)ex_o, ex_m);
            x_jcc(c, X_CC_E, slow_lbl);
            x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, shape));
            x_mov32_rm(c, X_RAX, X_RDI, offsetof(JSShape, prop_hash_mask));
            x_add32_ri(c, X_RAX, 1);
            x_shl64_ri(c, X_RAX, 2);
            x_add64_rr(c, X_RDI, X_RAX);
            x_mov32_rm(c, X_RAX, X_RDI, (int32_t)offsetof(JSShape, hash_table));
            x_test32_ri(c, X_RAX, wr_mask);
            x_jcc(c, X_CC_E, slow_lbl);

            x_mov32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.count));
            x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, prop));
            x_cmp32_mi(c, X_RDI, offsetof(JSProperty, u.value) + 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_mov32_rm(c, X_R11, X_RDI, offsetof(JSProperty, u.value));
            x_cmp32_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, pop_empty);

            x_sub32_ri(c, X_RAX, 1);
            x_mov32_mr(c, X_R8, offsetof(JSObject, u.array.count), X_RAX);
            x_mov32_mr(c, X_RDI, offsetof(JSProperty, u.value), X_RAX);
            x_shl64_ri(c, X_RAX, 4);
            x_mov_rm(c, X_R11, X_R8, offsetof(JSObject, u.array.u.values));
            x_add64_rr(c, X_R11, X_RAX);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, pop_fn1);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            tb_bind(c, pop_fn1);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, pop_th1);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            tb_bind(c, pop_th1);
            x_load_jsval(c, X_RAX, X_RDX, X_R11, 0);
            x_store_jsval(c, X_R9, -32, X_RAX, X_RDX);
            x_lea(c, X_R13, X_R9, -16);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);

            tb_bind(c, pop_empty);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, pop_fn2);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            tb_bind(c, pop_fn2);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, pop_th2);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            tb_bind(c, pop_th2);
            x_mov_mi32(c, X_R9, -32, 0);
            x_mov_mi32(c, X_R9, -24, JS_TAG_UNDEFINED);
            x_lea(c, X_R13, X_R9, -16);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);
        }

        /* 4) Borrow-Aware Array.prototype.push(...items) multi-arg dense fast_array */
        tb_bind(c, cf_h_push);
        x_arch_entry(c);
        {
            size_t sap_o = tjit_bf_layout()->ctx_sap_off;
            uint8_t sap_m = tjit_bf_layout()->ctx_sap_mask;
            int32_t push_th_ok = tb_new_label(c);
            int32_t push_loop_own = tb_new_label(c), push_loop_bor = tb_new_label(c),
                    push_bor_nx = tb_new_label(c);
            int32_t push_done = tb_new_label(c), push_fn_ok = tb_new_label(c),
                    push_th_done = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, slow_lbl);
            x_test8_mi(c, X_R12, (int32_t)sap_o, sap_m);
            x_jcc(c, X_CC_E, slow_lbl);
            x_cmp32_ri(c, X_RSI, 8);
            x_jcc(c, X_CC_A, slow_lbl);
            x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.magic));
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_cmp32_mi(c, X_R9, -24, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_mov_rm(c, X_R8, X_R9, -32);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, push_th_ok);
            x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            tb_bind(c, push_th_ok);
            x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
            x_jcc(c, X_CC_E, slow_lbl);
            x_test8_mi(c, X_R8, (int32_t)ex_o, ex_m);
            x_jcc(c, X_CC_E, slow_lbl);
            x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, shape));
            x_mov32_rm(c, X_RAX, X_RDI, offsetof(JSShape, prop_hash_mask));
            x_add32_ri(c, X_RAX, 1);
            x_shl64_ri(c, X_RAX, 2);
            x_add64_rr(c, X_RDI, X_RAX);
            x_mov32_rm(c, X_RAX, X_RDI, (int32_t)offsetof(JSShape, hash_table));
            x_test32_ri(c, X_RAX, wr_mask);
            x_jcc(c, X_CC_E, slow_lbl);

            int32_t push_grow_lbl = tb_new_label(c), push_cap_ok = tb_new_label(c);
            x_mov32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.count));
            x_cmp32_ri(c, X_RAX, 0x7FFFFFF0);
            x_jcc(c, X_CC_A, slow_lbl);
            x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, prop));
            x_cmp32_mi(c, X_RDI, offsetof(JSProperty, u.value) + 8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_mov32_rm(c, X_R11, X_RDI, offsetof(JSProperty, u.value));
            x_cmp32_rr(c, X_RAX, X_R11);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_mov32_rr(c, X_R11, X_RAX);
            x_add32_rr(c, X_R11, X_RSI);
            x_cmp32_rm(c, X_R11, X_R8, offsetof(JSObject, u.array.u1.size));
            x_jcc(c, X_CC_A, push_grow_lbl);
            x_jmp(c, push_cap_ok);

            /* Cold zero-frame capacity expansion (RSP % 16 == 8 -> 7 pushes = 56B => RSP % 16 == 0) */
            tb_bind(c, push_grow_lbl);
            x_push(c, X_RSI);
            x_push(c, X_RDX);
            x_push(c, X_RCX);
            x_push(c, X_R8);
            x_push(c, X_R9);
            x_push(c, X_R10);
            x_push(c, X_RAX);
            x_mov_rr(c, X_RDI, X_R12);
            x_mov_rr(c, X_RSI, X_R8);
            x_mov32_rr(c, X_RDX, X_R11);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_grow_array_no_gc);
            x_call_c_reg(c, X_RAX);
            x_mov32_rr(c, X_R11, X_RAX);
            x_pop(c, X_RAX);
            x_pop(c, X_R10);
            x_pop(c, X_R9);
            x_pop(c, X_R8);
            x_pop(c, X_RCX);
            x_pop(c, X_RDX);
            x_pop(c, X_RSI);
            x_test32_rr(c, X_R11, X_R11);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, prop));
            tb_bind(c, push_cap_ok);

            x_mov32_rr(c, X_R11, X_RAX);
            x_add32_rr(c, X_RAX, X_RSI);
            x_mov32_mr(c, X_R8, offsetof(JSObject, u.array.count), X_RAX);
            x_mov32_mr(c, X_RDI, offsetof(JSProperty, u.value), X_RAX);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, push_done);
            x_shl64_ri(c, X_R11, 4);
            x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, u.array.u.values));
            x_add64_rr(c, X_RDI, X_R11);
            x_mov_rr(c, X_R11, X_R9);
            x_push(c, X_RDX);
            x_test32_ri(c, X_RDX, 2);
            x_jcc(c, X_CC_NE, push_loop_bor);

            tb_bind(c, push_loop_own);
            x_load_jsval(c, X_RCX, X_RDX, X_R11, 0);
            x_store_jsval(c, X_RDI, 0, X_RCX, X_RDX);
            x_add64_ri(c, X_R11, 16);
            x_add64_ri(c, X_RDI, 16);
            x_sub32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, push_loop_own);
            x_pop(c, X_RDX);
            x_jmp(c, push_done);

            tb_bind(c, push_loop_bor);
            x_load_jsval(c, X_RCX, X_RDX, X_R11, 0);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NS, push_bor_nx);
            x_add32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            tb_bind(c, push_bor_nx);
            x_store_jsval(c, X_RDI, 0, X_RCX, X_RDX);
            x_add64_ri(c, X_R11, 16);
            x_add64_ri(c, X_RDI, 16);
            x_sub32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, push_loop_bor);
            x_pop(c, X_RDX);

            tb_bind(c, push_done);
            x_test32_ri(c, X_RDX, 4);
            x_jcc(c, X_CC_NE, push_fn_ok);
            x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
            tb_bind(c, push_fn_ok);
            x_test32_ri(c, X_RDX, 8);
            x_jcc(c, X_CC_NE, push_th_done);
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            tb_bind(c, push_th_done);
            x_mov32_mr(c, X_R9, -32, X_RAX);
            x_mov_mi32(c, X_R9, -24, JS_TAG_INT);
            x_lea(c, X_R13, X_R9, -16);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);
        }

        /* 5) Direct Per-Family C Leaf Trampolines (R8 = slot->c_handler) */
        {
            int32_t af_exc = tb_new_label(c), af_m0 = tb_new_label(c);
#ifndef _WIN32
            /* Pure-ASM SysV64 JS_CFUNC_generic fast lane (eliminates C bridge & lazy-sf call overhead) */
            {
                const int32_t c_sf_sz = (int32_t)((sizeof(JSStackFrame) + 15u) & ~(size_t)15u);
                const int32_t off_argc = c_sf_sz + 0;
                const int32_t off_ism = c_sf_sz + 8;
                const int32_t off_argv = c_sf_sz + 16;
                const int32_t off_fn = c_sf_sz + 24;
                const int32_t off_prev = c_sf_sz + 32;
                const int32_t frame_sz = c_sf_sz + 40; /* 16k + 8 => RSP 16B-aligned after sub */
                const int32_t sf_off = -(int32_t)sizeof(JSStackFrame);
                const TJitBitfieldLayout *bf_g = tjit_bf_layout();
                int32_t gcf_stk_ok = tb_new_label(c), gcf_have_sf = tb_new_label(c);
                int32_t gcf_slow_sf = tb_new_label(c);
                int32_t gcf_strict0 = tb_new_label(c), gcf_strict_done = tb_new_label(c);
                int32_t gcf_meth_this = tb_new_label(c), gcf_do_call = tb_new_label(c);
                int32_t gcf_exc = tb_new_label(c), gcf_gen_commit = tb_new_label(c);
                int32_t gcf_free_fn0 = tb_new_label(c);
                int32_t gcf_args_done = tb_new_label(c), gcf_args_cold = tb_new_label(c);
                int32_t gcf_fn_rc1 = tb_new_label(c), gcf_fn_done = tb_new_label(c);
                int32_t gcf_th_done = tb_new_label(c), gcf_th_cold = tb_new_label(c);
                int32_t gcf_store_m0 = tb_new_label(c);

                tb_bind(c, cf_h_generic_c);
                x_arch_entry(c);
                x_movzx8_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.cproto));
                x_cmp32_ri(c, X_RAX, JS_CFUNC_generic);
                x_jcc(c, X_CC_NE, cf_h_reentrant_c);
                x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)js_function_call);
                x_cmp64_rr(c, X_R11, X_RAX);
                x_jcc(c, X_CC_E, cf_h_reentrant_c);
                x_movzx8_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.length));
                x_cmp32_rr(c, X_RSI, X_RAX);
                x_jcc(c, X_CC_B, cf_h_reentrant_c);
                x_cmp32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
                x_jcc(c, X_CC_LE, cf_h_reentrant_c);
                x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
                x_mov_rm(c, X_RAX, X_RDI, offsetof(JSRuntime, stack_limit));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, gcf_stk_ok);
                x_lea(c, X_RAX, X_RSP, -512);
                x_cmp64_rm(c, X_RAX, X_RDI, offsetof(JSRuntime, stack_limit));
                x_jcc(c, X_CC_B, cf_h_reentrant_c);
                tb_bind(c, gcf_stk_ok);

                /* Ensure caller sf is linked (inline root-leaf init or 1-shot lazy_init_leaf_sf) */
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, gcf_have_sf);
                x_cmp64_mi32(c, X_RBX, 184, 0);
                x_jcc(c, X_CC_NE, gcf_slow_sf);
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, arg_buf));
                x_cmp64_mr(c, X_RBX, offsetof(TJitState, argv), X_RAX);
                x_jcc(c, X_CC_NE, gcf_slow_sf);
                x_cmp32_mi(c, X_RBX, offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
                x_jcc(c, X_CC_NE, gcf_slow_sf);
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, b));
                x_movzx16_rm(c, X_RAX, X_RAX, offsetof(JSFunctionBytecode, var_ref_count));
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, gcf_slow_sf);
#ifdef QJS_DEBUGGER
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, b));
                x_mov_rm(c, X_RAX, X_RAX, offsetof(JSFunctionBytecode, tjit_code));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, gcf_slow_sf);
                x_test32_mi(c, X_RAX, offsetof(TJitCode, flags), TJIT_FLAG_ELIDED_ARGS);
                x_jcc(c, X_CC_NE, gcf_slow_sf);
#endif

                /* All guards passed: inline root leaf sf init at RBX + sf_off */
                x_mov_rm(c, X_RAX, X_RDI, offsetof(JSRuntime, current_stack_frame));
                x_mov_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, prev_frame), X_RAX);
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, func_obj));
                x_mov_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, cur_func), X_RAX);
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, func_obj) + 8);
                x_mov_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, cur_func) + 8, X_RAX);
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, arg_buf));
                x_mov_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, arg_buf), X_RAX);
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, var_buf));
                x_mov_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, var_buf), X_RAX);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_mov_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, var_refs), X_RAX);
                x_mov16_mi(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, var_ref_count), 0);
                x_mov_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, cur_sp), X_RAX);
                x_mov_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, cur_gc_obj), X_RAX);
                x_mov8_mi(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, is_constructor), 0);
                x_mov32_rm(c, X_RAX, X_RBX, offsetof(TJitState, argc));
                x_mov16_mr(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, arg_count), X_RAX);
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, b));
                x_test8_mi(c, X_RAX, (int32_t)bf_g->fb_strict_off, bf_g->fb_strict_mask);
                x_jcc(c, X_CC_E, gcf_strict0);
                x_mov8_mi(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, is_strict_mode), 1);
                x_jmp(c, gcf_strict_done);
                tb_bind(c, gcf_strict0);
                x_mov8_mi(c, X_RBX, sf_off + (int32_t)offsetof(JSStackFrame, is_strict_mode), 0);
                tb_bind(c, gcf_strict_done);
                x_lea(c, X_RAX, X_RBX, sf_off);
                x_mov_mr(c, X_RDI, offsetof(JSRuntime, current_stack_frame), X_RAX);
                x_mov_mr(c, X_RBX, offsetof(TJitState, sf), X_RAX);
                x_jmp(c, gcf_have_sf);

                tb_bind(c, gcf_slow_sf);
                x_sub64_ri(c, X_RSP, 56);
                x_mov_mr(c, X_RSP, 0, X_RSI);
                x_mov_mr(c, X_RSP, 8, X_RDX);
                x_mov_mr(c, X_RSP, 16, X_RCX);
                x_mov_mr(c, X_RSP, 24, X_R9);
                x_mov_mr(c, X_RSP, 32, X_R10);
                x_mov_mr(c, X_RSP, 40, X_R11);
                x_mov_rr(c, X_RDI, X_RBX);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
                x_call_c_reg(c, X_RAX);
                x_mov_rm(c, X_RSI, X_RSP, 0);
                x_mov_rm(c, X_RDX, X_RSP, 8);
                x_mov_rm(c, X_RCX, X_RSP, 16);
                x_mov_rm(c, X_R9, X_RSP, 24);
                x_mov_rm(c, X_R10, X_RSP, 32);
                x_mov_rm(c, X_R11, X_RSP, 40);
                x_add64_ri(c, X_RSP, 56);
                x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));

                tb_bind(c, gcf_have_sf);
                x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
                x_lea(c, X_R8, X_RCX, 1);
                x_mov_mr(c, X_RAX, offsetof(JSStackFrame, cur_pc), X_R8);

                tjit_emit_materialize_borrowed_asm(c, X_R9);
                x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);

                x_sub64_ri(c, X_RSP, frame_sz);
                x_mov32_mr(c, X_RSP, off_argc, X_RSI);
                x_mov32_mr(c, X_RSP, off_ism, X_RDX);
                x_mov_mr(c, X_RSP, off_argv, X_R9);
                x_mov_mr(c, X_RSP, off_fn, X_R10);

                /* Initialize & link c_sf at [RSP + 0..c_sf_sz-1] */
                x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
                x_mov_rm(c, X_RAX, X_RDI, offsetof(JSRuntime, current_stack_frame));
                x_mov_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, prev_frame), X_RAX);
                x_mov_mr(c, X_RSP, off_prev, X_RAX);
                x_mov_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, cur_func), X_R10);
                x_mov_mi32(c, X_RSP, (int32_t)offsetof(JSStackFrame, cur_func) + 8, JS_TAG_OBJECT);
                x_mov_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, arg_buf), X_R9);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_mov_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, var_buf), X_RAX);
                x_mov_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, var_refs), X_RAX);
                x_mov_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, cur_pc), X_RAX);
                x_mov_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, cur_sp), X_RAX);
                x_mov_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, cur_gc_obj), X_RAX);
                x_mov16_mi(c, X_RSP, (int32_t)offsetof(JSStackFrame, var_ref_count), 0);
                x_mov16_mr(c, X_RSP, (int32_t)offsetof(JSStackFrame, arg_count), X_RSI);
                x_mov8_mi(c, X_RSP, (int32_t)offsetof(JSStackFrame, is_strict_mode), 1);
                x_mov8_mi(c, X_RSP, (int32_t)offsetof(JSStackFrame, is_constructor), 0);
                x_mov_mr(c, X_RDI, offsetof(JSRuntime, current_stack_frame), X_RSP);

                /* Invoke fn->u.cfunc.c_function.generic(ctx, this_val, argc, argv) directly! */
                x_mov_rr(c, X_RDI, X_R12);
                x_mov32_rr(c, X_RCX, X_RSI);
                x_mov_rr(c, X_R8, X_R9);
                x_test32_ri(c, X_RDX, 1);
                x_jcc(c, X_CC_NE, gcf_meth_this);
                x_xor32_rr(c, X_RSI, X_RSI);
                x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
                x_jmp(c, gcf_do_call);
                tb_bind(c, gcf_meth_this);
                x_mov_rm(c, X_RSI, X_R9, -32);
                x_mov_rm(c, X_RDX, X_R9, -24);
                tb_bind(c, gcf_do_call);
                x_call_reg(c, X_R11);

                /* Unlink c_sf immediately */
                x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
                x_mov_rm(c, X_RCX, X_RSP, off_prev);
                x_mov_mr(c, X_RDI, offsetof(JSRuntime, current_stack_frame), X_RCX);

                x_cmp32_ri(c, X_RDX, JS_TAG_EXCEPTION);
                x_jcc(c, X_CC_E, gcf_exc);

                x_mov_rm(c, X_R9, X_RSP, off_argv);
                x_mov_rm(c, X_R10, X_RSP, off_fn);
                x_mov32_rm(c, X_RSI, X_RSP, off_argc);
                x_mov32_rm(c, X_RCX, X_RSP, off_ism);
                x_mov32_rr(c, X_R8, X_RSI);
                x_or32_rr(c, X_R8, X_RCX);
                x_jcc(c, X_CC_NE, gcf_gen_commit);

                /* Zero-arg non-method fast commit (sigA(), sigB(), etc.) */
                x_store_jsval(c, X_R9, -16, X_RAX, X_RDX);
                x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, gcf_free_fn0);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                x_mov_rr(c, X_R13, X_R9);
                x_add64_ri(c, X_RSP, frame_sz);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_ret(c);

                tb_bind(c, gcf_free_fn0);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_rr(c, X_RSI, X_R10);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
                x_call_c_reg(c, X_RAX);
                x_mov_rm(c, X_R13, X_RSP, off_argv);
                x_add64_ri(c, X_RSP, frame_sz);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_ret(c);

                /* General commit (argc > 0 or is_method): save return JSValue at [RSP + 0..15] */
                tb_bind(c, gcf_gen_commit);
                x_store_jsval(c, X_RSP, 0, X_RAX, X_RDX);
                x_test32_rr(c, X_RSI, X_RSI);
                x_jcc(c, X_CC_E, gcf_args_done);
                x_mov_rr(c, X_RDI, X_R9);
                x_mov32_rr(c, X_RCX, X_RSI);
                tjit_emit_decref_val_loop(c, gcf_args_cold);
                x_jmp(c, gcf_args_done);

                tb_bind(c, gcf_args_cold);
                x_mov_rr(c, X_RSI, X_RDI);
                x_mov32_rr(c, X_RDX, X_RCX);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
                x_call_c_reg(c, X_RAX);
                x_mov_rm(c, X_R9, X_RSP, off_argv);
                x_mov_rm(c, X_R10, X_RSP, off_fn);

                tb_bind(c, gcf_args_done);
                x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, gcf_fn_rc1);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                x_jmp(c, gcf_fn_done);

                tb_bind(c, gcf_fn_rc1);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_rr(c, X_RSI, X_R10);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_obj);
                x_call_c_reg(c, X_RAX);
                x_mov_rm(c, X_R9, X_RSP, off_argv);

                tb_bind(c, gcf_fn_done);
                x_test32_mi(c, X_RSP, off_ism, 1);
                x_jcc(c, X_CC_E, gcf_store_m0);
                x_lea(c, X_RDI, X_R9, -32);
                x_mov_ri32(c, X_RCX, 1);
                tjit_emit_decref_val_loop(c, gcf_th_cold);
                x_jmp(c, gcf_th_done);

                tb_bind(c, gcf_th_cold);
                x_mov_rr(c, X_RSI, X_RDI);
                x_mov_ri32(c, X_RDX, 1);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
                x_call_c_reg(c, X_RAX);
                x_mov_rm(c, X_R9, X_RSP, off_argv);

                tb_bind(c, gcf_th_done);
                x_load_jsval(c, X_RAX, X_RDX, X_RSP, 0);
                x_store_jsval(c, X_R9, -32, X_RAX, X_RDX);
                x_lea(c, X_R13, X_R9, -16);
                x_add64_ri(c, X_RSP, frame_sz);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_ret(c);

                tb_bind(c, gcf_store_m0);
                x_load_jsval(c, X_RAX, X_RDX, X_RSP, 0);
                x_store_jsval(c, X_R9, -16, X_RAX, X_RDX);
                x_mov_rr(c, X_R13, X_R9);
                x_add64_ri(c, X_RSP, frame_sz);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_ret(c);

                tb_bind(c, gcf_exc);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_capture_backtrace_if_needed);
                x_call_c_reg(c, X_RAX);
                x_add64_ri(c, X_RSP, frame_sz);
                x_mov_ri32(c, X_RAX, 1);
                x_ret(c);
            }
#endif
            /* Pure-ASM Zero-Frame Function.prototype.call(thisArg, ...args) Peeling Lane */
            tb_bind(c, cf_h_fncall);
            x_arch_entry(c);
            {
                int32_t fnc_fb = tb_new_label(c), fnc_this_ok = tb_new_label(c);
                int32_t fnc_rc_ok = tb_new_label(c), fnc_under = tb_new_label(c);
                int32_t fnc_ge_bor = tb_new_label(c), fnc_un_fast = tb_new_label(c);
                int32_t fnc_un_bchk = tb_new_label(c), fnc_do_call = tb_new_label(c);
                int32_t fnc_post = tb_new_label(c), fnc_exc = tb_new_label(c);

#ifdef QJS_DEBUGGER
                {
                    int32_t fnc_dok = tb_new_label(c);
                    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
                    x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
                    x_jcc(c, X_CC_E, fnc_dok);
                    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
                    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);
                    x_jcc(c, X_CC_NE, fnc_fb);
                    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
                    x_jcc(c, X_CC_E, fnc_dok);
                    x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
                    x_jcc(c, X_CC_NE, fnc_fb);
                    tb_bind(c, fnc_dok);
                }
#endif
                x_movzx8_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.cproto));
                x_cmp32_ri(c, X_RAX, JS_CFUNC_generic);
                x_jcc(c, X_CC_NE, fnc_fb);
                x_test32_ri(c, X_RDX, 1);
                x_jcc(c, X_CC_E, fnc_fb);
                x_test32_rr(c, X_RSI, X_RSI);
                x_jcc(c, X_CC_E, fnc_fb);
                x_cmp32_mi(c, X_R9, -24, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, fnc_fb);
                x_mov_rm(c, X_R8, X_R9, -32);
                x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
                x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
                x_jcc(c, X_CC_NE, fnc_fb);
                x_mov_rm(c, X_R11, X_R8, offsetof(JSObject, u.func.function_bytecode));
                x_test64_rr(c, X_R11, X_R11);
                x_jcc(c, X_CC_E, fnc_fb);
                x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
                x_jcc(c, X_CC_NE, fnc_fb);
                x_mov_rm(c, X_RDI, X_R11, offsetof(JSFunctionBytecode, tjit_code));
                x_test64_rr(c, X_RDI, X_RDI);
                x_jcc(c, X_CC_E, fnc_fb);
                x_cmp8_mi(c, X_RDI, offsetof(TJitCode, disabled), 0);
                x_jcc(c, X_CC_NE, fnc_fb);
                x_mov32_rm(c, X_RAX, X_RDI, offsetof(TJitCode, flags));
                x_and32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
                x_cmp32_ri(c, X_RAX, TJIT_FLAG_FAST_CALL);
                x_jcc(c, X_CC_NE, fnc_fb);

                x_cmp32_mi(c, X_R9, 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_E, fnc_this_ok);
                x_test32_mi(c, X_RDI, offsetof(TJitCode, flags), TJIT_FLAG_USES_THIS);
                x_jcc(c, X_CC_E, fnc_this_ok);
                x_test8_mi(c, X_R11, (int32_t)tjit_bf_layout()->fb_strict_off,
                           tjit_bf_layout()->fb_strict_mask);
                x_jcc(c, X_CC_E, fnc_fb);
                tb_bind(c, fnc_this_ok);

                x_test32_ri(c, X_RDX, 4);
                x_jcc(c, X_CC_NE, fnc_rc_ok);
                x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, fnc_fb);
                x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                tb_bind(c, fnc_rc_ok);

                x_mov_rr(c, X_R10, X_R8);
                x_mov_rr(c, X_R8, X_RDI);
                x_movdqu_rm(c, 0, X_R9, 0);
                x_mov_mi32(c, X_R9, -32, 0);
                x_mov_mi32(c, X_R9, -24, JS_TAG_UNDEFINED);
                x_movdqu_mr(c, X_R9, -16, 0);
                x_mov_mr(c, X_R9, 0, X_R10);
                x_mov_mi32(c, X_R9, 8, JS_TAG_OBJECT);
                x_add64_ri(c, X_R9, 16);
                x_sub32_ri(c, X_RSI, 1);

                x_mov32_rr(c, X_RAX, X_RDX);
                x_and32_ri(c, X_RAX, 2);
                x_mov32_rr(c, X_RDI, X_RAX);
                x_shl32_ri(c, X_RDI, 2);
                x_or32_rr(c, X_RAX, X_RDI);
                x_and32_ri(c, X_RDX, 8);
                x_shr32_ri(c, X_RDX, 1);
                x_or32_rr(c, X_RDX, X_RAX);
                x_or32_ri(c, X_RDX, 1);

                x_push(c, X_R13);
                x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
                x_cmp32_rr(c, X_RSI, X_RAX);
                x_jcc(c, X_CC_B, fnc_under);
                x_cmp32_ri(c, X_RDX, 1);
                x_jcc(c, X_CC_A, fnc_ge_bor);
                x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, direct_entry));
                x_jmp(c, fnc_do_call);
                tb_bind(c, fnc_ge_bor);
                x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, direct_borrow_entry));
                x_jmp(c, fnc_do_call);

                tb_bind(c, fnc_under);
                x_cmp32_ri(c, X_RDX, 1);
                x_jcc(c, X_CC_BE, fnc_un_fast);
                x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_BORROW_DCS);
                x_jcc(c, X_CC_E, fnc_un_bchk);
                tb_bind(c, fnc_un_fast);
                x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, fast_call_entry));
                x_jmp(c, fnc_do_call);

                tb_bind(c, fnc_un_bchk);
                x_call_lbl(c, dcs_bchk_lbl);
                x_jmp(c, fnc_post);

                tb_bind(c, fnc_do_call);
                x_call_reg(c, X_RAX);

                tb_bind(c, fnc_post);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, fnc_exc);
                x_add64_ri(c, X_RSP, 8);
                x_movdqu_rm(c, 0, X_R13, -16);
                x_movdqu_mr(c, X_R13, -32, 0);
                x_sub64_ri(c, X_R13, 16);
                x_ret(c);

                tb_bind(c, fnc_exc);
                x_pop(c, X_R13);
                x_ret(c);

                tb_bind(c, fnc_fb);
                x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
            }
            tb_bind(c, cf_h_reentrant_c);
            x_arch_entry(c);
            tjit_emit_materialize_borrowed_asm(c, X_R9);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);

            tb_bind(c, cf_h_direct_c);
            x_arch_entry(c);
            x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
            x_push(c, X_RSI);
            x_push(c, X_RDX);
            x_push(c, X_RCX);
            x_push(c, X_R9);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov32_rr(c, X_RCX, X_RDX);
            x_mov32_rr(c, X_RDX, X_RSI);
            x_mov_rr(c, X_RSI, X_R9);
            x_sub64_ri(c, X_RSP, 8);
            x_call_c_reg(c, X_R8);
            x_add64_ri(c, X_RSP, 8);
            x_pop(c, X_R9);
            x_pop(c, X_RCX);
            x_pop(c, X_RDX);
            x_pop(c, X_RSI);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_S, slow_lbl);
            x_jcc(c, X_CC_G, af_exc);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, af_m0);
            x_lea(c, X_R13, X_R9, -16);
            x_ret(c);
            tb_bind(c, af_m0);
            x_mov_rr(c, X_R13, X_R9);
            x_ret(c);
            tb_bind(c, af_exc);
            x_mov_ri32(c, X_RAX, 1);
            x_ret(c);

            tb_bind(c, cf_h_bound);
            tjit_emit_materialize_borrowed_asm(c, X_R9);
            x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_asm_bound_call);
            x_jmp(c, cf_h_direct_c);

            tb_bind(c, cf_h_gen_fn);
            tjit_emit_materialize_borrowed_asm(c, X_R9);
            x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_asm_gen_fn_call);
            x_jmp(c, cf_h_direct_c);
        }
    }

    /* Slow fallback: materialize any borrowed slots in pure ASM, then delegate to tjit_slow_call(st, argc, is_method) */
    tb_bind(c, slow_lbl);
    x_arch_entry(c);
    {
        int32_t sl_nb = tb_new_label(c);
        x_cmp32_ri(c, X_RDX, 1);
        x_jcc(c, X_CC_BE, sl_nb);
        x_mov32_rr(c, X_RAX, X_RSI);
        x_shl64_ri(c, X_RAX, 4);
        x_mov_rr(c, X_RDI, X_R13);
        x_sub64_rr(c, X_RDI, X_RAX);
        tjit_emit_materialize_borrowed_asm(c, X_RDI);
        tb_bind(c, sl_nb);
    }
    x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
    x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RCX);
    x_mov_rr(c, X_RDI, X_RBX);
    x_sub64_ri(c, X_RSP, 8); /* align RSP to 16B before C call */
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_slow_call);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, sp));
    x_ret(c);

    tb_bind(c, non_bc_cic);
    {
        int32_t nbc_go = tb_new_label(c), nbc_mark = tb_new_label(c);
        int32_t nbc_reset = tb_new_label(c), nbc_add = tb_new_label(c);
        int32_t nbc_h0 = tb_new_label(c), nbc_h1 = tb_new_label(c);
        int32_t nbc_h2 = tb_new_label(c), nbc_h3 = tb_new_label(c);
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, nbc_go);
        x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
        x_jcc(c, X_CC_NE, nbc_mark);
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
        x_test64_rr(c, X_R11, X_R11);
        x_jcc(c, X_CC_E, nbc_mark);
        x_test32_ri(c, X_R11, 1);
        x_jcc(c, X_CC_NE, nbc_mark);
        x_or64_ri(c, X_R11, 1);

        x_cmp8_mi(c, X_R8, offsetof(TJitCallICSite, megamorphic), 0);
        x_jcc(c, X_CC_NE, nbc_go);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
        x_mov_rm(c, X_RAX, X_RAX, 0);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, epoch), X_RAX);
        x_jcc(c, X_CC_NE, nbc_reset);

        x_movzx8_rm(c, X_RDI, X_R8, offsetof(TJitCallICSite, count));
        x_test32_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, nbc_add);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 0, X_R11);
        x_jcc(c, X_CC_E, nbc_h0);
        x_cmp32_ri(c, X_RDI, 1);
        x_jcc(c, X_CC_E, nbc_add);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 8, X_R11);
        x_jcc(c, X_CC_E, nbc_h1);
        x_cmp32_ri(c, X_RDI, 2);
        x_jcc(c, X_CC_E, nbc_add);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 16, X_R11);
        x_jcc(c, X_CC_E, nbc_h2);
        x_cmp32_ri(c, X_RDI, 3);
        x_jcc(c, X_CC_E, nbc_add);
        x_cmp64_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 24, X_R11);
        x_jcc(c, X_CC_E, nbc_h3);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, megamorphic), 1);
        x_jmp(c, nbc_go);

        X64_EMIT_CIC_HIT(nbc_h0, 0, nbc_go);
        X64_EMIT_CIC_HIT(nbc_h1, 4, nbc_go);
        X64_EMIT_CIC_HIT(nbc_h2, 8, nbc_go);
        X64_EMIT_CIC_HIT(nbc_h3, 12, nbc_go);
#undef X64_EMIT_CIC_HIT

        tb_bind(c, nbc_reset);
        x_mov_mr(c, X_R8, offsetof(TJitCallICSite, epoch), X_RAX);
        x_mov_mr(c, X_R8, offsetof(TJitCallICSite, targets) + 0, X_R11);
        x_mov32_mi32(c, X_R8, offsetof(TJitCallICSite, hits) + 0, 1);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, count), 1);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, megamorphic), 0);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, non_bc_seen), 0);
        x_jmp(c, nbc_go);

        tb_bind(c, nbc_add);
        x_lea(c, X_RAX, X_RDI, 1);
        x_mov8_mr(c, X_R8, offsetof(TJitCallICSite, count), X_RAX);
        x_mov_rr(c, X_RAX, X_RDI);
        x_shl64_ri(c, X_RAX, 3);
        x_add64_rr(c, X_RAX, X_R8);
        x_mov_mr(c, X_RAX, offsetof(TJitCallICSite, targets), X_R11);
        x_shl64_ri(c, X_RDI, 2);
        x_add64_rr(c, X_RDI, X_R8);
        x_mov32_mi32(c, X_RDI, offsetof(TJitCallICSite, hits), 1);
        x_jmp(c, nbc_go);

        tb_bind(c, nbc_mark);
        x_mov8_mi(c, X_R8, offsetof(TJitCallICSite, non_bc_seen), 1);
        tb_bind(c, nbc_go);
        x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
        x_jmp(c, try_cfunc_lbl);
    }

    tb_bind(c, dcs_t2_cd_tramp_lbl);
    {
        int32_t dtr_go = tb_new_label(c), dtr_lane = tb_new_label(c), upg_bok = tb_new_label(c);
        x_arch_entry(c);
#ifdef QJS_DEBUGGER
        {
            int32_t dtr_dok = tb_new_label(c);
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
            x_jcc(c, X_CC_E, dtr_dok);
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
            x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
            x_jcc(c, X_CC_E, dtr_dok);
            x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
            x_jcc(c, X_CC_NE, slow_lbl);
            tb_bind(c, dtr_dok);
        }
#endif
        x_cmp32_mi(c, X_R8, offsetof(TJitCode, tier2_countdown), 0);
        x_jcc(c, X_CC_E, dtr_go);
        x_sub32_mi(c, X_R8, offsetof(TJitCode, tier2_countdown), 1);
        x_jcc(c, X_CC_E, do_t2_upgrade);
        tb_bind(c, dtr_go);
        x_cmp8_mi(c, X_R8, offsetof(TJitCode, disabled), 0);
        x_jcc(c, X_CC_NE, slow_lbl);
        x_mov32_rm(c, X_RAX, X_R8, offsetof(TJitCode, folded_entry_off));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, dtr_lane);
        x_mov_rm(c, X_RDI, X_R8, offsetof(TJitCode, entry));
        x_add64_rr(c, X_RAX, X_RDI);
        x_jmp_reg(c, X_RAX);
        tb_bind(c, dtr_lane);
        {
            int32_t dtr_dcs = tb_new_label(c);
            x_movzx8_rm(c, X_RAX, X_R8, offsetof(TJitCode, folded_bkt));
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, dtr_dcs);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)&jrt->folded_prologues[0]);
            x_mov_rm_idx(c, X_RAX, X_RDI, X_RAX, 3, -8);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, dtr_dcs);
            x_jmp_reg(c, X_RAX);
            tb_bind(c, dtr_dcs);
        }
        x_movzx8_rm(c, X_RAX, X_R8, offsetof(TJitCode, dcs_lane_idx));
        x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)&jrt->dcs_lanes[0]);
        x_mov_rm_idx(c, X_RAX, X_RDI, X_RAX, 3, 0);
        x_jmp_reg(c, X_RAX);

        tb_bind(c, do_t2_upgrade);
        /* Entry RSP is 16k - 8; sub rsp, 56 -> 16k - 64 (16B aligned!). Preserve RSI,RDX,RCX,R9,R10,R11! */
        x_sub64_ri(c, X_RSP, 56);
        x_mov_mr(c, X_RSP, 0, X_RSI);
        x_mov_mr(c, X_RSP, 8, X_RDX);
        x_mov_mr(c, X_RSP, 16, X_RCX);
        x_mov_mr(c, X_RSP, 24, X_R9);
        x_mov_mr(c, X_RSP, 32, X_R10);
        x_mov_mr(c, X_RSP, 40, X_R11);
        x_mov_rr(c, X_RDI, X_R10);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
        x_call_c_reg(c, X_RAX);
        x_mov_rr(c, X_R8, X_RAX);
        x_mov_rm(c, X_RSI, X_RSP, 0);
        x_mov_rm(c, X_RDX, X_RSP, 8);
        x_mov_rm(c, X_RCX, X_RSP, 16);
        x_mov_rm(c, X_R9, X_RSP, 24);
        x_mov_rm(c, X_R10, X_RSP, 32);
        x_mov_rm(c, X_R11, X_RSP, 40);
        x_add64_ri(c, X_RSP, 56);
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, slow_lbl);
        x_cmp32_ri(c, X_RDX, 1);
        x_jcc(c, X_CC_BE, upg_bok);
        x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_BORROW_DCS);
        x_jcc(c, X_CC_NE, upg_bok);
        tjit_emit_materialize_borrowed_asm(c, X_R9);
        tb_bind(c, upg_bok);
        x_jmp(c, dtr_go);
    }

#ifdef QJS_DEBUGGER
    tb_bind(c, dcs_dbg_chk);
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
    x_jcc(c, X_CC_E, dcs_dbg_ok1);
    x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_jmp(c, dcs_dbg_ok1);

    tb_bind(c, dcs_dbg_chk2);
    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
    x_jcc(c, X_CC_E, dcs_dbg_ok2);
    x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
    x_jcc(c, X_CC_NE, slow_lbl);
    x_jmp(c, dcs_dbg_ok2);
#endif

    /* Out-of-line C1a Materializer Trampoline when !TJIT_FLAG_BORROW_DCS (zero C calls, zero stack spills!) */
    tb_bind(c, dcs_bchk_lbl);
    x_arch_entry(c);
    tjit_emit_materialize_borrowed_asm(c, X_R9);
    {
        int32_t bm_use_de = tb_new_label(c);
        x_cmp32_mi(c, X_R8, offsetof(TJitCode, folded_entry_off), 0);
        x_jcc(c, X_CC_NE, bm_use_de);
        x_cmp8_mi(c, X_R8, offsetof(TJitCode, folded_bkt), 0);
        x_jcc(c, X_CC_NE, bm_use_de);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_AE, bm_use_de);
        x_jmp(c, dcs_go_lbl);
        tb_bind(c, bm_use_de);
        x_jmp_rm(c, X_R8, offsetof(TJitCode, direct_entry));
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "direct_call_stub_unified");
    if (rx) {
        jrt->direct_call_stub = rx;
        jrt->direct_call_t2_stub = rx + buf.labels[t2_entry_lbl];
        jrt->direct_call_borrow_stub = rx;
        jrt->direct_call_borrow_t2_stub = rx + buf.labels[t2_entry_lbl];
        jrt->dcs_lanes[0] = rx + buf.labels[lane_tiny_nothis];
        jrt->dcs_lanes[1] = rx + buf.labels[lane_tiny_this];
        jrt->dcs_lanes[2] = rx + buf.labels[lane_compact];
        jrt->dcs_lanes[3] = rx + buf.labels[lane_thin_full];
        jrt->dcs_lanes[4] = rx + buf.labels[lane_fclosure];
        jrt->dcs_lanes[5] = rx + buf.labels[slow_lbl];
        jrt->dcs_lanes[6] = rx + buf.labels[lane_tiny_nr_nothis];
        jrt->dcs_lanes[7] = rx + buf.labels[lane_tiny_nr_this];
        jrt->dcs_t2_cd_tramp = rx + buf.labels[dcs_t2_cd_tramp_lbl];
        jrt->dcs_bmat_tramp = rx + buf.labels[dcs_bchk_lbl];
        jrt->dcs_cfunc_fast_entry = rx + buf.labels[cf_is_cfunc];
#ifndef _WIN32
        jrt->dcs_cf_generic_c = rx + buf.labels[cf_h_generic_c];
#endif
        tjit_populate_dcs_cfunc_tab(
            jrt, rx + buf.labels[cf_h_direct_c], rx + buf.labels[cf_h_reentrant_c],
            rx + buf.labels[cf_h_pop], rx + buf.labels[cf_h_push], rx + buf.labels[cf_h_imul],
            rx + buf.labels[cf_h_clz32], rx + buf.labels[cf_h_minmax],
            rx + buf.labels[cf_h_is_array], rx + buf.labels[cf_h_pow2],
            rx + buf.labels[cf_h_math_i32], rx + buf.labels[cf_h_math_abs],
            rx + buf.labels[cf_h_math_sqrt], rx + buf.labels[cf_h_charcodeat],
            rx + buf.labels[cf_h_fromcharcode], rx + buf.labels[cf_h_num_pred],
            rx + buf.labels[cf_h_charat], rx + buf.labels[cf_h_fncall]);
        for (TJitCode *it = jrt->code_list; it; it = it->next_code)
            tjit_sync_code_call_entries(jrt, it);
    }
    tb_free(&buf);
    return rx;
}

/* AM1b: Shared Zero-C-Frame Pure-ASM Map/Set OP_for_of_next Stub (SysV64)
 * C ABI compatible signature: (RDI = ctx, RSI = sp_iter, RDX = sp_out) -> EAX = 0 (yielded),
 * tail-jumps with zero stack pushes to tjit_for_of_next_map_set_direct on done/tombstone/entries. */
static __maybe_unused __attribute__((hot)) int
tjit_for_of_next_map_set_direct(JSContext *ctx, JSValue *sp_iter, JSValue *sp_out);
static __maybe_unused uint8_t *tjit_ensure_direct_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (!jrt->direct_call_stub)
        (void)tjit_build_direct_call_stub_unified(jrt);
    return jrt->direct_call_stub;
}

static __maybe_unused uint8_t *tjit_ensure_direct_call_t2_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (!jrt->direct_call_t2_stub)
        (void)tjit_build_direct_call_stub_unified(jrt);
    return jrt->direct_call_t2_stub;
}

/* Pre-decoded Direct Light-Call Lanes for Tier-2 PolyCallIC (eliminates shared indirect branch
 * +0x13b BTB thrashing, func_obj->cb->jc 4-load pointer chasing, arity check on tiny lanes,
 * and var_buf init/decref loops on var_count==0 & NO_REF_LOCALS callees).
 * Entry ABI (all 9 lanes):
 *   RBX = caller st, R12 = ctx, R13 = caller sp, R9 = call_argv, R10 = func_obj,
 *   R11 = cb, R8 = jc, ESI = argc, EDX = call_mode, RCX = caller_pc.
 *   Lanes 0..5 also have ESI >= cb->arg_count proven at compile time! */
static __maybe_unused uint8_t *tjit_ensure_light_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->light_call_stub)
        return jrt->light_call_stub;
    if (!tjit_ensure_direct_call_stub(jrt))
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t lc_lanes[9];
    for (int i = 0; i < 9; i++)
        lc_lanes[i] = tb_new_label(c);
    int32_t lc_slow = tb_new_label(c);
    int32_t lc_tl_vd = -1, lc_tl_exc = -1;

#ifdef QJS_DEBUGGER
#define LC_EMIT_DBG_GUARD(c)                                                                       \
    do {                                                                                           \
        int32_t _dok = tb_new_label(c);                                                            \
        x_mov_rm((c), X_RAX, X_R12, offsetof(JSContext, rt));                                      \
        x_cmp64_mi32((c), X_RAX, offsetof(JSRuntime, debugger), 0);                                \
        x_jcc((c), X_CC_E, _dok);                                                                  \
        x_mov_rm((c), X_RAX, X_RAX, offsetof(JSRuntime, debugger));                                \
        x_cmp64_mi32((c), X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);                         \
        x_jcc((c), X_CC_NE, lc_slow);                                                              \
        x_cmp64_mi32((c), X_RAX, offsetof(QJSDebugHostHead, active_session), 0);                   \
        x_jcc((c), X_CC_E, _dok);                                                                  \
        x_cmp8_mi((c), X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);                \
        x_jcc((c), X_CC_NE, lc_slow);                                                              \
        tb_bind((c), _dok);                                                                        \
    } while (0)
#else
#define LC_EMIT_DBG_GUARD(c) ((void)0)
#endif

    /* ---- Lanes 4 & 5: Ref-Locals Tiny (var_count == 1..4, ESI >= arg_count, 552B) ---- */
    {
        int32_t l45_common = tb_new_label(c), l45_vd = tb_new_label(c);
        x_align_code_nop(c, 15u);
        tb_bind(c, lc_lanes[4]);
        x_arch_entry(c);
        LC_EMIT_DBG_GUARD(c);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, lc_slow);
        x_sub64_ri(c, X_RSP, 552);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        x_jmp(c, l45_common);

        x_align_code_nop(c, 15u);
        tb_bind(c, lc_lanes[5]);
        x_arch_entry(c);
        LC_EMIT_DBG_GUARD(c);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, lc_slow);
        x_sub64_ri(c, X_RSP, 552);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        {
            int32_t th_u = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, th_u);
            x_load_jsval(c, X_RCX, X_RDI, X_R9, -32);
            x_store_jsval(c, X_RSP, 352 + offsetof(TJitState, this_obj), X_RCX, X_RDI);
            x_jmp(c, l45_common);
            tb_bind(c, th_u);
            x_movdqu_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, this_obj), 0);
        }

        tb_bind(c, l45_common);
        x_lea(c, X_RDX, X_RSP, 128);
        x_mov_mr(c, X_RSP, 352 + offsetof(TJitState, var_buf), X_RDX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_mov32_mr(c, X_RSP, 524, X_RCX);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, l45_vd);
        for (int k = 0; k < 4; k++) {
            x_movdqu_mr(c, X_RSP, 128 + k * 16, 0);
            if (k < 3) {
                x_cmp32_ri(c, X_RCX, k + 1);
                x_jcc(c, X_CC_E, l45_vd);
            }
        }
        tb_bind(c, l45_vd);
        tjit_emit_thin_state_fields(c, 352, 1);
        x_lea(c, X_RDI, X_RSP, 352);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);
        tjit_emit_dcs_thin_epilogue(c, jrt, 552, 128, 352, 0, &lc_tl_vd, &lc_tl_exc);
    }

    /* ---- Lanes 0 & 1: Zero-Local Tiny (var_count == 0, NO_REF_LOCALS, ESI >= arg_count, 552B) ---- */
    {
        int32_t l01_common = tb_new_label(c);
        x_align_code_nop(c, 15u);
        tb_bind(c, lc_lanes[0]);
        x_arch_entry(c);
        LC_EMIT_DBG_GUARD(c);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, lc_slow);
        x_sub64_ri(c, X_RSP, 552);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov32_mi32(c, X_RSP, 524, 0);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        x_jmp(c, l01_common);

        x_align_code_nop(c, 15u);
        tb_bind(c, lc_lanes[1]);
        x_arch_entry(c);
        LC_EMIT_DBG_GUARD(c);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, lc_slow);
        x_sub64_ri(c, X_RSP, 552);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov32_mi32(c, X_RSP, 524, 0);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        {
            int32_t th_u = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, th_u);
            x_load_jsval(c, X_RCX, X_RDI, X_R9, -32);
            x_store_jsval(c, X_RSP, 352 + offsetof(TJitState, this_obj), X_RCX, X_RDI);
            x_jmp(c, l01_common);
            tb_bind(c, th_u);
            x_mov_mi32(c, X_RSP, 352 + (int32_t)offsetof(TJitState, this_obj), 0);
            x_mov_mi32(c, X_RSP, 352 + (int32_t)offsetof(TJitState, this_obj) + 8,
                       JS_TAG_UNDEFINED);
        }

        tb_bind(c, l01_common);
        x_lea(c, X_RDX, X_RSP, 128);
        x_mov_mr(c, X_RSP, 352 + offsetof(TJitState, var_buf), X_RDX);
        x_mov_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, ctx), X_R12);
        x_mov_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, b), X_R11);
        x_mov_mi32(c, X_RSP, 352 + (int32_t)offsetof(TJitState, sf), 0);
        x_mov_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, arg_buf), X_R9);
        x_mov_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, sp), X_RSP);
        x_mov_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, stack_buf), X_RSP);
        x_mov_rm(c, X_RCX, X_R10, offsetof(JSObject, u.func.var_refs));
        x_mov_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, var_refs), X_RCX);
        x_mov_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, func_obj), X_R10);
        x_mov_mi32(c, X_RSP, 352 + (int32_t)offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
        x_mov_mi32(c, X_RSP, 352 + (int32_t)offsetof(TJitState, new_target), 0);
        x_mov_mi32(c, X_RSP, 352 + (int32_t)offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
        x_mov_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, argv), X_R9);
        x_mov32_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, argc), X_RSI);

        x_lea(c, X_RDI, X_RSP, 352);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);
        x_cmp32_mi(c, X_RSP, 352 + offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jcc(c, X_CC_NE, lc_tl_exc);
        tjit_emit_unlink_lazy_sf(c, 352);
        x_jmp(c, lc_tl_vd);
    }

    /* ---- Lanes 2 & 3: NO_REF_LOCALS Tiny (var_count == 1..4, ESI >= arg_count, 552B) ---- */
    {
        int32_t l23_common = tb_new_label(c), l23_vd = tb_new_label(c);
        x_align_code_nop(c, 15u);
        tb_bind(c, lc_lanes[2]);
        x_arch_entry(c);
        LC_EMIT_DBG_GUARD(c);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, lc_slow);
        x_sub64_ri(c, X_RSP, 552);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov32_mi32(c, X_RSP, 524, 0);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        x_jmp(c, l23_common);

        x_align_code_nop(c, 15u);
        tb_bind(c, lc_lanes[3]);
        x_arch_entry(c);
        LC_EMIT_DBG_GUARD(c);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -1536 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, lc_slow);
        x_sub64_ri(c, X_RSP, 552);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 512, X_RSI);
        x_mov32_mr(c, X_RSP, 520, X_RDX);
        x_mov32_mi32(c, X_RSP, 524, 0);
        x_mov_mr(c, X_RSP, 528, X_R9);
        x_mov_mr(c, X_RSP, 536, X_RBX);
        x_mov_mr(c, X_RSP, 544, X_RCX);
        {
            int32_t th_u = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, th_u);
            x_load_jsval(c, X_RCX, X_RDI, X_R9, -32);
            x_store_jsval(c, X_RSP, 352 + offsetof(TJitState, this_obj), X_RCX, X_RDI);
            x_jmp(c, l23_common);
            tb_bind(c, th_u);
            x_movdqu_mr(c, X_RSP, 352 + (int32_t)offsetof(TJitState, this_obj), 0);
        }

        tb_bind(c, l23_common);
        x_lea(c, X_RDX, X_RSP, 128);
        x_mov_mr(c, X_RSP, 352 + offsetof(TJitState, var_buf), X_RDX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        for (int k = 0; k < 4; k++) {
            x_movdqu_mr(c, X_RSP, 128 + k * 16, 0);
            if (k < 3) {
                x_cmp32_ri(c, X_RCX, k + 1);
                x_jcc(c, X_CC_E, l23_vd);
            }
        }
        tb_bind(c, l23_vd);
        tjit_emit_thin_state_fields(c, 352, 1);
        x_lea(c, X_RDI, X_RSP, 352);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);
        x_cmp32_mi(c, X_RSP, 352 + offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jcc(c, X_CC_NE, lc_tl_exc);
        tjit_emit_unlink_lazy_sf(c, 352);
        x_jmp(c, lc_tl_vd);
    }

    /* ---- Lane 6: Dedicated Arity-Prechecked Thin-Compact (936B, ESI >= arg_count) ---- */
    {
        int32_t lc6_vdone = tb_new_label(c);
        x_align_code_nop(c, 15u);
        tb_bind(c, lc_lanes[6]);
        x_arch_entry(c);
        LC_EMIT_DBG_GUARD(c);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -2048 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, lc_slow);
        x_sub64_ri(c, X_RSP, 936);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 896, X_RSI);
        x_mov32_mr(c, X_RSP, 904, X_RDX);
        x_mov32_mi32(c, X_RSP, 908, 0);
        x_mov_mr(c, X_RSP, 912, X_R9);
        x_mov_mr(c, X_RSP, 920, X_RBX);
        x_mov_mr(c, X_RSP, 928, X_RCX);
        {
            int32_t cp_th_u = tb_new_label(c), cp_th_ok = tb_new_label(c);
            x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_USES_THIS);
            x_jcc(c, X_CC_E, cp_th_ok);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, cp_th_u);
            x_load_jsval(c, X_RCX, X_RDI, X_R9, -32);
            x_store_jsval(c, X_RSP, 736 + offsetof(TJitState, this_obj), X_RCX, X_RDI);
            x_jmp(c, cp_th_ok);
            tb_bind(c, cp_th_u);
            x_movdqu_mr(c, X_RSP, 736 + (int32_t)offsetof(TJitState, this_obj), 0);
            tb_bind(c, cp_th_ok);
        }
        x_lea(c, X_RDX, X_RSP, 320);
        x_mov_mr(c, X_RSP, 736 + offsetof(TJitState, var_buf), X_RDX);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, lc6_vdone);
        {
            int32_t cp_nr_skip = tb_new_label(c);
            x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
            x_jcc(c, X_CC_NE, cp_nr_skip);
            x_mov32_mr(c, X_RSP, 908, X_RCX);
            tb_bind(c, cp_nr_skip);
        }
        tjit_emit_var_init_movdqu2(c, X_RDX, X_RCX);
        tb_bind(c, lc6_vdone);
        tjit_emit_thin_state_fields(c, 736, 1);
        x_lea(c, X_RDI, X_RSP, 736);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);
        tjit_emit_dcs_thin_epilogue(c, jrt, 936, 320, 736, 0, NULL, NULL);
    }

    /* ---- Lane 7: Dedicated Arity-Prechecked Thin-Full (1896B, ESI >= arg_count) ---- */
    {
        int32_t lc7_vdone = tb_new_label(c);
        x_align_code_nop(c, 15u);
        tb_bind(c, lc_lanes[7]);
        x_arch_entry(c);
        LC_EMIT_DBG_GUARD(c);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -4608 * TJIT_STACK_MARGIN_SCALE);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, lc_slow);
        x_sub64_ri(c, X_RSP, 1896);
        tjit_emit_load_undef_xmm0(c);
        x_mov32_mr(c, X_RSP, 1856, X_RSI);
        x_mov32_mr(c, X_RSP, 1864, X_RDX);
        x_mov32_mi32(c, X_RSP, 1868, 0);
        x_mov_mr(c, X_RSP, 1872, X_R9);
        x_mov_mr(c, X_RSP, 1880, X_RBX);
        x_mov_mr(c, X_RSP, 1888, X_RCX);
        {
            int32_t th_u = tb_new_label(c), th_dn = tb_new_label(c);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, th_u);
            x_load_jsval(c, X_RAX, X_RCX, X_R9, -32);
            x_store_jsval(c, X_RSP, 1696 + offsetof(TJitState, this_obj), X_RAX, X_RCX);
            x_jmp(c, th_dn);
            tb_bind(c, th_u);
            x_movdqu_mr(c, X_RSP, 1696 + (int32_t)offsetof(TJitState, this_obj), 0);
            tb_bind(c, th_dn);
        }
        x_lea(c, X_RDI, X_RSP, 512);
        x_mov_mr(c, X_RSP, 1696 + offsetof(TJitState, var_buf), X_RDI);
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, lc7_vdone);
        {
            int32_t tf_nr_skip = tb_new_label(c);
            x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
            x_jcc(c, X_CC_NE, tf_nr_skip);
            x_mov32_mr(c, X_RSP, 1868, X_RCX);
            tb_bind(c, tf_nr_skip);
        }
        tjit_emit_var_init_movdqu2(c, X_RDI, X_RCX);
        tb_bind(c, lc7_vdone);
        tjit_emit_thin_state_fields(c, 1696, 1);
        x_lea(c, X_RDI, X_RSP, 1696);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, entry));
        x_call_reg(c, X_RAX);
        tjit_emit_dcs_thin_epilogue(c, jrt, 1896, 512, 1696, 0, NULL, NULL);
    }

    /* ---- Lane 8: Eager-JSStackFrame FClosure (define_class) ---- */
    x_align_code_nop(c, 15u);
    tb_bind(c, lc_lanes[8]);
    x_arch_entry(c);
    LC_EMIT_DBG_GUARD(c);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->dcs_lanes[4]);
    x_jmp_reg(c, X_RAX);
#undef LC_EMIT_DBG_GUARD

    tb_bind(c, lc_slow);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    x_jmp_reg(c, X_RAX);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "light_call_stub");
    if (rx) {
        jrt->light_call_stub = rx;
        for (int i = 0; i < 8; i++)
            jrt->light_call_lanes[i] = rx + buf.labels[lc_lanes[i]];
#ifdef QJS_DEBUGGER
        jrt->light_call_lanes[8] = rx + buf.labels[lc_lanes[8]];
#else
        jrt->light_call_lanes[8] = jrt->dcs_lanes[4];
#endif
        for (TJitCode *it = jrt->code_list; it; it = it->next_code)
            tjit_sync_code_call_entries(jrt, it);
    }
    tb_free(&buf);
    return rx;
}

/* Q1: Zero-C Pure-ASM 2-Way Polymorphic Dynamic Call Site Populator & Direct Tail-Dispatcher (`jrt->dyn_call_stub`).
 * Entry ABI: RBX = caller st, R12 = ctx, R13 = caller sp, ESI = argc, EDX = call_mode,
 *            RCX = caller pc, R8 = TJitT2DynCallSite *ds. */
static __maybe_unused uint8_t *tjit_ensure_dyn_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->dyn_call_stub)
        return jrt->dyn_call_stub;
    if (!tjit_ensure_direct_call_t2_stub(jrt) || !tjit_ensure_light_call_stub(jrt))
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t ds_try_cf = tb_new_label(c);
    int32_t ds_skip = tb_new_label(c);
    int32_t ds_slow = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rr(c, X_RAX, X_RSI);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rr(c, X_R9, X_R13);
    x_sub64_rr(c, X_R9, X_RAX);
    x_cmp32_mi(c, X_R9, -8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, ds_skip);
    x_mov_rm(c, X_R10, X_R9, -16);
#ifdef QJS_DEBUGGER
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
    x_jcc(c, X_CC_NE, ds_skip);
#endif
    x_movzx16_rm(c, X_RAX, X_R10, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_BYTECODE_FUNCTION);
    x_jcc(c, X_CC_NE, ds_try_cf);

    /* 1) JS_CLASS_BYTECODE_FUNCTION: resolve lane_entry, MRU-update 2-way ds, tail-jump directly! */
    {
        int32_t js_no_bmat = tb_new_label(c), js_use_de = tb_new_label(c);
        int32_t js_got_lane = tb_new_label(c), js_same_w0 = tb_new_label(c);
        x_mov_rr(c, X_RDI, X_R8);
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.func.function_bytecode));
        x_test64_rr(c, X_R11, X_R11);
        x_jcc(c, X_CC_E, ds_slow);
        x_cmp64_mr(c, X_R11, offsetof(JSFunctionBytecode, realm), X_R12);
        x_jcc(c, X_CC_NE, ds_slow);
        x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, ds_slow);
        x_cmp8_mi(c, X_R8, offsetof(TJitCode, disabled), 0);
        x_jcc(c, X_CC_NE, ds_slow);

        x_test32_ri(c, X_RDX, 14);
        x_jcc(c, X_CC_E, js_no_bmat);
        x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_BORROW_DCS);
        x_jcc(c, X_CC_NE, js_no_bmat);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->dcs_bmat_tramp);
        x_jmp(c, js_got_lane);

        tb_bind(c, js_no_bmat);
        x_cmp32_mi(c, X_R8, offsetof(TJitCode, folded_entry_off), 0);
        x_jcc(c, X_CC_NE, js_use_de);
        x_cmp8_mi(c, X_R8, offsetof(TJitCode, folded_bkt), 0);
        x_jcc(c, X_CC_NE, js_use_de);
        x_movzx16_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RAX);
        x_jcc(c, X_CC_AE, js_use_de);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, fast_call_entry));
        x_jmp(c, js_got_lane);

        tb_bind(c, js_use_de);
        x_mov_rm(c, X_RAX, X_R8, offsetof(TJitCode, direct_entry));

        tb_bind(c, js_got_lane);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, ds_slow);
        x_cmp64_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, target_cb), X_R11);
        x_jcc(c, X_CC_E, js_same_w0);
        x_movdqu_rm(c, 0, X_RDI, 0);
        x_movdqu_mr(c, X_RDI, 32, 0);
        x_movdqu_rm(c, 0, X_RDI, 16);
        x_movdqu_mr(c, X_RDI, 48, 0);
        tb_bind(c, js_same_w0);
        x_mov_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, lane_entry), X_RAX);
        x_mov_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, target_cb), X_R11);
        x_mov_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, target_jc), X_R8);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
        x_mov_rm(c, X_RAX, X_RAX, 0);
        x_mov_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, epoch), X_RAX);
        x_mov_rm(c, X_RAX, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, lane_entry));
        x_jmp_reg(c, X_RAX);
    }

    /* 2) JS_CLASS_C_FUNCTION: probe dcs_cfunc_tab + generic cproto fallback, MRU-update 2-way ds, tail-jump! */
    tb_bind(c, ds_try_cf);
    x_cmp32_ri(c, X_RAX, JS_CLASS_C_FUNCTION);
    x_jcc(c, X_CC_NE, ds_skip);
    {
        int32_t cf_rc_ok = tb_new_label(c), cf_prb = tb_new_label(c);
        int32_t cf_hit = tb_new_label(c), cf_miss = tb_new_label(c), cf_gen = tb_new_label(c);
        int32_t cf_store = tb_new_label(c), cf_same_w0 = tb_new_label(c), cf_ep2 = tb_new_label(c),
                cf_go = tb_new_label(c);
        x_mov_rr(c, X_RDI, X_R8);
        x_cmp64_mr(c, X_R10, offsetof(JSObject, u.cfunc.realm), X_R12);
        x_jcc(c, X_CC_NE, ds_slow);
        x_test32_ri(c, X_RDX, 4);
        x_jcc(c, X_CC_NE, cf_rc_ok);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, ds_slow);
        tb_bind(c, cf_rc_ok);
        x_mov_rm(c, X_R11, X_R10, offsetof(JSObject, u.cfunc.c_function));
        x_test64_rr(c, X_R11, X_R11);
        x_jcc(c, X_CC_E, ds_slow);
        x_test32_ri(c, X_R11, 1);
        x_jcc(c, X_CC_NE, ds_slow);

        x_mov_rr(c, X_RAX, X_R11);
        x_shr64_ri(c, X_RAX, 4);
        x_mov_rr(c, X_R8, X_R11);
        x_shr64_ri(c, X_R8, 12);
        x_xor32_rr(c, X_RAX, X_R8);
        x_and32_ri(c, X_RAX, TJIT_DCS_CFUNC_TAB_MASK);
        x_shl32_ri(c, X_RAX, 5);
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)&jrt->dcs_cfunc_tab[0]);

        x_push(c, X_RCX);
        tb_bind(c, cf_prb);
        x_mov_rm_idx(c, X_RCX, X_R8, X_RAX, 0, 0);
        x_cmp64_rr(c, X_RCX, X_R11);
        x_jcc(c, X_CC_E, cf_hit);
        x_test64_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, cf_miss);
        x_add32_ri(c, X_RAX, 32);
        x_and32_ri(c, X_RAX, TJIT_DCS_CFUNC_TAB_MASK * 32);
        x_jmp(c, cf_prb);

        tb_bind(c, cf_hit);
        x_pop(c, X_RCX);
        x_add64_rr(c, X_R8, X_RAX);
        x_mov_rm(c, X_RAX, X_R8, 8);
        x_mov_rm(c, X_R8, X_R8, 16);
        x_jmp(c, cf_store);

        tb_bind(c, cf_miss);
        x_pop(c, X_RCX);
        x_movzx8_rm(c, X_RAX, X_R10, offsetof(JSObject, u.cfunc.cproto));
        x_cmp32_ri(c, X_RAX, JS_CFUNC_generic);
#ifndef _WIN32
        if (jrt->dcs_cf_generic_c) {
            int32_t cf_not_gen_ds = tb_new_label(c);
            x_jcc(c, X_CC_NE, cf_not_gen_ds);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->dcs_cf_generic_c);
            x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
            x_jmp(c, cf_store);
            tb_bind(c, cf_not_gen_ds);
        } else
#endif
            x_jcc(c, X_CC_E, cf_gen);
        x_cmp32_ri(c, X_RAX, JS_CFUNC_generic_magic);
        x_jcc(c, X_CC_E, cf_gen);
        x_cmp32_ri(c, X_RAX, JS_CFUNC_f_f);
        x_jcc(c, X_CC_E, cf_gen);
        x_cmp32_ri(c, X_RAX, JS_CFUNC_f_f_f);
        x_jcc(c, X_CC_E, cf_gen);
        x_cmp32_ri(c, X_RAX, JS_CFUNC_constructor_or_func);
        x_jcc(c, X_CC_NE, ds_slow);
        tb_bind(c, cf_gen);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->dcs_cf_reentrant_c);
        x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);

        tb_bind(c, cf_store);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, ds_slow);
        x_or64_ri(c, X_R11, 1);
        x_cmp64_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, target_cb), X_R11);
        x_jcc(c, X_CC_E, cf_same_w0);
        x_movdqu_rm(c, 0, X_RDI, 0);
        x_movdqu_mr(c, X_RDI, 32, 0);
        x_movdqu_rm(c, 0, X_RDI, 16);
        x_movdqu_mr(c, X_RDI, 48, 0);
        tb_bind(c, cf_same_w0);
        x_mov_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, lane_entry), X_RAX);
        x_mov_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, target_cb), X_R11);
        x_mov_mr(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, target_jc), X_R8);
        x_test64_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_E, cf_ep2);
        x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)jrt->dcs_cf_direct_c);
        x_cmp64_rr(c, X_RAX, X_R11);
        x_jcc(c, X_CC_NE, cf_ep2);
        x_mov_mi32(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, epoch), 1);
        x_jmp(c, cf_go);
        tb_bind(c, cf_ep2);
        x_mov_mi32(c, X_RDI, (int32_t)offsetof(TJitT2DynCallWay, epoch), 2);
        tb_bind(c, cf_go);
        x_jmp_reg(c, X_RAX);
    }

    tb_bind(c, ds_slow);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    x_jmp_reg(c, X_RAX);

    tb_bind(c, ds_skip);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->direct_call_t2_stub);
    x_jmp_reg(c, X_RAX);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "dyn_call_stub");
    if (rx)
        jrt->dyn_call_stub = rx;
    tb_free(&buf);
    return rx;
}

/* L1: Shared Cold/Ref Return & Exception Unwind Tail for Folded Direct-Entry Frames.
 * Tail-jumped (`JMP`) from per-function `folded_epilogue` when any refcount drop hits RC<=1,
 * lazy `sf != NULL`, under-applied padded `arg_buf != argv`, or `exit_kind != TJIT_EXIT_RETURN`. */
static __maybe_unused uint8_t *tjit_ensure_folded_ret_tail_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->folded_ret_tail_stub)
        return jrt->folded_ret_tail_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t sf_unl = tb_new_label(c), sf_done = tb_new_label(c);
    int32_t vd_go = tb_new_label(c), vd_done = tb_new_label(c), fvc_cold = tb_new_label(c);
    int32_t pd_done = tb_new_label(c);
    int32_t ad_done = tb_new_label(c), fac_cold = tb_new_label(c);
    int32_t fn_rc1 = tb_new_label(c), fn_done = tb_new_label(c);
    int32_t th_rc1 = tb_new_label(c), res_nom = tb_new_label(c);
    int32_t res_m = tb_new_label(c), res_dn = tb_new_label(c);
    int32_t exc_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rr(c, X_RCX, X_RCX);
    x_mov_mr(c, X_RBX, 208, X_RCX);

    x_cmp32_mi(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
    x_jcc(c, X_CC_NE, exc_lbl);

    /* 1. Unlink lazy JSStackFrame if materialized (skip C close_var_refs when all var_refs == NULL) */
    x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, sf));
    x_test64_rr(c, X_RDI, X_RDI);
    x_jcc(c, X_CC_E, sf_done);
    x_movzx16_rm(c, X_RAX, X_RDI, offsetof(JSStackFrame, var_ref_count));
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, sf_unl);
    {
        int32_t vr_lp = tb_new_label(c), vr_call = tb_new_label(c);
        x_mov_rm(c, X_RSI, X_RDI, offsetof(JSStackFrame, var_refs));
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, sf_unl);
        x_lea(c, X_RCX, X_RDI, -64);
        x_cmp64_rr(c, X_RSI, X_RCX);
        x_jcc(c, X_CC_NE, vr_call);
        tb_bind(c, vr_lp);
        x_cmp64_mi32(c, X_RSI, 0, 0);
        x_jcc(c, X_CC_NE, vr_call);
        x_add64_ri(c, X_RSI, 8);
        x_sub32_ri(c, X_RAX, 1);
        x_jcc(c, X_CC_NE, vr_lp);
        x_jmp(c, sf_unl);
        tb_bind(c, vr_call);
        x_mov_rr(c, X_RSI, X_RDI);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);
        x_call_c_reg(c, X_RAX);
        x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, sf));
    }
    tb_bind(c, sf_unl);
    x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
    x_mov_rm(c, X_RDI, X_RDI, offsetof(JSStackFrame, prev_frame));
    x_mov_mr(c, X_RAX, offsetof(JSRuntime, current_stack_frame), X_RDI);
    tb_bind(c, sf_done);

    /* 2. Decref var_buf unless TJIT_FLAG_NO_REF_LOCALS */
    x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, b));
    x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, vd_go);
    x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
    x_jcc(c, X_CC_NE, vd_done);
    tb_bind(c, vd_go);
    x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_E, vd_done);
    x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, var_buf));
    tjit_emit_decref_val_loop(c, fvc_cold);
    tb_bind(c, vd_done);

    /* 3. Decref under-applied padded arg_buf if owned (byte [RBX + 165] == 0) and arg_buf != argv */
    {
        int32_t fpad_c = tb_new_label(c);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
        x_cmp8_mi(c, X_RBX, 165, 0);
        x_jcc(c, X_CC_NE, pd_done);
        x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, arg_buf));
        x_cmp64_rr(c, X_RDI, X_R9);
        x_jcc(c, X_CC_E, pd_done);
        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, b));
        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, pd_done);
        tjit_emit_decref_val_loop(c, fpad_c);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
        x_jmp(c, pd_done);

        tb_bind(c, fpad_c);
        x_mov_rr(c, X_RSI, X_RDI);
        x_mov32_rr(c, X_RDX, X_RCX);
        x_mov_rr(c, X_RDI, X_R12);
        tjit_emit_call_free_vals(c, jrt);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    }
    tb_bind(c, pd_done);

    /* 4. Decref caller argv, func_obj, this_obj respecting borrow bits (byte [RBX + 164]) */
    x_movzx8_rm(c, X_RDX, X_RBX, 164);
    x_cmp32_ri(c, X_RDX, 6);
    x_jcc(c, X_CC_E, res_nom);
    x_cmp32_ri(c, X_RDX, 15);
    x_jcc(c, X_CC_E, res_m);

    x_test32_ri(c, X_RDX, 2);
    x_jcc(c, X_CC_NE, ad_done);
    x_mov32_rm(c, X_RSI, X_RBX, 160);
    x_test32_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, ad_done);
    x_mov_rr(c, X_RDI, X_R9);
    x_mov32_rr(c, X_RCX, X_RSI);
    tjit_emit_decref_val_loop(c, fac_cold);
    tb_bind(c, ad_done);

    x_test32_ri(c, X_RDX, 4);
    x_jcc(c, X_CC_NE, fn_done);
    x_mov_rm(c, X_R10, X_R9, -16);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, fn_rc1);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jmp(c, fn_done);
    tb_bind(c, fn_rc1);
    x_mov_rr(c, X_RDI, X_R12);
    x_lea(c, X_RSI, X_R9, -16);
    x_mov_ri32(c, X_RDX, 1);
    tjit_emit_call_free_vals(c, jrt);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_movzx8_rm(c, X_RDX, X_RBX, 164);
    tb_bind(c, fn_done);

    x_test32_ri(c, X_RDX, 1);
    x_jcc(c, X_CC_E, res_nom);
    x_test32_ri(c, X_RDX, 8);
    x_jcc(c, X_CC_NE, res_m);
    x_cmp32_mi(c, X_R9, -24, 0);
    x_jcc(c, X_CC_GE, res_m);
    x_mov_rm(c, X_RAX, X_R9, -32);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, th_rc1);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jmp(c, res_m);
    tb_bind(c, th_rc1);
    x_mov_rr(c, X_RDI, X_R12);
    x_lea(c, X_RSI, X_R9, -32);
    x_mov_ri32(c, X_RDX, 1);
    tjit_emit_call_free_vals(c, jrt);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_jmp(c, res_m);

    tb_bind(c, res_nom);
    x_load_jsval(c, X_RAX, X_RCX, X_RBX, offsetof(TJitState, result));
    x_store_jsval(c, X_R9, -16, X_RAX, X_RCX);
    x_mov_rr(c, X_R13, X_R9);
    x_jmp(c, res_dn);

    tb_bind(c, res_m);
    x_load_jsval(c, X_RAX, X_RCX, X_RBX, offsetof(TJitState, result));
    x_store_jsval(c, X_R9, -32, X_RAX, X_RCX);
    x_lea(c, X_R13, X_R9, -16);

    tb_bind(c, res_dn);
    x_mov_rm(c, X_RCX, X_RBX, 208);
    x_mov_mi32(c, X_RBX, 208, 0);
    x_mov_rm(c, X_RBP, X_RBP, 0);
    x_mov_rm(c, X_R14, X_RBX, 168);
    x_mov_rm(c, X_R15, X_RBX, 176);
    x_mov_rm(c, X_RBX, X_RBX, 184);
    x_add64_rr(c, X_RSP, X_RCX);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, fvc_cold);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov32_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_jmp(c, vd_done);

    tb_bind(c, fac_cold);
    x_mov_rr(c, X_RSI, X_RDI);
    x_mov32_rr(c, X_RDX, X_RCX);
    x_mov_rr(c, X_RDI, X_R12);
    tjit_emit_call_free_vals(c, jrt);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_movzx8_rm(c, X_RDX, X_RBX, 164);
    x_jmp(c, ad_done);

    tb_bind(c, exc_lbl);
    {
        int32_t nm = tb_new_label(c), npb = tb_new_label(c), sf_rdy = tb_new_label(c);
        x_movzx8_rm(c, X_RDX, X_RBX, 164);
        x_test32_ri(c, X_RDX, 14);
        x_jcc(c, X_CC_E, nm);
        x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, argv));
        x_mov32_rm(c, X_RSI, X_RBX, 160);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, nm);

        x_cmp8_mi(c, X_RBX, 165, 0);
        x_jcc(c, X_CC_E, npb);
        x_cmp64_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
        x_jcc(c, X_CC_NE, sf_rdy);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, sf_rdy);
        x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, argv));
        x_mov_mr(c, X_RBX, offsetof(TJitState, arg_buf), X_RAX);
        tb_bind(c, npb);
    }
    x_mov_rr(c, X_RDI, X_RBX);
    x_mov_rr(c, X_RSI, X_RSP);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    x_call_c_reg(c, X_RAX);
    x_mov32_rm(c, X_RAX, X_RBX, 160);
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, argv));
    x_add64_rr(c, X_R13, X_RAX);
    x_mov_rm(c, X_RCX, X_RBX, 208);
    x_mov_mi32(c, X_RBX, 208, 0);
    x_mov_rm(c, X_RBP, X_RBP, 0);
    x_mov_rm(c, X_R14, X_RBX, 168);
    x_mov_rm(c, X_R15, X_RBX, 176);
    x_mov_rm(c, X_RBX, X_RBX, 184);
    x_add64_rr(c, X_RSP, X_RCX);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "folded_ret_tail_stub");
    if (rx)
        jrt->folded_ret_tail_stub = rx;
    tb_free(&buf);
    return rx;
}

/* S1 & S4: Complete Zero-Bailout Folded Return Epilogue with Fused ASM RC==1 Recycling.
 * Entry: RBX = st, R12 = ctx, R14 = var_buf, R15 = arg_buf, ECX = fold_sub (RSP % 16 == 0).
 * Only jumps to folded_ret_tail_stub on exception unwind or non-null open var_refs! */
static __maybe_unused uint8_t *tjit_ensure_folded_shared_epilogue_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->folded_shared_epilogue_stub)
        return jrt->folded_shared_epilogue_stub;
    uint8_t *ret_tail = tjit_ensure_folded_ret_tail_stub(jrt);
    if (!ret_tail)
        return NULL;
    uint8_t *rec_st = tjit_ensure_recycle_rc1_obj_stub(jrt);
    if (rec_st && !tjit_ptr_in_arena_res(jrt, rec_st))
        rec_st = NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t go_tail = tb_new_label(c);
    int32_t loc_go = tb_new_label(c), loc_lp = tb_new_label(c), loc_nx = tb_new_label(c);
    int32_t loc_rc1 = tb_new_label(c), loc_c = tb_new_label(c), loc_done = tb_new_label(c);
    int32_t pad_lp = tb_new_label(c), pad_nx = tb_new_label(c), pad_rc1 = tb_new_label(c);
    int32_t pad_c = tb_new_label(c), pad_done = tb_new_label(c);
    int32_t arg_lp = tb_new_label(c), arg_nx = tb_new_label(c), arg_rc1 = tb_new_label(c);
    int32_t arg_c = tb_new_label(c), arg_done = tb_new_label(c);
    int32_t th_rc1 = tb_new_label(c), th_c = tb_new_label(c), th_done = tb_new_label(c);
    int32_t fn_rc1 = tb_new_label(c), fn_c = tb_new_label(c), fn_done = tb_new_label(c);
    int32_t commit_nom = tb_new_label(c), commit_m = tb_new_label(c), ret_done = tb_new_label(c);

    x_arch_entry(c);
    x_mov32_rr(c, X_RCX, X_RCX);
    x_cmp32_mi(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
    x_jcc(c, X_CC_NE, go_tail);
    {
        int32_t sf_ok = tb_new_label(c), sf_unl = tb_new_label(c), vr_lp = tb_new_label(c);
        x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, sf));
        x_test64_rr(c, X_RDI, X_RDI);
        x_jcc(c, X_CC_E, sf_ok);
        x_movzx16_rm(c, X_RAX, X_RDI, offsetof(JSStackFrame, var_ref_count));
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, sf_unl);
        x_mov_rm(c, X_RSI, X_RDI, offsetof(JSStackFrame, var_refs));
        x_test64_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, sf_unl);
        x_lea(c, X_RDX, X_RDI, -64);
        x_cmp64_rr(c, X_RSI, X_RDX);
        x_jcc(c, X_CC_NE, go_tail);
        tb_bind(c, vr_lp);
        x_cmp64_mi32(c, X_RSI, 0, 0);
        x_jcc(c, X_CC_NE, go_tail);
        x_add64_ri(c, X_RSI, 8);
        x_sub32_ri(c, X_RAX, 1);
        x_jcc(c, X_CC_NE, vr_lp);
        tb_bind(c, sf_unl);
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_mov_rm(c, X_RDI, X_RDI, offsetof(JSStackFrame, prev_frame));
        x_mov_mr(c, X_RAX, offsetof(JSRuntime, current_stack_frame), X_RDI);
        tb_bind(c, sf_ok);
    }
    /* Save fold_sub into [RBX + 208] now that sf is unlinked and no go_tail bailout remains! */
    x_mov_mr(c, X_RBX, 208, X_RCX);

    /* 1. Complete local var_buf teardown (0..64 locals) with inline recycle_rc1_obj_stub fusion */
    x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, b));
    x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
    x_test64_rr(c, X_R8, X_R8);
    x_jcc(c, X_CC_E, loc_go);
    x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_REF_LOCALS);
    x_jcc(c, X_CC_NE, loc_done);
    tb_bind(c, loc_go);
    x_movzx16_rm(c, X_RDX, X_R11, offsetof(JSFunctionBytecode, var_count));
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_E, loc_done);
    int32_t loc_one = tb_new_label(c);
    x_mov_rr(c, X_RSI, X_R14);
    tb_bind(c, loc_lp);
    x_cmp32_ri(c, X_RDX, 2);
    x_jcc(c, X_CC_B, loc_one);
    x_mov32_rm(c, X_RCX, X_RSI, 8);
    x_mov32_rm(c, X_RAX, X_RSI, 24);
    x_or32_rr(c, X_RAX, X_RCX);
    x_jcc(c, X_CC_S, loc_one);
    x_add64_ri(c, X_RSI, 32);
    x_sub32_ri(c, X_RDX, 2);
    x_jcc(c, X_CC_NE, loc_lp);
    x_jmp(c, loc_done);
    tb_bind(c, loc_one);
    x_mov32_rm(c, X_RCX, X_RSI, 8);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, loc_nx);
    x_mov_rm(c, X_RAX, X_RSI, 0);
    {
        const TJitBitfieldLayout *bf_d = tjit_bf_layout();
        int32_t do_sub = tb_new_label(c);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
        x_jcc(c, X_CC_L, loc_rc1);
        x_jcc(c, X_CC_G, do_sub);
        x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, do_sub);
        x_test8_mi(c, X_RAX, (int32_t)bf_d->obj_tflags1_off, bf_d->obj_tflags1_mask);
        x_jcc(c, X_CC_NE, loc_c);
        tb_bind(c, do_sub);
    }
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, loc_nx);
    x_add64_ri(c, X_RSI, 16);
    x_sub32_ri(c, X_RDX, 1);
    x_jcc(c, X_CC_NE, loc_lp);
    tb_bind(c, loc_done);

    /* 2. Owned under-applied pad_buf teardown (skipped when byte [RBX + 165] != 0 or R15 == argv) */
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_cmp8_mi(c, X_RBX, 165, 0);
    x_jcc(c, X_CC_NE, pad_done);
    x_cmp64_rr(c, X_R15, X_R9);
    x_jcc(c, X_CC_E, pad_done);
    x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, b));
    x_movzx16_rm(c, X_RDX, X_R11, offsetof(JSFunctionBytecode, arg_count));
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_E, pad_done);
    x_mov_rr(c, X_RSI, X_R15);
    tb_bind(c, pad_lp);
    x_mov32_rm(c, X_RCX, X_RSI, 8);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, pad_nx);
    x_mov_rm(c, X_RAX, X_RSI, 0);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, pad_rc1);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, pad_nx);
    x_add64_ri(c, X_RSI, 16);
    x_sub32_ri(c, X_RDX, 1);
    x_jcc(c, X_CC_NE, pad_lp);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    tb_bind(c, pad_done);

    /* 3. Unified 16-mode (0..15) caller frame decref (argv -> this -> fn) */
    x_movzx8_rm(c, X_R8, X_RBX, 164);
    x_cmp32_ri(c, X_R8, 6);
    x_jcc(c, X_CC_E, commit_nom);
    x_cmp32_ri(c, X_R8, 15);
    x_jcc(c, X_CC_E, commit_m);

    x_test32_ri(c, X_R8, 2);
    x_jcc(c, X_CC_NE, arg_done);
    x_mov32_rm(c, X_RDX, X_RBX, 160);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_E, arg_done);
    x_mov_rr(c, X_RSI, X_R9);
    tb_bind(c, arg_lp);
    x_mov32_rm(c, X_RCX, X_RSI, 8);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, arg_nx);
    x_mov_rm(c, X_RAX, X_RSI, 0);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, arg_rc1);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, arg_nx);
    x_add64_ri(c, X_RSI, 16);
    x_sub32_ri(c, X_RDX, 1);
    x_jcc(c, X_CC_NE, arg_lp);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_movzx8_rm(c, X_R8, X_RBX, 164);
    tb_bind(c, arg_done);

    x_test32_ri(c, X_R8, 1);
    x_jcc(c, X_CC_E, th_done);
    x_test32_ri(c, X_R8, 8);
    x_jcc(c, X_CC_NE, th_done);
    x_mov32_rm(c, X_RCX, X_R9, -24);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, th_done);
    x_mov_rm(c, X_RAX, X_R9, -32);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, th_rc1);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, th_done);

    x_test32_ri(c, X_R8, 4);
    x_jcc(c, X_CC_NE, fn_done);
    x_mov32_rm(c, X_RCX, X_R9, -8);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, fn_done);
    x_mov_rm(c, X_RAX, X_R9, -16);
    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, fn_rc1);
    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
    tb_bind(c, fn_done);

    x_test32_ri(c, X_R8, 1);
    x_jcc(c, X_CC_NE, commit_m);

    tb_bind(c, commit_nom);
    x_load_jsval(c, X_RAX, X_RDX, X_RBX, offsetof(TJitState, result));
    x_store_jsval(c, X_R9, -16, X_RAX, X_RDX);
    x_mov_rr(c, X_R13, X_R9);
    x_jmp(c, ret_done);

    tb_bind(c, commit_m);
    x_load_jsval(c, X_RAX, X_RDX, X_RBX, offsetof(TJitState, result));
    x_store_jsval(c, X_R9, -32, X_RAX, X_RDX);
    x_lea(c, X_R13, X_R9, -16);

    tb_bind(c, ret_done);
    x_mov_rm(c, X_RCX, X_RBX, 208);
    x_mov_mi32(c, X_RBX, 208, 0);
    x_mov_rm(c, X_RBP, X_RBP, 0);
    x_mov_rm(c, X_R14, X_RBX, 168);
    x_mov_rm(c, X_R15, X_RBX, 176);
    x_mov_rm(c, X_RBX, X_RBX, 184);
    x_add64_rr(c, X_RSP, X_RCX);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    /* Out-of-line RC == 1 handlers: direct call to recycle_rc1_obj_stub / recycle_rc1_str_stub (preserve RDI, RSI, EDX!) */
    tb_bind(c, loc_rc1);
    if (rec_st) {
        x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, loc_c);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_st);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, loc_nx);
    }
    tb_bind(c, loc_c);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    x_call_c_reg(c, X_RAX);
    x_jmp(c, loc_done);

    tb_bind(c, pad_rc1);
    if (rec_st) {
        x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, pad_c);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_st);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, pad_nx);
    }
    tb_bind(c, pad_c);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_jmp(c, pad_done);

    tb_bind(c, arg_rc1);
    if (rec_st) {
        x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, arg_c);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_st);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, arg_nx);
    }
    tb_bind(c, arg_c);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_movzx8_rm(c, X_R8, X_RBX, 164);
    x_jmp(c, arg_done);

    tb_bind(c, th_rc1);
    if (rec_st) {
        int32_t th_ok = tb_new_label(c);
        x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, th_c);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_st);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, th_ok);
        x_jmp(c, th_c);
        tb_bind(c, th_ok);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
        x_movzx8_rm(c, X_R8, X_RBX, 164);
        x_jmp(c, th_done);
    }
    tb_bind(c, th_c);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_lea(c, X_RSI, X_R9, -32);
    x_mov_ri32(c, X_RDX, 1);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_movzx8_rm(c, X_R8, X_RBX, 164);
    x_jmp(c, th_done);

    tb_bind(c, fn_rc1);
    if (rec_st) {
        int32_t fn_ok = tb_new_label(c);
        x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, fn_c);
        x_mov_rr(c, X_RDI, X_R12);
        x_call_stub(c, jrt, rec_st);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, fn_ok);
        x_jmp(c, fn_c);
        tb_bind(c, fn_ok);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
        x_movzx8_rm(c, X_R8, X_RBX, 164);
        x_jmp(c, fn_done);
    }
    tb_bind(c, fn_c);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_lea(c, X_RSI, X_R9, -16);
    x_mov_ri32(c, X_RDX, 1);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
    x_movzx8_rm(c, X_R8, X_RBX, 164);
    x_jmp(c, fn_done);

    tb_bind(c, go_tail);
    x_jmp_stub(c, jrt, ret_tail);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "folded_shared_epilogue_stub");
    if (rx)
        jrt->folded_shared_epilogue_stub = rx;
    tb_free(&buf);
    return rx;
}

/* M2 & S1: 4 Size-Class Bucketed Shared Folded-Prologue Stubs (`jrt->folded_prologues[0..3]`).
 * Allocates right-sized single folded frame, sets ~RSP cookie, performs zero-dup under-application
 * padding when TJIT_FLAG_NO_PUT_ARG is set, and tail-jumps directly to body_entry_off! */
static __maybe_unused uint8_t *tjit_ensure_folded_prologues(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->folded_prologues[0])
        return jrt->folded_prologues[0];
    if (!tjit_ensure_direct_call_stub(jrt) || !tjit_ensure_folded_shared_epilogue_stub(jrt) ||
        !jrt->dcs_lanes[5])
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t bkt_lbls[4];
    int32_t stk_ovf_lbl = tb_new_label(c);

    for (int bkt = 0; bkt < 4; bkt++) {
        int32_t stk_off = 0, pad_off = 0, var_off = 0, cst_off = 0, fold_sub = 0;
        tjit_folded_bucket_layout(bkt, 0, 232, &stk_off, &pad_off, &var_off, &cst_off, &fold_sub);
        (void)stk_off;
        int32_t stk_margin = ((fold_sub + 1024 + 511) & ~511) * TJIT_STACK_MARGIN_SCALE;
        if (stk_margin < 1536 * TJIT_STACK_MARGIN_SCALE)
            stk_margin = 1536 * TJIT_STACK_MARGIN_SCALE;

        bkt_lbls[bkt] = tb_new_label(c);
        int32_t under_lbl = tb_new_label(c);
        int32_t args_ok_lbl = tb_new_label(c);
        int32_t v_done_lbl = tb_new_label(c);

        x_align_code_nop(c, 15u);
        tb_bind(c, bkt_lbls[bkt]);
        x_arch_entry(c);
#ifdef QJS_DEBUGGER
        {
            int32_t f_dok = tb_new_label(c);
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
            x_jcc(c, X_CC_E, f_dok);
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
            x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);
            x_jcc(c, X_CC_NE, stk_ovf_lbl);
            x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
            x_jcc(c, X_CC_E, f_dok);
            x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
            x_jcc(c, X_CC_NE, stk_ovf_lbl);
            tb_bind(c, f_dok);
        }
#endif
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -stk_margin);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, stk_ovf_lbl);
        x_cmp32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
        x_jcc(c, X_CC_LE, stk_ovf_lbl);
        x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);

        x_sub64_ri(c, X_RSP, fold_sub);
        tjit_emit_load_undef_xmm0(c);

        x_mov_rr(c, X_RDI, X_RBX);
        x_lea(c, X_RBX, X_RSP, cst_off);
        x_mov32_mr(c, X_RBX, 160, X_RSI);
        x_mov32_mr(c, X_RBX, 164, X_RDX);
        x_mov_mr(c, X_RBX, 168, X_R14);
        x_mov_mr(c, X_RBX, 176, X_R15);
        x_mov_mr(c, X_RBX, 184, X_RDI);
        x_mov_mr(c, X_RBX, 192, X_RCX);
        x_mov_mr(c, X_RBX, 224, X_RBP);
        x_lea(c, X_RBP, X_RBX, 224);
        x_mov_rr(c, X_RAX, X_RSP);
        x_alu64_ri(c, 6, X_RAX, -1);
        x_mov_mr(c, X_RBX, 208, X_RAX);

        x_mov_rr(c, X_R13, X_RSP);
        x_lea(c, X_R14, X_RSP, var_off);
        x_mov_rr(c, X_R15, X_R9);

        {
            int32_t th_u = tb_new_label(c), th_dn = tb_new_label(c);
            x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_USES_THIS);
            x_jcc(c, X_CC_E, th_u);
            x_test32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_E, th_u);
            x_movdqu_rm(c, 1, X_R9, -32);
            x_movdqu_mr(c, X_RBX, (int32_t)offsetof(TJitState, this_obj), 1);
            x_jmp(c, th_dn);
            tb_bind(c, th_u);
            x_movdqu_mr(c, X_RBX, (int32_t)offsetof(TJitState, this_obj), 0);
            tb_bind(c, th_dn);
        }

        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, var_count));
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, v_done_lbl);
        if (bkt == 0) {
            for (int k = 0; k < 4; k++) {
                x_movdqu_mr(c, X_R14, k * 16, 0);
                if (k < 3) {
                    x_cmp32_ri(c, X_RCX, k + 1);
                    x_jcc(c, X_CC_E, v_done_lbl);
                }
            }
        } else {
            x_mov_rr(c, X_RDI, X_R14);
            tjit_emit_var_init_movdqu2(c, X_RDI, X_RCX);
        }
        tb_bind(c, v_done_lbl);

        x_movzx16_rm(c, X_RCX, X_R11, offsetof(JSFunctionBytecode, arg_count));
        x_cmp32_rr(c, X_RSI, X_RCX);
        x_jcc(c, X_CC_B, under_lbl);
        tb_bind(c, args_ok_lbl);

        x_mov_mr(c, X_RBX, offsetof(TJitState, ctx), X_R12);
        x_mov_mr(c, X_RBX, offsetof(TJitState, b), X_R11);
        x_mov_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
        x_mov_mr(c, X_RBX, offsetof(TJitState, var_buf), X_R14);
        x_mov_mr(c, X_RBX, offsetof(TJitState, arg_buf), X_R15);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
        x_mov_mr(c, X_RBX, offsetof(TJitState, stack_buf), X_R13);
        x_mov_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, cpool));
        x_mov_mr(c, X_RBX, offsetof(TJitState, cpool), X_RAX);
        x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
        x_mov_mr(c, X_RBX, offsetof(TJitState, var_refs), X_RAX);
        x_mov_mr(c, X_RBX, offsetof(TJitState, func_obj), X_R10);
        x_mov32_mi32(c, X_RBX, offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
        x_movdqu_mr(c, X_RBX, (int32_t)offsetof(TJitState, new_target), 0);
        x_mov_mr(c, X_RBX, offsetof(TJitState, argv), X_R9);
        x_mov32_mr(c, X_RBX, offsetof(TJitState, argc), X_RSI);

        x_movzx16_rm(c, X_RAX, X_R8, offsetof(TJitCode, body_entry_off));
        x_mov_rm(c, X_RDI, X_R8, offsetof(TJitCode, entry));
        x_add64_rr(c, X_RAX, X_RDI);
        x_jmp_reg(c, X_RAX);

        /* Out-of-line under-applied argument padding (zero-dup when TJIT_FLAG_NO_PUT_ARG; preserves R8..R11, RSI, XMM0) */
        {
            int32_t up_bor = tb_new_label(c), up_bcp = tb_new_label(c), up_bpd = tb_new_label(c);
            int32_t up_cp = tb_new_label(c), up_pd = tb_new_label(c), up_pl = tb_new_label(c);
            tb_bind(c, under_lbl);
            x_lea(c, X_R15, X_RSP, pad_off);
            x_mov_rr(c, X_RDI, X_R15);
            x_test32_mi(c, X_R8, offsetof(TJitCode, flags), TJIT_FLAG_NO_PUT_ARG);
            x_jcc(c, X_CC_NE, up_bor);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, up_pd);
            x_push(c, X_R9);
            x_push(c, X_RSI);
            tb_bind(c, up_cp);
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_RDI, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R9, 16);
            x_add64_ri(c, X_RDI, 16);
            x_sub32_ri(c, X_RSI, 1);
            x_jcc(c, X_CC_NE, up_cp);
            x_pop(c, X_RSI);
            x_pop(c, X_R9);
            x_jmp(c, up_pd);

            tb_bind(c, up_bor);
            x_mov8_mi(c, X_RBX, 165, 1);
            x_test32_rr(c, X_RSI, X_RSI);
            x_jcc(c, X_CC_E, up_bpd);
            x_mov_rr(c, X_RAX, X_R9);
            x_mov32_rr(c, X_RDX, X_RSI);
            tb_bind(c, up_bcp);
            x_movdqu_rm(c, 1, X_RAX, 0);
            x_movdqu_mr(c, X_RDI, 0, 1);
            x_add64_ri(c, X_RAX, 16);
            x_add64_ri(c, X_RDI, 16);
            x_sub32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_NE, up_bcp);
            tb_bind(c, up_bpd);

            tb_bind(c, up_pd);
            x_sub32_rr(c, X_RCX, X_RSI);
            tb_bind(c, up_pl);
            x_movdqu_mr(c, X_RDI, 0, 0);
            x_add64_ri(c, X_RDI, 16);
            x_sub32_ri(c, X_RCX, 1);
            x_jcc(c, X_CC_NE, up_pl);
            x_jmp(c, args_ok_lbl);
        }
    }

    tb_bind(c, stk_ovf_lbl);
    x_jmp_stub(c, jrt, jrt->dcs_lanes[5]);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "folded_prologues_stub");
    if (rx) {
        for (int bkt = 0; bkt < 4; bkt++)
            jrt->folded_prologues[bkt] = rx + buf.labels[bkt_lbls[bkt]];
    }
    tb_free(&buf);
    return rx;
}

#else
static __maybe_unused uint8_t *tjit_ensure_proto_call_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_direct_call_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_direct_call_t2_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_light_call_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_dyn_call_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_folded_ret_tail_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_folded_shared_epilogue_stub(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
static __maybe_unused uint8_t *tjit_ensure_folded_prologues(TJitRuntime *jrt)
{
    (void)jrt;
    return NULL;
}
#endif /* __x86_64__ */
