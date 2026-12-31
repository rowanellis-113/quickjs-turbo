/* QuickJS-Turbo x86-64 TJIT Call Stubs (Part B) */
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
