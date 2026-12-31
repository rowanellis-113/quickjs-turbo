/* QuickJS-Turbo AArch64 Stubs: Light/Dyn Call & Folded Frame Prologue/Epilogue */
static __maybe_unused __attribute__((hot)) int
tjit_for_of_next_map_set_direct(JSContext *ctx, JSValue *sp_iter, JSValue *sp_out);
static uint8_t *tjit_a64_ensure_light_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->light_call_stub)
        return jrt->light_call_stub;
    if (!tjit_a64_ensure_direct_call_stub(jrt))
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    const int32_t TINY_FRAME = 576;
    const int32_t T_STK = 16, T_VAR = 144, T_CST = 368;
    int32_t lc_0 = tb_new_label(c);
    int32_t lc_1 = tb_new_label(c);
    int32_t lc01_comm = tb_new_label(c);
    int32_t lc_slow = tb_new_label(c);
#ifdef QJS_DEBUGGER
    int32_t lc_dbg_tramps[7];
    for (int i = 0; i < 7; i++)
        lc_dbg_tramps[i] = tb_new_label(c);
#define A64_LC_DBG_GUARD()                                                                         \
    do {                                                                                           \
        int32_t _dok = tb_new_label(c);                                                            \
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));                     \
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));                    \
        a64_cbz_lbl(c, 1, A64_X12, _dok);                                                          \
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));             \
        a64_cbnz_lbl(c, 1, A64_X13, lc_slow);                                                      \
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));       \
        a64_cbz_lbl(c, 1, A64_X13, _dok);                                                          \
        a64_ldrb(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));  \
        a64_cbnz_lbl(c, 0, A64_X13, lc_slow);                                                      \
        tb_bind_label(c, _dok);                                                                    \
    } while (0)
#else
#define A64_LC_DBG_GUARD() ((void)0)
#endif

    tb_bind_label(c, lc_0);
    a64_bti_c(c);
    A64_LC_DBG_GUARD();
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
    a64_add_ri(c, 1, A64_X12, A64_X12, 1536 * TJIT_STACK_MARGIN_SCALE);
    a64_mov_sp(c, A64_X13, A64_SP);
    a64_cmp_rr(c, 1, A64_X13, A64_X12);
    a64_b_cond_lbl(c, A64_CC_LO, lc_slow);
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, lc_slow);
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_sub_ri(c, 1, A64_SP, A64_SP, TINY_FRAME);
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, T_CST + (int32_t)offsetof(TJitState, this_obj));
    a64_b_lbl(c, lc01_comm);

    tb_bind_label(c, lc_1);
    a64_bti_c(c);
    A64_LC_DBG_GUARD();
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
    a64_add_ri(c, 1, A64_X12, A64_X12, 1536 * TJIT_STACK_MARGIN_SCALE);
    a64_mov_sp(c, A64_X13, A64_SP);
    a64_cmp_rr(c, 1, A64_X13, A64_X12);
    a64_b_cond_lbl(c, A64_CC_LO, lc_slow);
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, lc_slow);
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_sub_ri(c, 1, A64_SP, A64_SP, TINY_FRAME);
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    {
        int32_t th_u = tb_new_label(c);
        a64_tbz_lbl(c, A64_X2, 0, th_u);
        a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
        a64_stp_jsval(c, A64_X12, A64_X13, A64_SP, T_CST + (int32_t)offsetof(TJitState, this_obj));
        a64_b_lbl(c, lc01_comm);
        tb_bind_label(c, th_u);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, T_CST + (int32_t)offsetof(TJitState, this_obj));
    }

    tb_bind_label(c, lc01_comm);
    a64_str32(c, A64_X1, A64_SP, T_CST + 160);
    a64_str32(c, A64_X2, A64_SP, T_CST + 164);
    a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, T_CST + 176);
    a64_str64(c, A64_X5, A64_SP, T_CST + 192);
    a64_str64(c, A64_XZR, A64_SP, T_CST + (int64_t)offsetof(TJitState, sf));
    a64_add_ri(c, 1, A64_X12, A64_SP, T_VAR);
    a64_stp64(c, A64_X12, A64_X9, A64_SP, T_CST + (int32_t)offsetof(TJitState, var_buf));
    a64_emit_populate_cst_core(c, T_CST, T_STK, 1);
    a64_add_ri(c, 1, A64_X0, A64_SP, T_CST);
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
    a64_blr(c, A64_X15);
    a64_emit_dcs_epilogue_ex(c, jrt, TINY_FRAME, T_STK, T_VAR, T_CST, 0, 0, 1);

#ifdef QJS_DEBUGGER
    {
        static const uint8_t map_dcs[7] = {6, 7, 0, 1, 2, 3, 4};
        for (int i = 0; i < 7; i++) {
            tb_bind_label(c, lc_dbg_tramps[i]);
            a64_bti_c(c);
            A64_LC_DBG_GUARD();
            if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[map_dcs[i]]))
                a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[map_dcs[i]]);
            else {
                a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->dcs_lanes[map_dcs[i]]);
                a64_mov_rr(c, 1, A64_IP0, A64_X15);
                a64_br(c, A64_IP0);
            }
        }
    }
#endif
#undef A64_LC_DBG_GUARD

    tb_bind_label(c, lc_slow);
    if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5]))
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    else {
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_light_call_stub");
    if (rx) {
        jrt->light_call_stub = rx;
        jrt->light_call_lanes[0] = rx + buf.labels[lc_0];
        jrt->light_call_lanes[1] = rx + buf.labels[lc_1];
#ifdef QJS_DEBUGGER
        for (int i = 0; i < 7; i++)
            jrt->light_call_lanes[2 + i] = rx + buf.labels[lc_dbg_tramps[i]];
#else
        jrt->light_call_lanes[2] = jrt->dcs_lanes[6];
        jrt->light_call_lanes[3] = jrt->dcs_lanes[7];
        jrt->light_call_lanes[4] = jrt->dcs_lanes[0];
        jrt->light_call_lanes[5] = jrt->dcs_lanes[1];
        jrt->light_call_lanes[6] = jrt->dcs_lanes[2];
        jrt->light_call_lanes[7] = jrt->dcs_lanes[3];
        jrt->light_call_lanes[8] = jrt->dcs_lanes[4];
#endif
        for (TJitCode *it = jrt->code_list; it; it = it->next_code)
            tjit_sync_code_call_entries(jrt, it);
    }
    tb_free(&buf);
    return rx;
}

/* Q1: Zero-C Pure-ASM 2-Way Polymorphic Dynamic Call Site Populator & Direct Tail-Dispatcher (`jrt->dyn_call_stub`).
 * Entry ABI: W1 = argc, W2 = call_mode, W3 = pos, X4 = TJitT2DynCallSite *ds,
 *            X19 = caller st, X20 = ctx, X21 = caller sp, X25 = caller bc. */
static uint8_t *tjit_a64_ensure_dyn_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->dyn_call_stub)
        return jrt->dyn_call_stub;
    if (!tjit_a64_ensure_direct_call_stub(jrt) || !tjit_a64_ensure_light_call_stub(jrt))
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t ds_try_cf = tb_new_label(c);
    int32_t ds_skip = tb_new_label(c);
    int32_t ds_slow = tb_new_label(c);

    a64_bti_c(c);
    a64_uxtw(c, A64_X9, A64_X1);
    a64_lsl_ri(c, 1, A64_X9, A64_X9, 4);
    a64_sub_rr(c, 1, A64_X9, A64_TJIT_SP, A64_X9);
    a64_uxtw(c, A64_X5, A64_X3);
    a64_add_rr(c, 1, A64_X5, A64_TJIT_BC, A64_X5);
    a64_ldp_jsval(c, A64_X10, A64_X6, A64_X9, -16);
    a64_cmn_ri(c, 0, A64_X6, 1);
    a64_b_cond_lbl(c, A64_CC_NE, ds_skip);
#ifdef QJS_DEBUGGER
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
    a64_cbnz_lbl(c, 1, A64_X12, ds_skip);
#endif
    a64_ldrh(c, A64_X7, A64_X10, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, ds_try_cf);

    /* 1) JS_CLASS_BYTECODE_FUNCTION: resolve lane_entry, MRU-update 2-way ds, tail-branch directly */
    {
        int32_t js_no_bmat = tb_new_label(c), js_use_de = tb_new_label(c);
        int32_t js_got_lane = tb_new_label(c), js_same_w0 = tb_new_label(c);
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));
        a64_cbz_lbl(c, 1, A64_X11, ds_slow);
        a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, ds_slow);
        a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
        a64_cbz_lbl(c, 1, A64_X8, ds_slow);
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
        a64_cbnz_lbl(c, 0, A64_X12, ds_slow);

        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LS, js_no_bmat);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbnz_lbl(c, A64_X12, 20, js_no_bmat);
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->dcs_bmat_tramp);
        a64_b_lbl(c, js_got_lane);

        tb_bind_label(c, js_no_bmat);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_entry_off));
        a64_cbnz_lbl(c, 0, A64_X12, js_use_de);
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_bkt));
        a64_cbnz_lbl(c, 0, A64_X12, js_use_de);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_HS, js_use_de);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, fast_call_entry));
        a64_b_lbl(c, js_got_lane);

        tb_bind_label(c, js_use_de);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_entry));

        tb_bind_label(c, js_got_lane);
        a64_cbz_lbl(c, 1, A64_X15, ds_slow);
        a64_ldr64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
        a64_cmp_rr(c, 1, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, js_same_w0);
        a64_ldp64(c, A64_X12, A64_X13, A64_X4, 0);
        a64_stp64(c, A64_X12, A64_X13, A64_X4, 32);
        a64_ldp64(c, A64_X12, A64_X13, A64_X4, 16);
        a64_stp64(c, A64_X12, A64_X13, A64_X4, 48);
        tb_bind_label(c, js_same_w0);
        a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
        a64_ldr64(c, A64_X12, A64_X12, 0);
        a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, epoch));
        a64_str64(c, A64_X11, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
        a64_str64(c, A64_X8, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_jc));
        a64_str64(c, A64_X15, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, lane_entry));
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    /* 2) JS_CLASS_C_FUNCTION: probe dcs_cfunc_tab + generic cproto fallback, MRU-update 2-way ds, tail-branch */
    tb_bind_label(c, ds_try_cf);
    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, ds_skip);
    {
        int32_t cf_rc_ok = tb_new_label(c), cf_prb = tb_new_label(c);
        int32_t cf_hit = tb_new_label(c), cf_miss = tb_new_label(c), cf_gen = tb_new_label(c);
        int32_t cf_store = tb_new_label(c), cf_same_w0 = tb_new_label(c), cf_ep2 = tb_new_label(c),
                cf_go = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, ds_slow);
        a64_tbnz_lbl(c, A64_X2, 2, cf_rc_ok);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, ds_slow);
        tb_bind_label(c, cf_rc_ok);
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
        a64_cbz_lbl(c, 1, A64_X11, ds_slow);
        a64_tbnz_lbl(c, A64_X11, 0, ds_slow);

        a64_lsr_ri(c, 1, A64_X12, A64_X11, 4);
        a64_lsr_ri(c, 1, A64_X13, A64_X11, 12);
        a64_eor_rr(c, 0, A64_X12, A64_X12, A64_X13);
        a64_mov_ri32(c, A64_X13, (int32_t)TJIT_DCS_CFUNC_TAB_MASK);
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
        a64_lsl_ri(c, 1, A64_X12, A64_X12, 5);
        a64_mov_ri64(c, A64_X8, (uint64_t)(uintptr_t)&jrt->dcs_cfunc_tab[0]);

        tb_bind_label(c, cf_prb);
        a64_add_rr(c, 1, A64_X13, A64_X8, A64_X12);
        a64_ldr64(c, A64_X14, A64_X13, 0);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_hit);
        a64_cbz_lbl(c, 1, A64_X14, cf_miss);
        a64_add_ri(c, 0, A64_X12, A64_X12, 32);
        a64_mov_ri32(c, A64_X14, (int32_t)(TJIT_DCS_CFUNC_TAB_MASK * 32u));
        a64_and_rr(c, 0, A64_X12, A64_X12, A64_X14);
        a64_b_lbl(c, cf_prb);

        tb_bind_label(c, cf_hit);
        a64_ldr64(c, A64_X14, A64_X13, 8);
        a64_ldr64(c, A64_X15, A64_X13, 16);
        a64_b_lbl(c, cf_store);

        tb_bind_label(c, cf_miss);
        a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
        if (jrt->dcs_cf_generic_c) {
            int32_t cf_not_gen_ds = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
            a64_b_cond_lbl(c, A64_CC_NE, cf_not_gen_ds);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)jrt->dcs_cf_generic_c);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
            a64_b_lbl(c, cf_store);
            tb_bind_label(c, cf_not_gen_ds);
        } else {
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_gen);
        }
        a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic_magic);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_gen);
        a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_gen);
        a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f_f);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_gen);
        a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_constructor_or_func);
        a64_b_cond_lbl(c, A64_CC_NE, ds_slow);
        tb_bind_label(c, cf_gen);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)jrt->dcs_cf_reentrant_c);
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);

        tb_bind_label(c, cf_store);
        a64_cbz_lbl(c, 1, A64_X14, ds_slow);
        a64_mov_ri32(c, A64_X12, 1);
        a64_orr_rr(c, 1, A64_X11, A64_X11, A64_X12);
        a64_ldr64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
        a64_cmp_rr(c, 1, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cf_same_w0);
        a64_ldp64(c, A64_X12, A64_X13, A64_X4, 0);
        a64_stp64(c, A64_X12, A64_X13, A64_X4, 32);
        a64_ldp64(c, A64_X12, A64_X13, A64_X4, 16);
        a64_stp64(c, A64_X12, A64_X13, A64_X4, 48);
        tb_bind_label(c, cf_same_w0);
        a64_str64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, lane_entry));
        a64_str64(c, A64_X11, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
        a64_str64(c, A64_X15, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, target_jc));
        a64_cbz_lbl(c, 1, A64_X15, cf_ep2);
        a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)jrt->dcs_cf_direct_c);
        a64_cmp_rr(c, 1, A64_X14, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, cf_ep2);
        a64_mov_ri32(c, A64_X12, 1);
        a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, epoch));
        a64_b_lbl(c, cf_go);
        tb_bind_label(c, cf_ep2);
        a64_mov_ri32(c, A64_X12, 2);
        a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitT2DynCallWay, epoch));
        tb_bind_label(c, cf_go);
        a64_mov_rr(c, 1, A64_IP0, A64_X14);
        a64_br(c, A64_IP0);
    }

    tb_bind_label(c, ds_slow);
    if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5]))
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    else {
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    tb_bind_label(c, ds_skip);
    a64_movz(c, 1, A64_X4, 0, 0);
    if (tjit_ptr_in_arena_res(jrt, jrt->direct_call_stub))
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->direct_call_stub);
    else {
        a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)jrt->direct_call_stub);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_dyn_call_stub");
    if (rx)
        jrt->dyn_call_stub = rx;
    tb_free(&buf);
    return rx;
}

/* L1: Shared Cold/Ref Return & Exception Unwind Tail for AArch64 Folded Direct-Entry Frames.
 * Tail-branched (`B`) from per-function `folded_epilogue`:
 *   SP  = post-prologue 16B-aligned folded frame ([SP+0]=FP/LR, [SP+16]=X22/X23, [SP+32]=X24/X25),
 *   X19 = st (== SP + cst_off), X20 = ctx, W6 = FOLDED_FRAME.
 *   Any function-specific extra registers (X26..X28, D8..D15) were already restored before jumping here. */
static uint8_t *tjit_a64_ensure_folded_ret_tail_stub(TJitRuntime *jrt)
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
    int32_t fn_cold = tb_new_label(c), fn_done = tb_new_label(c);
    int32_t th_cold = tb_new_label(c), res_nom = tb_new_label(c);
    int32_t res_m = tb_new_label(c), res_dn = tb_new_label(c);
    int32_t exc_lbl = tb_new_label(c);

    a64_bti_c(c);
    a64_uxtw(c, A64_X6, A64_X6);
    a64_str64(c, A64_X6, A64_TJIT_ST, 200);

    a64_ldr32(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_cbnz_lbl(c, 0, A64_X12, exc_lbl);

    /* 1. Unlink lazy JSStackFrame if materialized (skip C close_var_refs when all var_refs == NULL) */
    a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_cbz_lbl(c, 1, A64_X12, sf_done);
    a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, var_ref_count));
    a64_cbz_lbl(c, 0, A64_X13, sf_unl);
    {
        int32_t vr_lp = tb_new_label(c), vr_call = tb_new_label(c);
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, var_refs));
        a64_cbz_lbl(c, 1, A64_X14, sf_unl);
        a64_sub_ri(c, 1, A64_X15, A64_X12, 64);
        a64_cmp_rr(c, 1, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, vr_call);
        tb_bind_label(c, vr_lp);
        a64_ldr64(c, A64_X15, A64_X14, 0);
        a64_cbnz_lbl(c, 1, A64_X15, vr_call);
        a64_add_ri(c, 1, A64_X14, A64_X14, 8);
        a64_subs_ri32(c, A64_X13, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, vr_lp);
        a64_b_lbl(c, sf_unl);
        tb_bind_label(c, vr_call);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X12);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_close_vrefs);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    }
    tb_bind_label(c, sf_unl);
    a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, prev_frame));
    a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
    tb_bind_label(c, sf_done);

    /* 2. Decref var_buf unless TJIT_FLAG_NO_REF_LOCALS */
    a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, vd_go);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_tbnz_lbl(c, A64_X12, 17, vd_done);
    tb_bind_label(c, vd_go);
    a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
    a64_cbz_lbl(c, 0, A64_X13, vd_done);
    a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
    a64_emit_stub_decref_loop(c, fvc_cold);
    tb_bind_label(c, vd_done);

    /* 3. Decref under-applied padded arg_buf if owned (byte [st + 165] == 0) and arg_buf != argv */
    {
        int32_t fpad_c = tb_new_label(c);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldrb(c, A64_X12, A64_TJIT_ST, 165);
        a64_cbnz_lbl(c, 0, A64_X12, pd_done);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
        a64_cmp_rr(c, 1, A64_X12, A64_X9);
        a64_b_cond_lbl(c, A64_CC_EQ, pd_done);
        a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cbz_lbl(c, 0, A64_X13, pd_done);
        a64_emit_stub_decref_loop(c, fpad_c);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_b_lbl(c, pd_done);

        tb_bind_label(c, fpad_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_mov_rr(c, 1, A64_X1, A64_X12);
        a64_mov_rr(c, 0, A64_X2, A64_X13);
        a64_call_abs(c, a64_free_vals_fn_addr(jrt));
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    }
    tb_bind_label(c, pd_done);

    /* 4. Decref caller argv, func_obj, this_obj respecting borrow bits (byte [st + 164]) */
    a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
    a64_cmp_ri(c, 0, A64_X2, 6);
    a64_b_cond_lbl(c, A64_CC_EQ, res_nom);
    a64_cmp_ri(c, 0, A64_X2, 15);
    a64_b_cond_lbl(c, A64_CC_EQ, res_m);

    a64_tbnz_lbl(c, A64_X2, 1, ad_done);
    a64_ldr32(c, A64_X13, A64_TJIT_ST, 160);
    a64_cbz_lbl(c, 0, A64_X13, ad_done);
    a64_mov_rr(c, 1, A64_X12, A64_X9);
    a64_emit_stub_decref_loop(c, fac_cold);
    tb_bind_label(c, ad_done);

    a64_tbnz_lbl(c, A64_X2, 2, fn_done);
    a64_ldr64(c, A64_X10, A64_X9, -16);
    a64_ldr32(c, A64_X5, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, fn_cold);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X10, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, fn_done);

    a64_tbz_lbl(c, A64_X2, 0, res_nom);
    a64_tbnz_lbl(c, A64_X2, 3, res_m);
    a64_ldp_jsval(c, A64_X14, A64_X15, A64_X9, -32);
    a64_cmn_ri(c, 0, A64_X15, 9);
    a64_b_cond_lbl(c, A64_CC_LO, res_m);
    a64_ldr32(c, A64_X5, A64_X14, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, th_cold);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X14, A64_QJS_REF_COUNT_OFF);

    tb_bind_label(c, res_m);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
    a64_b_lbl(c, res_dn);

    tb_bind_label(c, res_nom);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
    a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);

    tb_bind_label(c, res_dn);
    a64_ldr64(c, A64_X6, A64_TJIT_ST, 200);
    a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
    a64_ldp64(c, A64_X22, A64_X23, A64_SP, 16);
    a64_ldp64(c, A64_X24, A64_X25, A64_SP, 32);
    a64_ldr64(c, A64_TJIT_ST, A64_TJIT_ST, 184);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ext64(c, A64_SP, A64_SP, A64_X6, 0);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    tb_bind_label(c, fvc_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_b_lbl(c, vd_done);

    tb_bind_label(c, fac_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X12);
    a64_mov_rr(c, 0, A64_X2, A64_X13);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
    a64_b_lbl(c, ad_done);

    tb_bind_label(c, fn_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_sub_ri(c, 1, A64_X1, A64_X9, 16);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
    a64_b_lbl(c, fn_done);

    tb_bind_label(c, th_cold);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_sub_ri(c, 1, A64_X1, A64_X9, 32);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_b_lbl(c, res_m);

    tb_bind_label(c, exc_lbl);
    {
        int32_t nm = tb_new_label(c), npb = tb_new_label(c), sf_rdy = tb_new_label(c);
        a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LS, nm);
        a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldr32(c, A64_X1, A64_TJIT_ST, 160);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
        tb_bind_label(c, nm);

        a64_ldrb(c, A64_X12, A64_TJIT_ST, 165);
        a64_cbz_lbl(c, 0, A64_X12, npb);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbnz_lbl(c, 1, A64_X12, sf_rdy);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        tb_bind_label(c, sf_rdy);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
        tb_bind_label(c, npb);
    }
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
    a64_ldr64(c, A64_X1, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_unwind_exc);
    a64_ldr32(c, A64_X12, A64_TJIT_ST, 160);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_add_ext64(c, A64_TJIT_SP, A64_X9, A64_X12, 4);
    a64_ldr64(c, A64_X6, A64_TJIT_ST, 200);
    a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
    a64_ldp64(c, A64_X22, A64_X23, A64_SP, 16);
    a64_ldp64(c, A64_X24, A64_X25, A64_SP, 32);
    a64_ldr64(c, A64_TJIT_ST, A64_TJIT_ST, 184);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ext64(c, A64_SP, A64_SP, A64_X6, 0);
    a64_mov_ri32(c, A64_X0, 1);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_folded_ret_tail_stub");
    if (rx)
        jrt->folded_ret_tail_stub = rx;
    tb_free(&buf);
    return rx;
}

/* S1 & S4: AArch64 Complete Zero-Bailout Folded Return Epilogue with Fused ASM RC==1 Recycling.
 * Entry: SP = folded frame ([SP+0..15] = caller FP/LR), X19 = st, X20 = ctx,
 *        X22 = var_buf, X23 = arg_buf, W6 = fold_sz. */
static uint8_t *tjit_a64_ensure_folded_shared_epilogue_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->folded_shared_epilogue_stub)
        return jrt->folded_shared_epilogue_stub;
    uint8_t *ret_tail = tjit_a64_ensure_folded_ret_tail_stub(jrt);
    if (!ret_tail)
        return NULL;
    uint8_t *rec_st = tjit_a64_ensure_recycle_rc1_obj_stub(jrt);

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

    a64_bti_c(c);
    a64_uxtw(c, A64_X6, A64_X6);
    a64_ldr32(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_cbnz_lbl(c, 0, A64_X12, go_tail);
    {
        int32_t sf_ok = tb_new_label(c), sf_unl = tb_new_label(c), vr_lp = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbz_lbl(c, 1, A64_X12, sf_ok);
        a64_ldrh(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, var_ref_count));
        a64_cbz_lbl(c, 0, A64_X13, sf_unl);
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, var_refs));
        a64_cbz_lbl(c, 1, A64_X14, sf_unl);
        a64_sub_ri(c, 1, A64_X15, A64_X12, 64);
        a64_cmp_rr(c, 1, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, go_tail);
        tb_bind_label(c, vr_lp);
        a64_ldr64(c, A64_X15, A64_X14, 0);
        a64_cbnz_lbl(c, 1, A64_X15, go_tail);
        a64_add_ri(c, 1, A64_X14, A64_X14, 8);
        a64_subs_ri32(c, A64_X13, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, vr_lp);
        tb_bind_label(c, sf_unl);
        a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, prev_frame));
        a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
        tb_bind_label(c, sf_ok);
    }
    a64_str64(c, A64_X6, A64_TJIT_ST, 200);

    /* 1. Complete local var_buf teardown (0..64 locals) */
    a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, loc_go);
    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
    a64_tbnz_lbl(c, A64_X12, 17, loc_done);
    tb_bind_label(c, loc_go);
    a64_ldrh(c, A64_X2, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
    a64_cbz_lbl(c, 0, A64_X2, loc_done);
    int32_t loc_one = tb_new_label(c);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_LOC);
    tb_bind_label(c, loc_lp);
    a64_cmp_ri(c, 0, A64_X2, 2);
    a64_b_cond_lbl(c, A64_CC_LO, loc_one);
    a64_ldr32(c, A64_X4, A64_X1, 8);
    a64_ldr32(c, A64_X5, A64_X1, 24);
    a64_orr_rr(c, 0, A64_X5, A64_X5, A64_X4);
    a64_tbnz_lbl(c, A64_X5, 31, loc_one);
    a64_add_ri(c, 1, A64_X1, A64_X1, 32);
    a64_subs_ri32(c, A64_X2, A64_X2, 2);
    a64_b_cond_lbl(c, A64_CC_NE, loc_lp);
    a64_b_lbl(c, loc_done);
    tb_bind_label(c, loc_one);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
    a64_tbz_lbl(c, A64_X4, 31, loc_nx);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    {
        const TJitBitfieldLayout *bf_d = tjit_bf_layout();
        int32_t do_sub = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X5, 2);
        a64_b_cond_lbl(c, A64_CC_LT, loc_rc1);
        a64_b_cond_lbl(c, A64_CC_GT, do_sub);
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, do_sub);
        a64_ldrb(c, A64_IP0, A64_X3, (int64_t)bf_d->obj_tflags1_off);
        a64_tbnz_lbl(c, A64_IP0, bf_d->obj_tflags1_bit, loc_c);
        tb_bind_label(c, do_sub);
    }
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, loc_nx);
    a64_add_ri(c, 1, A64_X1, A64_X1, 16);
    a64_subs_ri32(c, A64_X2, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_NE, loc_lp);
    tb_bind_label(c, loc_done);

    /* 2. Owned under-applied pad_buf teardown */
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X12, A64_TJIT_ST, 165);
    a64_cbnz_lbl(c, 0, A64_X12, pad_done);
    a64_cmp_rr(c, 1, A64_TJIT_ARG, A64_X9);
    a64_b_cond_lbl(c, A64_CC_EQ, pad_done);
    a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldrh(c, A64_X2, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
    a64_cbz_lbl(c, 0, A64_X2, pad_done);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_ARG);
    tb_bind_label(c, pad_lp);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
    a64_tbz_lbl(c, A64_X4, 31, pad_nx);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, pad_rc1);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, pad_nx);
    a64_add_ri(c, 1, A64_X1, A64_X1, 16);
    a64_subs_ri32(c, A64_X2, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_NE, pad_lp);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    tb_bind_label(c, pad_done);

    /* 3. Unified 16-mode caller frame decref (W15 = call_mode) */
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    a64_cmp_ri(c, 0, A64_X15, 6);
    a64_b_cond_lbl(c, A64_CC_EQ, commit_nom);
    a64_cmp_ri(c, 0, A64_X15, 15);
    a64_b_cond_lbl(c, A64_CC_EQ, commit_m);

    a64_tbnz_lbl(c, A64_X15, 1, arg_done);
    a64_ldr32(c, A64_X2, A64_TJIT_ST, 160);
    a64_cbz_lbl(c, 0, A64_X2, arg_done);
    a64_mov_rr(c, 1, A64_X1, A64_X9);
    tb_bind_label(c, arg_lp);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
    a64_tbz_lbl(c, A64_X4, 31, arg_nx);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, arg_rc1);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, arg_nx);
    a64_add_ri(c, 1, A64_X1, A64_X1, 16);
    a64_subs_ri32(c, A64_X2, A64_X2, 1);
    a64_b_cond_lbl(c, A64_CC_NE, arg_lp);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    tb_bind_label(c, arg_done);

    a64_tbz_lbl(c, A64_X15, 0, th_done);
    a64_tbnz_lbl(c, A64_X15, 3, th_done);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X9, -32);
    a64_tbz_lbl(c, A64_X4, 31, th_done);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, th_rc1);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, th_done);

    a64_tbnz_lbl(c, A64_X15, 2, fn_done);
    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X9, -16);
    a64_tbz_lbl(c, A64_X4, 31, fn_done);
    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X5, 1);
    a64_b_cond_lbl(c, A64_CC_LE, fn_rc1);
    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, fn_done);

    a64_tbnz_lbl(c, A64_X15, 0, commit_m);

    tb_bind_label(c, commit_nom);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
    a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
    a64_b_lbl(c, ret_done);

    tb_bind_label(c, commit_m);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);

    tb_bind_label(c, ret_done);
    a64_ldr64(c, A64_X6, A64_TJIT_ST, 200);
    a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
    a64_ldp64(c, A64_X22, A64_X23, A64_SP, 16);
    a64_ldp64(c, A64_X24, A64_X25, A64_SP, 32);
    a64_ldr64(c, A64_TJIT_ST, A64_TJIT_ST, 184);
    a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_add_ext64(c, A64_SP, A64_SP, A64_X6, 0);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    /* Out-of-line RC == 1 handlers (recycle_rc1_obj_stub / recycle_rc1_str_stub preserve X0, X1, X2, X15!) */
    tb_bind_label(c, loc_rc1);
    if (rec_st) {
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, loc_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, loc_nx);
    }
    tb_bind_label(c, loc_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_b_lbl(c, loc_done);

    tb_bind_label(c, pad_rc1);
    if (rec_st) {
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, pad_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, pad_nx);
    }
    tb_bind_label(c, pad_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_b_lbl(c, pad_done);

    tb_bind_label(c, arg_rc1);
    if (rec_st) {
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, arg_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, arg_nx);
    }
    tb_bind_label(c, arg_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    a64_b_lbl(c, arg_done);

    tb_bind_label(c, th_rc1);
    if (rec_st) {
        int32_t th_ok = tb_new_label(c);
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, th_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, th_ok);
        a64_b_lbl(c, th_c);
        tb_bind_label(c, th_ok);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
        a64_b_lbl(c, th_done);
    }
    tb_bind_label(c, th_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_sub_ri(c, 1, A64_X1, A64_X9, 32);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    a64_b_lbl(c, th_done);

    tb_bind_label(c, fn_rc1);
    if (rec_st) {
        int32_t fn_ok = tb_new_label(c);
        a64_cmn_ri(c, 0, A64_X4, 1);
        a64_b_cond_lbl(c, A64_CC_NE, fn_c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_stub_ptr(c, jrt, rec_st);
        a64_cbnz_lbl(c, 0, A64_X3, fn_ok);
        a64_b_lbl(c, fn_c);
        tb_bind_label(c, fn_ok);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
        a64_b_lbl(c, fn_done);
    }
    tb_bind_label(c, fn_c);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_sub_ri(c, 1, A64_X1, A64_X9, 16);
    a64_mov_ri32(c, A64_X2, 1);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_vals);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
    a64_ldrb(c, A64_X15, A64_TJIT_ST, 164);
    a64_b_lbl(c, fn_done);

    tb_bind_label(c, go_tail);
    if (tjit_ptr_in_arena_res(jrt, ret_tail)) {
        a64_b_ext(c, (uint64_t)(uintptr_t)ret_tail);
    } else {
        a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)ret_tail);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_folded_shared_epilogue_stub");
    if (rx)
        jrt->folded_shared_epilogue_stub = rx;
    tb_free(&buf);
    return rx;
}

/* M2 & S1: AArch64 4 Size-Class Bucketed Shared Folded-Prologue Stubs (`jrt->folded_prologues[0..3]`). */
static uint8_t *tjit_a64_ensure_folded_prologues(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->folded_prologues[0])
        return jrt->folded_prologues[0];
    if (!tjit_a64_ensure_direct_call_stub(jrt) ||
        !tjit_a64_ensure_folded_shared_epilogue_stub(jrt) || !jrt->dcs_lanes[5])
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t bkt_lbls[4];
    int32_t stk_ovf_lbl = tb_new_label(c);

    for (int bkt = 0; bkt < 4; bkt++) {
        int32_t stk_off = 0, pad_off = 0, var_off = 0, cst_off = 0, fold_sz = 0;
        tjit_folded_bucket_layout(bkt, 64, 208, &stk_off, &pad_off, &var_off, &cst_off, &fold_sz);
        int32_t stk_margin = ((fold_sz + 1024 + 511) & ~511) * TJIT_STACK_MARGIN_SCALE;
        if (stk_margin < 1536 * TJIT_STACK_MARGIN_SCALE)
            stk_margin = 1536 * TJIT_STACK_MARGIN_SCALE;

        bkt_lbls[bkt] = tb_new_label(c);
        int32_t under_lbl = tb_new_label(c);
        int32_t args_ok_lbl = tb_new_label(c);
        int32_t v_done_lbl = tb_new_label(c);

        tb_bind_label(c, bkt_lbls[bkt]);
        a64_bti_c(c);
#ifdef QJS_DEBUGGER
        {
            int32_t f_dok = tb_new_label(c);
            a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
            a64_cbz_lbl(c, 1, A64_X12, f_dok);
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
            a64_cbnz_lbl(c, 1, A64_X13, stk_ovf_lbl);
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
            a64_cbz_lbl(c, 1, A64_X13, f_dok);
            a64_ldrb(c, A64_X13, A64_X12,
                     (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
            a64_cbnz_lbl(c, 0, A64_X13, stk_ovf_lbl);
            tb_bind_label(c, f_dok);
        }
#endif
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
        a64_mov_ri32(c, A64_X13, stk_margin);
        a64_add_rr(c, 1, A64_X12, A64_X12, A64_X13);
        a64_mov_sp(c, A64_X13, A64_SP);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, stk_ovf_lbl);
        a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, stk_ovf_lbl);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

        a64_sub_ri(c, 1, A64_SP, A64_SP, fold_sz);
        a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_stp64(c, A64_X22, A64_X23, A64_SP, 16);
        a64_stp64(c, A64_X24, A64_X25, A64_SP, 32);
        a64_str64(c, A64_X26, A64_SP, 48);

        a64_mov_rr(c, 1, A64_X13, A64_TJIT_ST);
        a64_add_ri(c, 1, A64_TJIT_ST, A64_SP, cst_off);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
        a64_add_ri(c, 1, A64_TJIT_LOC, A64_SP, var_off);
        a64_mov_rr(c, 1, A64_TJIT_ARG, A64_X9);
        a64_ldr64(c, A64_TJIT_BC, A64_X11, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        a64_ldr64(c, A64_TJIT_CPOOL, A64_X11, (int64_t)offsetof(JSFunctionBytecode, cpool));
        a64_mov_rr(c, 1, A64_X26, A64_X11);

        a64_str32(c, A64_X1, A64_TJIT_ST, 160);
        a64_str32(c, A64_X2, A64_TJIT_ST, 164);
        a64_stp64(c, A64_X13, A64_X5, A64_TJIT_ST, 184);
        a64_mov_sp(c, A64_X12, A64_SP);
        a64_mvn_rr(c, 1, A64_X12, A64_X12);
        a64_str64(c, A64_X12, A64_TJIT_ST, 200);

        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
        {
            int32_t th_u = tb_new_label(c), th_dn = tb_new_label(c);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
            a64_tbz_lbl(c, A64_X12, 6, th_u);
            a64_tbz_lbl(c, A64_X2, 0, th_u);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
            a64_b_lbl(c, th_dn);
            tb_bind_label(c, th_u);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
            tb_bind_label(c, th_dn);
        }

        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_cbz_lbl(c, 0, A64_X13, v_done_lbl);
        if (bkt == 0) {
            for (int k = 0; k < 4; k++) {
                a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_LOC, k * 16);
                if (k < 3) {
                    a64_cmp_ri(c, 0, A64_X13, k + 1);
                    a64_b_cond_lbl(c, A64_CC_EQ, v_done_lbl);
                }
            }
        } else {
            a64_mov_rr(c, 1, A64_X12, A64_TJIT_LOC);
            a64_emit_var_init_2x(c, A64_X12, A64_X13, A64_X14, v_done_lbl);
        }
        tb_bind_label(c, v_done_lbl);

        a64_ldrh(c, A64_X15, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X15);
        a64_b_cond_lbl(c, A64_CC_LO, under_lbl);
        tb_bind_label(c, args_ok_lbl);

        a64_stp64(c, A64_TJIT_CTX, A64_X11, A64_TJIT_ST, (int32_t)offsetof(TJitState, ctx));
        a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_stp64(c, A64_TJIT_LOC, A64_TJIT_ARG, A64_TJIT_ST,
                  (int32_t)offsetof(TJitState, var_buf));
        a64_stp64(c, A64_TJIT_SP, A64_XZR, A64_TJIT_ST, (int32_t)offsetof(TJitState, sp));
        a64_ldr64(c, A64_X15, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
        a64_stp64(c, A64_TJIT_CPOOL, A64_X15, A64_TJIT_ST, (int32_t)offsetof(TJitState, cpool));
        a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X10, A64_X13, A64_TJIT_ST, (int32_t)offsetof(TJitState, func_obj));
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST, (int32_t)offsetof(TJitState, new_target));
        a64_str64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_str32(c, A64_X1, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
        a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));

        a64_ldrh(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, body_entry_off));
        a64_ldr64(c, A64_IP0, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_add_rr(c, 1, A64_IP0, A64_IP0, A64_X12);
        a64_br(c, A64_IP0);

        /* Out-of-line under-applied argument padding (zero-dup when TJIT_FLAG_NO_PUT_ARG; W15 = arg_count, X14 = JS_TAG_UNDEFINED) */
        {
            int32_t up_bor = tb_new_label(c), up_bcp = tb_new_label(c);
            int32_t up_cp = tb_new_label(c), up_pd = tb_new_label(c), up_pl = tb_new_label(c);
            tb_bind_label(c, under_lbl);
            a64_add_ri(c, 1, A64_TJIT_ARG, A64_SP, pad_off);
            a64_mov_rr(c, 1, A64_X6, A64_TJIT_ARG);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
            a64_tbnz_lbl(c, A64_X12, 4, up_bor); /* TJIT_FLAG_NO_PUT_ARG == 16 */
            a64_cbz_lbl(c, 0, A64_X1, up_pd);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            a64_mov_rr(c, 0, A64_X12, A64_X1);
            tb_bind_label(c, up_cp);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, up_cp);
            a64_b_lbl(c, up_pd);

            tb_bind_label(c, up_bor);
            a64_mov_ri32(c, A64_X12, 1);
            a64_strb(c, A64_X12, A64_TJIT_ST, 165);
            a64_cbz_lbl(c, 0, A64_X1, up_pd);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            a64_mov_rr(c, 0, A64_X12, A64_X1);
            tb_bind_label(c, up_bcp);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, up_bcp);

            tb_bind_label(c, up_pd);
            a64_sub_rr(c, 0, A64_X12, A64_X15, A64_X1);
            tb_bind_label(c, up_pl);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_X6, 0);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, up_pl);
            a64_b_lbl(c, args_ok_lbl);
        }
    }

    tb_bind_label(c, stk_ovf_lbl);
    if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5])) {
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    } else {
        a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_folded_prologues_stub");
    if (rx) {
        for (int bkt = 0; bkt < 4; bkt++)
            jrt->folded_prologues[bkt] = rx + buf.labels[bkt_lbls[bkt]];
    }
    tb_free(&buf);
    return rx;
}

/* ============================================================================
 * 5. Shared Native Constructor IC Trampoline (`OP_call_constructor`)
 *    Inputs:
 *      W1  = uint32_t argc
 *      X2  = TJitCtorCache *cache (or NULL)
 *      W3  = uint32_t pos (caller bytecode offset)
 *      X19 = caller TJitState *st, X20 = JSContext *ctx, X21 = caller sp, X25 = caller bc
 *    Outputs:
 *      W0 = 0 (completed, result object at call_argv[-2], X21 = call_argv - 16)
 *      W0 = 1 (exception thrown)
 * ============================================================================ */
