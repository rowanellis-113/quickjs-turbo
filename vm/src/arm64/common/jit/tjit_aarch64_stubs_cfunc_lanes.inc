/* QuickJS-Turbo AArch64 Stubs: Direct Call & CFunc Fast Lanes */
static uint8_t *tjit_a64_ensure_direct_call_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->direct_call_stub)
        return jrt->direct_call_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t lane_tiny_nothis = tb_new_label(c);
    int32_t lane_tiny_this = tb_new_label(c);
    int32_t lane_tiny_nr_nothis = tb_new_label(c);
    int32_t lane_tiny_nr_this = tb_new_label(c);
    int32_t lane_compact = tb_new_label(c);
    int32_t lane_general = tb_new_label(c);
    int32_t lane_fclosure = tb_new_label(c);
    int32_t non_bc_lbl = tb_new_label(c);
    int32_t dcs_t2_cd_lbl = tb_new_label(c);
    int32_t dcs_go_lbl = tb_new_label(c);
    int32_t dcs_bmat_lbl = tb_new_label(c);
    int32_t slow_lbl = tb_new_label(c);
    int32_t cf_h_direct_c = tb_new_label(c);
    int32_t cf_h_reentrant_c = tb_new_label(c);
    int32_t cf_h_generic_c = tb_new_label(c);
    int32_t do_cfunc_lbl = tb_new_label(c);
    int32_t cf_h_pop = tb_new_label(c);
    int32_t cf_h_push = tb_new_label(c);
    int32_t cf_h_imul = tb_new_label(c);
    int32_t cf_h_clz32 = tb_new_label(c);
    int32_t cf_h_minmax = tb_new_label(c);
    int32_t cf_h_is_array = tb_new_label(c);
    int32_t cf_h_pow2 = tb_new_label(c);
    int32_t cf_h_math_i32 = tb_new_label(c);
    int32_t cf_h_num_pred = tb_new_label(c);
    int32_t cf_h_math_abs = tb_new_label(c);
    int32_t cf_h_math_sqrt = tb_new_label(c);
    int32_t cf_h_charcodeat = tb_new_label(c);
    int32_t cf_h_fromcharcode = tb_new_label(c);
    int32_t cf_h_charat = tb_new_label(c);
    int32_t cf_h_fncall = tb_new_label(c);

    a64_bti_c(c);
    a64_uxtw(c, A64_X9, A64_X1);
    a64_lsl_ri(c, 1, A64_X9, A64_X9, 4);
    a64_sub_rr(c, 1, A64_X9, A64_TJIT_SP, A64_X9);
    a64_uxtw(c, A64_X5, A64_X3);
    a64_add_rr(c, 1, A64_X5, A64_TJIT_BC, A64_X5);

#ifdef QJS_DEBUGGER
    {
        int32_t dbg_ok = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
        a64_cbz_lbl(c, 1, A64_X12, dbg_ok);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
        a64_cbnz_lbl(c, 1, A64_X13, slow_lbl);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
        a64_cbz_lbl(c, 1, A64_X13, dbg_ok);
        a64_ldrb(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
        a64_cbnz_lbl(c, 0, A64_X13, slow_lbl);
        tb_bind_label(c, dbg_ok);
    }
#endif

    a64_ldp_jsval(c, A64_X10, A64_X6, A64_X9, -16);
    a64_cmn_ri(c, 0, A64_X6, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_ldrh(c, A64_X7, A64_X10, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, non_bc_lbl);

    a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));

    {
        int32_t cic_done = tb_new_label(c);
        int32_t cic_reset = tb_new_label(c);
        int32_t cic_poly = tb_new_label(c);
        int32_t cic_add = tb_new_label(c);
        int32_t cic_h1 = tb_new_label(c);
        int32_t cic_h2 = tb_new_label(c);
        int32_t cic_h3 = tb_new_label(c);

        a64_cbz_lbl(c, 1, A64_X4, cic_done);
        a64_ldrb(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
        a64_cbnz_lbl(c, 0, A64_X12, cic_done);

        a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
        a64_ldr64(c, A64_X12, A64_X12, 0);
        a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, cic_reset);

        a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 0);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_NE, cic_poly);
        a64_ldr32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 0);
        a64_cmp_ri(c, 0, A64_X14, 1024);
        a64_b_cond_lbl(c, A64_CC_HS, cic_done);
        a64_add_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 0);
        a64_b_lbl(c, cic_done);

        tb_bind_label(c, cic_poly);
        a64_ldrb(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
        a64_cmp_ri(c, 0, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_LS, cic_add);
        a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 8);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_h1);
        a64_cmp_ri(c, 0, A64_X13, 2);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_add);
        a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 16);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_h2);
        a64_cmp_ri(c, 0, A64_X13, 3);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_add);
        a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 24);
        a64_cmp_rr(c, 1, A64_X14, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, cic_h3);
        a64_mov_ri32(c, A64_X14, 1);
        a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
        a64_b_lbl(c, cic_done);

#define A64_EMIT_CIC_HIT(lbl, off)                                                                 \
    tb_bind_label(c, lbl);                                                                         \
    a64_ldr32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + (off));                \
    a64_cmp_ri(c, 0, A64_X14, 1024);                                                               \
    a64_b_cond_lbl(c, A64_CC_HS, cic_done);                                                        \
    a64_add_ri(c, 0, A64_X14, A64_X14, 1);                                                         \
    a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + (off));                \
    a64_b_lbl(c, cic_done)
        A64_EMIT_CIC_HIT(cic_h1, 4);
        A64_EMIT_CIC_HIT(cic_h2, 8);
        A64_EMIT_CIC_HIT(cic_h3, 12);
#undef A64_EMIT_CIC_HIT

        tb_bind_label(c, cic_reset);
        a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
        a64_str64(c, A64_X11, A64_X4, (int64_t)offsetof(TJitCallICSite, targets));
        a64_mov_ri32(c, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits));
        a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
        a64_strb(c, A64_XZR, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
        a64_strb(c, A64_XZR, A64_X4, (int64_t)offsetof(TJitCallICSite, non_bc_seen));
        a64_b_lbl(c, cic_done);

        tb_bind_label(c, cic_add);
        a64_add_ri(c, 0, A64_X14, A64_X13, 1);
        a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
        a64_add_ext64(c, A64_X14, A64_X4, A64_X13, 3);
        a64_str64(c, A64_X11, A64_X14, (int64_t)offsetof(TJitCallICSite, targets));
        a64_add_ext64(c, A64_X14, A64_X4, A64_X13, 2);
        a64_mov_ri32(c, A64_X15, 1);
        a64_str32(c, A64_X15, A64_X14, (int64_t)offsetof(TJitCallICSite, hits));

        tb_bind_label(c, cic_done);
    }

    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X8, slow_lbl);
    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
    a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    {
        int32_t b_ok = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X2, 1);
        a64_b_cond_lbl(c, A64_CC_LS, b_ok);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbnz_lbl(c, A64_X12, 20, b_ok); /* TJIT_FLAG_BORROW_DCS */
        a64_emit_materialize_borrowed_asm(c, 1);
        tb_bind_label(c, b_ok);
    }
    tb_bind_label(c, dcs_go_lbl);
    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, fast_call_entry));
    a64_cbz_lbl(c, 1, A64_X15, slow_lbl);
    a64_mov_rr(c, 1, A64_IP0, A64_X15);
    a64_br(c, A64_IP0);

    /* Lanes 0, 1 (Ref-Locals) & Lanes 6, 7 (NO_REF_LOCALS): 576B Zero-JSStackFrame Thin-Tiny (+lazy var_refs[8]) */
    {
        const int32_t TINY_FRAME = 576;
        const int32_t T_STK = 16, T_VAR = 144, T_CST = 368;
        int32_t tiny_common = tb_new_label(c);
        int32_t tiny_nr_common = tb_new_label(c);
        int32_t tl_v0 = tb_new_label(c);
        int32_t tl_nr_v0 = tb_new_label(c);

#define A64_EMIT_TINY_HDR(lbl, uses_th, comm_lbl)                                                  \
    tb_bind_label(c, lbl);                                                                         \
    a64_bti_c(c);                                                                                  \
    a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));               \
    a64_cmp_rr(c, 0, A64_X1, A64_X12);                                                             \
    a64_b_cond_lbl(c, A64_CC_LO, lane_general);                                                    \
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));                         \
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));                     \
    a64_add_ri(c, 1, A64_X12, A64_X12, 1536 * TJIT_STACK_MARGIN_SCALE);                            \
    a64_mov_sp(c, A64_X13, A64_SP);                                                                \
    a64_cmp_rr(c, 1, A64_X13, A64_X12);                                                            \
    a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);                                                        \
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));          \
    a64_subs_ri32(c, A64_X12, A64_X12, 1);                                                         \
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);                                                        \
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));          \
    a64_sub_ri(c, 1, A64_SP, A64_SP, TINY_FRAME);                                                  \
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);                                                       \
    a64_mov_sp(c, A64_FP, A64_SP);                                                                 \
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);                                                    \
    if (!(uses_th)) {                                                                              \
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,                                                 \
                      T_CST + (int32_t)offsetof(TJitState, this_obj));                             \
        a64_b_lbl(c, comm_lbl);                                                                    \
    } else {                                                                                       \
        int32_t th_u = tb_new_label(c);                                                            \
        a64_tbz_lbl(c, A64_X2, 0, th_u);                                                           \
        a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);                                           \
        a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,                                                 \
                      T_CST + (int32_t)offsetof(TJitState, this_obj));                             \
        a64_b_lbl(c, comm_lbl);                                                                    \
        tb_bind_label(c, th_u);                                                                    \
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,                                                 \
                      T_CST + (int32_t)offsetof(TJitState, this_obj));                             \
        if ((comm_lbl) != tiny_common)                                                             \
            a64_b_lbl(c, comm_lbl);                                                                \
    }

        A64_EMIT_TINY_HDR(lane_tiny_nothis, 0, tiny_common)
        A64_EMIT_TINY_HDR(lane_tiny_this, 1, tiny_common)

        tb_bind_label(c, tiny_common);
        a64_str32(c, A64_X1, A64_SP, T_CST + 160);
        a64_str32(c, A64_X2, A64_SP, T_CST + 164);
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_str32(c, A64_X13, A64_SP, T_CST + 168);
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, T_CST + 176);
        a64_str64(c, A64_X5, A64_SP, T_CST + 192);
        a64_cbz_lbl(c, 0, A64_X13, tl_v0);
        for (int k = 0; k < 4; k++) {
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, T_VAR + k * 16);
            if (k < 3) {
                a64_cmp_ri(c, 0, A64_X13, k + 1);
                a64_b_cond_lbl(c, A64_CC_EQ, tl_v0);
            }
        }
        tb_bind_label(c, tl_v0);
        a64_str64(c, A64_XZR, A64_SP, T_CST + (int64_t)offsetof(TJitState, sf));
        a64_add_ri(c, 1, A64_X12, A64_SP, T_VAR);
        a64_stp64(c, A64_X12, A64_X9, A64_SP, T_CST + (int32_t)offsetof(TJitState, var_buf));
        a64_emit_populate_cst_core(c, T_CST, T_STK, 1);
        a64_add_ri(c, 1, A64_X0, A64_SP, T_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);
        a64_emit_dcs_epilogue_ex(c, jrt, TINY_FRAME, T_STK, T_VAR, T_CST, 0, 0, 0);

        A64_EMIT_TINY_HDR(lane_tiny_nr_nothis, 0, tiny_nr_common)
        A64_EMIT_TINY_HDR(lane_tiny_nr_this, 1, tiny_nr_common)
#undef A64_EMIT_TINY_HDR

        tb_bind_label(c, tiny_nr_common);
        a64_str32(c, A64_X1, A64_SP, T_CST + 160);
        a64_str32(c, A64_X2, A64_SP, T_CST + 164);
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, T_CST + 176);
        a64_str64(c, A64_X5, A64_SP, T_CST + 192);
        a64_cbz_lbl(c, 0, A64_X13, tl_nr_v0);
        for (int k = 0; k < 4; k++) {
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, T_VAR + k * 16);
            if (k < 3) {
                a64_cmp_ri(c, 0, A64_X13, k + 1);
                a64_b_cond_lbl(c, A64_CC_EQ, tl_nr_v0);
            }
        }
        tb_bind_label(c, tl_nr_v0);
        a64_str64(c, A64_XZR, A64_SP, T_CST + (int64_t)offsetof(TJitState, sf));
        a64_add_ri(c, 1, A64_X12, A64_SP, T_VAR);
        a64_stp64(c, A64_X12, A64_X9, A64_SP, T_CST + (int32_t)offsetof(TJitState, var_buf));
        a64_emit_populate_cst_core(c, T_CST, T_STK, 1);
        a64_add_ri(c, 1, A64_X0, A64_SP, T_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);
        a64_emit_dcs_epilogue_ex(c, jrt, TINY_FRAME, T_STK, T_VAR, T_CST, 0, 0, 1);
    }

    /* Lane 2: 960B Zero-JSStackFrame Thin-Compact (+lazy var_refs[8]) */
    {
        const int32_t CMP_FRAME = 960;
        const int32_t C_STK = 16, C_VAR = 272, C_CST = 688;
        int32_t c_slots_done = tb_new_label(c);
        int32_t c_has_ref = tb_new_label(c);
        int32_t c_ndec_ok = tb_new_label(c);

        tb_bind_label(c, lane_compact);
        a64_bti_c(c);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, lane_general);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
        a64_add_ri(c, 1, A64_X12, A64_X12, 2048 * TJIT_STACK_MARGIN_SCALE);
        a64_mov_sp(c, A64_X13, A64_SP);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
        a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

        a64_sub_ri(c, 1, A64_SP, A64_SP, CMP_FRAME);
        a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);

        a64_str32(c, A64_X1, A64_SP, C_CST + 160);
        a64_str32(c, A64_X2, A64_SP, C_CST + 164);
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, C_CST + 176);
        a64_str64(c, A64_X5, A64_SP, C_CST + 192);
        a64_str64(c, A64_XZR, A64_SP, C_CST + (int64_t)offsetof(TJitState, sf));

        {
            int32_t th_u = tb_new_label(c), th_ok = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, th_u);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                          C_CST + (int32_t)offsetof(TJitState, this_obj));
            a64_b_lbl(c, th_ok);
            tb_bind_label(c, th_u);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                          C_CST + (int32_t)offsetof(TJitState, this_obj));
            tb_bind_label(c, th_ok);
        }

        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_ldr32(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X15, 17, c_has_ref);
        a64_str32(c, A64_XZR, A64_SP, C_CST + 168);
        a64_b_lbl(c, c_ndec_ok);
        tb_bind_label(c, c_has_ref);
        a64_str32(c, A64_X13, A64_SP, C_CST + 168);
        tb_bind_label(c, c_ndec_ok);

        a64_add_ri(c, 1, A64_X6, A64_SP, C_VAR);
        a64_stp64(c, A64_X6, A64_X9, A64_SP, C_CST + (int32_t)offsetof(TJitState, var_buf));
        a64_emit_var_init_2x(c, A64_X6, A64_X13, A64_X14, c_slots_done);
        tb_bind_label(c, c_slots_done);

        a64_emit_populate_cst_core(c, C_CST, C_STK, 1);
        a64_add_ri(c, 1, A64_X0, A64_SP, C_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);
        a64_emit_dcs_epilogue(c, jrt, CMP_FRAME, C_STK, C_VAR, C_CST, 0, 0);
    }

    /* Lane 3: 1968B Zero-JSStackFrame Thin-General (+lazy var_refs[8]) */
    {
        const int32_t GEN_FRAME = 1968;
        const int32_t G_STK = 16, G_VAR = 528, G_CST = 1712;
        int32_t g_under_chk = tb_new_label(c);
        int32_t g_frame_ok = tb_new_label(c);
        int32_t g_under_init = tb_new_label(c);
        int32_t g_slots_done = tb_new_label(c);
        int32_t g_has_ref = tb_new_label(c);
        int32_t g_ndec_ok = tb_new_label(c);

        tb_bind_label(c, lane_general);
        a64_bti_c(c);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, g_under_chk);
        a64_b_lbl(c, g_frame_ok);

        tb_bind_label(c, g_under_chk);
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_add_rr(c, 0, A64_X13, A64_X13, A64_X12);
        a64_cmp_ri(c, 0, A64_X13, 64);
        a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);

        tb_bind_label(c, g_frame_ok);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
        a64_add_ri(c, 1, A64_X12, A64_X12, 3584 * TJIT_STACK_MARGIN_SCALE);
        a64_mov_sp(c, A64_X13, A64_SP);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
        a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

        a64_sub_ri(c, 1, A64_SP, A64_SP, GEN_FRAME);
        a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);

        a64_str32(c, A64_X1, A64_SP, G_CST + 160);
        a64_str32(c, A64_X2, A64_SP, G_CST + 164);
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, G_CST + 176);
        a64_str64(c, A64_X5, A64_SP, G_CST + 192);
        a64_str64(c, A64_XZR, A64_SP, G_CST + (int64_t)offsetof(TJitState, sf));

        {
            int32_t th_u = tb_new_label(c), th_ok = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, th_u);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                          G_CST + (int32_t)offsetof(TJitState, this_obj));
            a64_b_lbl(c, th_ok);
            tb_bind_label(c, th_u);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                          G_CST + (int32_t)offsetof(TJitState, this_obj));
            tb_bind_label(c, th_ok);
        }

        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, g_under_init);

        a64_ldr32(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X15, 17, g_has_ref);
        a64_str32(c, A64_XZR, A64_SP, G_CST + 168);
        a64_b_lbl(c, g_ndec_ok);
        tb_bind_label(c, g_has_ref);
        a64_str32(c, A64_X13, A64_SP, G_CST + 168);
        tb_bind_label(c, g_ndec_ok);

        a64_add_ri(c, 1, A64_X6, A64_SP, G_VAR);
        a64_str64(c, A64_X6, A64_SP, G_CST + (int64_t)offsetof(TJitState, var_buf));
        a64_str64(c, A64_X9, A64_SP, G_CST + (int64_t)offsetof(TJitState, arg_buf));
        a64_emit_var_init_2x(c, A64_X6, A64_X13, A64_X14, g_slots_done);
        a64_b_lbl(c, g_slots_done);

        tb_bind_label(c, g_under_init);
        {
            int32_t cp_pad_lbl = tb_new_label(c);
            int32_t cp_lp_lbl = tb_new_label(c);

            a64_add_rr(c, 0, A64_X15, A64_X12, A64_X13);
            a64_str32(c, A64_X15, A64_SP, G_CST + 168);
            a64_add_ri(c, 1, A64_X6, A64_SP, G_VAR);
            a64_str64(c, A64_X6, A64_SP, G_CST + (int64_t)offsetof(TJitState, arg_buf));
            a64_add_ext64(c, A64_X7, A64_X6, A64_X12, 4);
            a64_str64(c, A64_X7, A64_SP, G_CST + (int64_t)offsetof(TJitState, var_buf));

            a64_sub_rr(c, 0, A64_X15, A64_X15, A64_X1);
            a64_mov_rr(c, 0, A64_X12, A64_X1);
            a64_cbz_lbl(c, 0, A64_X12, cp_pad_lbl);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            tb_bind_label(c, cp_lp_lbl);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cp_lp_lbl);

            tb_bind_label(c, cp_pad_lbl);
            a64_emit_var_init_2x(c, A64_X6, A64_X15, A64_X14, g_slots_done);
        }

        tb_bind_label(c, g_slots_done);
        a64_emit_populate_cst_core(c, G_CST, G_STK, 1);

        a64_add_ri(c, 1, A64_X0, A64_SP, G_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);

        a64_emit_dcs_epilogue(c, jrt, GEN_FRAME, G_STK, G_VAR, G_CST, 0, 0);
    }

    /* Lane 4: 1840B Eager-JSStackFrame Closure-Creating Lane (TJIT_FLAG_HAS_FCLOSURE) */
    {
        const int32_t FC_FRAME = 1840;
        const int32_t F_STK = 16, F_VAR = 400, F_VREF = 1424, F_SF = 1488, F_CST = 1584;
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t f_under_chk = tb_new_label(c);
        int32_t f_frame_ok = tb_new_label(c);
        int32_t f_under_init = tb_new_label(c);
        int32_t f_slots_done = tb_new_label(c);
        int32_t f_has_ref = tb_new_label(c);
        int32_t f_ndec_ok = tb_new_label(c);

        tb_bind_label(c, lane_fclosure);
        a64_bti_c(c);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, f_under_chk);
        a64_b_lbl(c, f_frame_ok);

        tb_bind_label(c, f_under_chk);
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_add_rr(c, 0, A64_X13, A64_X13, A64_X12);
        a64_cmp_ri(c, 0, A64_X13, 64);
        a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);

        tb_bind_label(c, f_frame_ok);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
        a64_add_ri(c, 1, A64_X12, A64_X12, 3584 * TJIT_STACK_MARGIN_SCALE);
        a64_mov_sp(c, A64_X13, A64_SP);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
        a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

        a64_sub_ri(c, 1, A64_SP, A64_SP, FC_FRAME);
        a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
        a64_mov_sp(c, A64_FP, A64_SP);

        a64_str32(c, A64_X1, A64_SP, F_CST + 160);
        a64_str32(c, A64_X2, A64_SP, F_CST + 164);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_ref_count));
        a64_str32(c, A64_X12, A64_SP, F_CST + 172);
        a64_stp64(c, A64_X9, A64_TJIT_ST, A64_SP, F_CST + 176);
        a64_str64(c, A64_X5, A64_SP, F_CST + 192);
        a64_stp64(c, A64_X10, A64_X11, A64_SP, F_CST + 200);
        a64_str64(c, A64_X8, A64_SP, F_CST + 216);

        {
            int32_t csf_ok = tb_new_label(c);
            a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
            a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbnz_lbl(c, 1, A64_X13, csf_ok);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
            a64_ldr32(c, A64_X1, A64_SP, F_CST + 160);
            a64_ldr32(c, A64_X2, A64_SP, F_CST + 164);
            a64_ldr64(c, A64_X9, A64_SP, F_CST + 176);
            a64_ldr64(c, A64_X5, A64_SP, F_CST + 192);
            a64_ldp64(c, A64_X10, A64_X11, A64_SP, F_CST + 200);
            a64_ldr64(c, A64_X8, A64_SP, F_CST + 216);
            a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            tb_bind_label(c, csf_ok);
            a64_add_ri(c, 1, A64_X14, A64_X5, 1);
            a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSStackFrame, cur_pc));
        }

        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
        {
            int32_t th_u = tb_new_label(c), th_ok = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, th_u);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_SP,
                          F_CST + (int32_t)offsetof(TJitState, this_obj));
            a64_b_lbl(c, th_ok);
            tb_bind_label(c, th_u);
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP,
                          F_CST + (int32_t)offsetof(TJitState, this_obj));
            tb_bind_label(c, th_ok);
        }

        for (int k = 0; k < 4; k++)
            a64_stp64(c, A64_XZR, A64_XZR, A64_SP, F_VREF + k * 16);

        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, var_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_LO, f_under_init);

        a64_ldr32(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, flags));
        a64_tbz_lbl(c, A64_X15, 17, f_has_ref);
        a64_str32(c, A64_XZR, A64_SP, F_CST + 168);
        a64_b_lbl(c, f_ndec_ok);
        tb_bind_label(c, f_has_ref);
        a64_str32(c, A64_X13, A64_SP, F_CST + 168);
        tb_bind_label(c, f_ndec_ok);

        a64_add_ri(c, 1, A64_X6, A64_SP, F_VAR);
        a64_str64(c, A64_X6, A64_SP, F_CST + (int64_t)offsetof(TJitState, var_buf));
        a64_str64(c, A64_X9, A64_SP, F_CST + (int64_t)offsetof(TJitState, arg_buf));
        a64_str64(c, A64_X6, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, var_buf));
        a64_str64(c, A64_X9, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, arg_buf));
        a64_strh(c, A64_X1, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, arg_count));
        a64_emit_var_init_2x(c, A64_X6, A64_X13, A64_X14, f_slots_done);
        a64_b_lbl(c, f_slots_done);

        tb_bind_label(c, f_under_init);
        {
            int32_t cp_pad_lbl = tb_new_label(c);
            int32_t cp_lp_lbl = tb_new_label(c);

            a64_add_rr(c, 0, A64_X15, A64_X12, A64_X13);
            a64_str32(c, A64_X15, A64_SP, F_CST + 168);
            a64_add_ri(c, 1, A64_X6, A64_SP, F_VAR);
            a64_str64(c, A64_X6, A64_SP, F_CST + (int64_t)offsetof(TJitState, arg_buf));
            a64_str64(c, A64_X6, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, arg_buf));
            a64_strh(c, A64_X12, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, arg_count));
            a64_add_ext64(c, A64_X7, A64_X6, A64_X12, 4);
            a64_str64(c, A64_X7, A64_SP, F_CST + (int64_t)offsetof(TJitState, var_buf));
            a64_str64(c, A64_X7, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, var_buf));

            a64_sub_rr(c, 0, A64_X15, A64_X15, A64_X1);
            a64_mov_rr(c, 0, A64_X12, A64_X1);
            a64_cbz_lbl(c, 0, A64_X12, cp_pad_lbl);
            a64_mov_rr(c, 1, A64_X13, A64_X9);
            tb_bind_label(c, cp_lp_lbl);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
            a64_add_ri(c, 1, A64_X13, A64_X13, 16);
            a64_add_ri(c, 1, A64_X6, A64_X6, 16);
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cp_lp_lbl);

            tb_bind_label(c, cp_pad_lbl);
            a64_emit_var_init_2x(c, A64_X6, A64_X15, A64_X14, f_slots_done);
        }

        tb_bind_label(c, f_slots_done);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, current_stack_frame));
        a64_str64(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, prev_frame));
        a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X10, A64_X13, A64_SP,
                      F_SF + (int32_t)offsetof(JSStackFrame, cur_func));
        a64_add_ri(c, 1, A64_X13, A64_SP, F_VREF);
        a64_str64(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, var_refs));
        a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        a64_str64(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, cur_pc));
        a64_ldr32(c, A64_X13, A64_SP, F_CST + 172);
        a64_strh(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, var_ref_count));
        a64_ldrb(c, A64_X13, A64_X11, (int64_t)bf->fb_strict_off);
        a64_mov_ri32(c, A64_X15, bf->fb_strict_mask);
        a64_tst_rr(c, 0, A64_X13, A64_X15);
        a64_cset(c, 0, A64_X13, A64_CC_NE);
        a64_strb(c, A64_X13, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, is_strict_mode));
        a64_strb(c, A64_XZR, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, is_constructor));
        a64_str64(c, A64_XZR, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, cur_sp));
        a64_str64(c, A64_XZR, A64_SP, F_SF + (int64_t)offsetof(JSStackFrame, cur_gc_obj));

        a64_add_ri(c, 1, A64_X13, A64_SP, F_SF);
        a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, current_stack_frame));
        a64_str64(c, A64_X13, A64_SP, F_CST + (int64_t)offsetof(TJitState, sf));
        a64_emit_populate_cst_core(c, F_CST, F_STK, 1);

        a64_add_ri(c, 1, A64_X0, A64_SP, F_CST);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_blr(c, A64_X15);

        a64_emit_dcs_epilogue(c, jrt, FC_FRAME, F_STK, F_VAR, F_CST, 1, F_SF);
    }

    /* Non-Bytecode Callee Fast Paths: Borrow-Preserving O(1) 256-Slot Dispatch + Pure-ASM Lanes */
    tb_bind_label(c, non_bc_lbl);
    {
        JSShapeProperty dp_wr;
        memset(&dp_wr, 0, sizeof(dp_wr));
        dp_wr.flags = JS_PROP_WRITABLE;
        uint32_t wr_mask = 0;
        memcpy(&wr_mask, &dp_wr, 4);
        const TJitBitfieldLayout *bfl = tjit_bf_layout();

        int32_t try_bound_lbl = tb_new_label(c);
        /* do_cfunc_lbl lifted to outer scope for dcs_cfunc_fast_entry */
        int32_t fn_rc_ok_lbl = tb_new_label(c);
        int32_t cf_exc_lbl = tb_new_label(c);
        int32_t cf_m0_lbl = tb_new_label(c);
        int32_t cf_sc_commit = tb_new_label(c);

        {
            int32_t nbc_mark = tb_new_label(c);
            int32_t nbc_reset = tb_new_label(c);
            int32_t nbc_add = tb_new_label(c);
            int32_t nbc_h0 = tb_new_label(c);
            int32_t nbc_h1 = tb_new_label(c);
            int32_t nbc_h2 = tb_new_label(c);
            int32_t nbc_h3 = tb_new_label(c);

            a64_cbz_lbl(c, 1, A64_X4, do_cfunc_lbl);
            a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, nbc_mark);
            a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
            a64_cbz_lbl(c, 1, A64_X11, nbc_mark);
            a64_tbnz_lbl(c, A64_X11, 0, nbc_mark);
            a64_mov_ri32(c, A64_X12, 1);
            a64_orr_rr(c, 1, A64_X11, A64_X11, A64_X12);

            a64_ldrb(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
            a64_cbnz_lbl(c, 0, A64_X12, do_cfunc_lbl);
            a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
            a64_ldr64(c, A64_X12, A64_X12, 0);
            a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, nbc_reset);

            a64_ldrb(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
            a64_cbz_lbl(c, 0, A64_X13, nbc_add);
            a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 0);
            a64_cmp_rr(c, 1, A64_X14, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_h0);
            a64_cmp_ri(c, 0, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_add);
            a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 8);
            a64_cmp_rr(c, 1, A64_X14, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_h1);
            a64_cmp_ri(c, 0, A64_X13, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_add);
            a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 16);
            a64_cmp_rr(c, 1, A64_X14, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_h2);
            a64_cmp_ri(c, 0, A64_X13, 3);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_add);
            a64_ldr64(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 24);
            a64_cmp_rr(c, 1, A64_X14, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, nbc_h3);
            a64_mov_ri32(c, A64_X14, 1);
            a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
            a64_b_lbl(c, do_cfunc_lbl);

#define A64_EMIT_NBC_HIT(lbl, off)                                                                 \
    tb_bind_label(c, lbl);                                                                         \
    a64_ldr32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + (off));                \
    a64_cmp_ri(c, 0, A64_X14, 1024);                                                               \
    a64_b_cond_lbl(c, A64_CC_HS, do_cfunc_lbl);                                                    \
    a64_add_ri(c, 0, A64_X14, A64_X14, 1);                                                         \
    a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + (off));                \
    a64_b_lbl(c, do_cfunc_lbl)
            A64_EMIT_NBC_HIT(nbc_h0, 0);
            A64_EMIT_NBC_HIT(nbc_h1, 4);
            A64_EMIT_NBC_HIT(nbc_h2, 8);
            A64_EMIT_NBC_HIT(nbc_h3, 12);
#undef A64_EMIT_NBC_HIT

            tb_bind_label(c, nbc_reset);
            a64_str64(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
            a64_str64(c, A64_X11, A64_X4, (int64_t)offsetof(TJitCallICSite, targets));
            a64_mov_ri32(c, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, hits));
            a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
            a64_strb(c, A64_XZR, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
            a64_strb(c, A64_XZR, A64_X4, (int64_t)offsetof(TJitCallICSite, non_bc_seen));
            a64_b_lbl(c, do_cfunc_lbl);

            tb_bind_label(c, nbc_add);
            a64_add_ri(c, 0, A64_X14, A64_X13, 1);
            a64_strb(c, A64_X14, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
            a64_add_ext64(c, A64_X14, A64_X4, A64_X13, 3);
            a64_str64(c, A64_X11, A64_X14, (int64_t)offsetof(TJitCallICSite, targets));
            a64_add_ext64(c, A64_X14, A64_X4, A64_X13, 2);
            a64_mov_ri32(c, A64_X15, 1);
            a64_str32(c, A64_X15, A64_X14, (int64_t)offsetof(TJitCallICSite, hits));
            a64_b_lbl(c, do_cfunc_lbl);

            tb_bind_label(c, nbc_mark);
            a64_mov_ri32(c, A64_X12, 1);
            a64_strb(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, non_bc_seen));
        }

        tb_bind_label(c, do_cfunc_lbl);
        a64_bti_c(c);
        a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, try_bound_lbl);

        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_tbnz_lbl(c, A64_X2, 2, fn_rc_ok_lbl);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        tb_bind_label(c, fn_rc_ok_lbl);

        /* O(1) probe in 256-slot 32-byte jrt->dcs_cfunc_tab (loads slot->c_handler into X15) */
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
        {
            int32_t cf_probe = tb_new_label(c), cf_hit = tb_new_label(c);
            int32_t cf_tab_miss = tb_new_label(c), cf_miss_go = tb_new_label(c);
            a64_lsr_ri(c, 1, A64_X12, A64_X11, 4);
            a64_lsr_ri(c, 1, A64_X13, A64_X11, 12);
            a64_eor_rr(c, 0, A64_X12, A64_X12, A64_X13);
            a64_ubfm(c, 0, A64_X12, A64_X12, 0, 7);
            a64_lsl_ri(c, 0, A64_X12, A64_X12, 5);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)&jrt->dcs_cfunc_tab[0]);

            tb_bind_label(c, cf_probe);
            a64_add_rr(c, 1, A64_X14, A64_X13, A64_X12);
            a64_ldr64(c, A64_X15, A64_X14, 0);
            a64_cmp_rr(c, 1, A64_X15, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_hit);
            a64_cbz_lbl(c, 1, A64_X15, cf_tab_miss);
            a64_add_ri(c, 0, A64_X12, A64_X12, 32);
            a64_ubfm(c, 0, A64_X12, A64_X12, 0, 12);
            a64_b_lbl(c, cf_probe);

            tb_bind_label(c, cf_hit);
            a64_ldr64(c, A64_X15, A64_X14, 16);
            a64_ldr64(c, A64_X14, A64_X14, 8);
            a64_mov_rr(c, 1, A64_IP0, A64_X14);
            a64_br(c, A64_IP0);

            tb_bind_label(c, cf_tab_miss);
            a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
            {
                int32_t cf_not_gen = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
                a64_b_cond_lbl(c, A64_CC_NE, cf_not_gen);
                a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
                a64_b_lbl(c, cf_h_generic_c);
                tb_bind_label(c, cf_not_gen);
            }
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic_magic);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_miss_go);
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_miss_go);
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f_f);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_miss_go);
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_constructor_or_func);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_miss_go);
            a64_b_lbl(c, slow_lbl);

            tb_bind_label(c, cf_miss_go);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
            a64_b_lbl(c, cf_h_reentrant_c);
        }

        /* 1) Pure-ASM Math.imul / Math.clz32 / Math.min / Math.max */
        tb_bind_label(c, cf_h_imul);
        a64_bti_c(c);
        a64_cmp_ri(c, 0, A64_X1, 2);
        a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
        a64_ldr32(c, A64_X12, A64_X9, 8);
        a64_cbnz_lbl(c, 0, A64_X12, cf_h_direct_c);
        a64_ldr32(c, A64_X13, A64_X9, 24);
        a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
        a64_ldr32(c, A64_X12, A64_X9, 0);
        a64_ldr32(c, A64_X13, A64_X9, 16);
        a64_mul_rr(c, 0, A64_X0, A64_X12, A64_X13);
        a64_b_lbl(c, cf_sc_commit);

        tb_bind_label(c, cf_h_clz32);
        a64_bti_c(c);
        a64_cmp_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
        a64_ldr32(c, A64_X12, A64_X9, 8);
        a64_cbnz_lbl(c, 0, A64_X12, cf_h_direct_c);
        a64_ldr32(c, A64_X12, A64_X9, 0);
        a64_clz32_rr(c, A64_X0, A64_X12);
        a64_b_lbl(c, cf_sc_commit);

        int32_t cf_minmax_f64 = tb_new_label(c);
        tb_bind_label(c, cf_h_minmax);
        a64_bti_c(c);
        {
            int32_t mm_max = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 2);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, cf_minmax_f64);
            a64_ldr32(c, A64_X13, A64_X9, 24);
            a64_cbnz_lbl(c, 0, A64_X13, cf_minmax_f64);
            a64_ldr32(c, A64_X12, A64_X9, 0);
            a64_ldr32(c, A64_X13, A64_X9, 16);
            a64_ldrh(c, A64_X14, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.magic));
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_cbnz_lbl(c, 0, A64_X14, mm_max);
            a64_csel(c, 0, A64_X0, A64_X12, A64_X13, A64_CC_LT);
            a64_b_lbl(c, cf_sc_commit);
            tb_bind_label(c, mm_max);
            a64_csel(c, 0, A64_X0, A64_X12, A64_X13, A64_CC_GT);
        }

        tb_bind_label(c, cf_sc_commit);
        {
            int32_t sc_free = tb_new_label(c), sc_th_ok = tb_new_label(c);
            int32_t sc_fn_chk = tb_new_label(c);
            int32_t sc_fn1 = tb_new_label(c), sc_fn2 = tb_new_label(c);
            a64_tbnz_lbl(c, A64_X2, 2, sc_fn_chk);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            tb_bind_label(c, sc_fn_chk);
            a64_tbz_lbl(c, A64_X2, 0, sc_free);
            a64_tbnz_lbl(c, A64_X2, 3, sc_th_ok);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_tbz_lbl(c, A64_X13, 31, sc_th_ok);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sc_th_ok);
            a64_tbnz_lbl(c, A64_X2, 2, sc_fn1);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sc_fn1);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, sc_free);
            a64_tbnz_lbl(c, A64_X2, 2, sc_fn2);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sc_fn2);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
        }

        /* 1a-ext) Pure-ASM Math.floor/ceil/trunc(int32 & f64) + Math.round(int32), Math.abs, Math.pow(2, int32), Date.prototype.getTime() */
        int32_t cf_sc_f64_commit = tb_new_label(c);
        int32_t cf_num_f64_commit = tb_new_label(c);
        tb_bind_label(c, cf_h_math_i32);
        a64_bti_c(c);
        {
            int32_t mi_f64 = tb_new_label(c), mi_chk_ceil = tb_new_label(c);
            int32_t mi_chk_trunc = tb_new_label(c), mi_commit = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, mi_f64);
            a64_ldr32(c, A64_X0, A64_X9, 0);
            a64_b_lbl(c, cf_sc_commit);

            tb_bind_label(c, mi_f64);
            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
            a64_ldr64(c, A64_X13, A64_X9, 0);
            a64_fmov_dx(c, A64_D0, A64_X13);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)js_math_floor);
            a64_cmp_rr(c, 1, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, mi_chk_ceil);
            a64_frintm_d(c, A64_D0, A64_D0);
            a64_b_lbl(c, mi_commit);

            tb_bind_label(c, mi_chk_ceil);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)js_math_ceil);
            a64_cmp_rr(c, 1, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, mi_chk_trunc);
            a64_frintp_d(c, A64_D0, A64_D0);
            a64_b_lbl(c, mi_commit);

            tb_bind_label(c, mi_chk_trunc);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)js_math_trunc);
            a64_cmp_rr(c, 1, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_frintz_d(c, A64_D0, A64_D0);

            tb_bind_label(c, mi_commit);
            a64_fmov_xd(c, A64_X0, A64_D0);
            a64_b_lbl(c, cf_num_f64_commit);
        }
        tb_bind_label(c, cf_h_math_abs);
        a64_bti_c(c);
        {
            int32_t abs_pos = tb_new_label(c), abs_f64 = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, abs_f64);
            a64_ldr32(c, A64_X0, A64_X9, 0);
            a64_tbz_lbl(c, A64_X0, 31, abs_pos);
            a64_mov_ri32(c, A64_X13, (int32_t)0x80000000u);
            a64_cmp_rr(c, 0, A64_X0, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_sub_rr(c, 0, A64_X0, A64_XZR, A64_X0);
            tb_bind_label(c, abs_pos);
            a64_b_lbl(c, cf_sc_commit);

            tb_bind_label(c, abs_f64);
            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X0, A64_X9, 0);
            a64_lsl_ri(c, 1, A64_X0, A64_X0, 1);
            a64_lsr_ri(c, 1, A64_X0, A64_X0, 1);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, cf_num_f64_commit);
        }

        tb_bind_label(c, cf_h_math_sqrt);
        a64_bti_c(c);
        {
            int32_t sq_f64 = tb_new_label(c), sq_do = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, sq_f64);
            a64_ldr32(c, A64_X0, A64_X9, 0);
            a64_scvtf_dx32(c, A64_D0, A64_X0);
            a64_b_lbl(c, sq_do);

            tb_bind_label(c, sq_f64);
            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X0, A64_X9, 0);
            a64_fmov_dx(c, A64_D0, A64_X0);

            tb_bind_label(c, sq_do);
            a64_fsqrt_d(c, A64_D0, A64_D0);
            a64_fmov_xd(c, A64_X0, A64_D0);
            a64_b_lbl(c, cf_num_f64_commit);
        }

        tb_bind_label(c, cf_minmax_f64);
        {
            int32_t a_i32 = tb_new_label(c), a_ok = tb_new_label(c);
            int32_t b_i32 = tb_new_label(c), b_ok = tb_new_label(c);
            int32_t mm_is_max = tb_new_label(c), mm_eq_min = tb_new_label(c),
                    mm_eq_max = tb_new_label(c);
            int32_t mm_pick_b = tb_new_label(c), mm_nan = tb_new_label(c);

            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, a_i32);
            a64_ldr64(c, A64_X0, A64_X9, 0);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, a_ok);
            tb_bind_label(c, a_i32);
            a64_cbnz_lbl(c, 0, A64_X12, cf_h_direct_c);
            a64_ldr32(c, A64_X0, A64_X9, 0);
            a64_scvtf_dx32(c, A64_D0, A64_X0);
            a64_fmov_xd(c, A64_X0, A64_D0);
            tb_bind_label(c, a_ok);

            a64_ldr32(c, A64_X13, A64_X9, 24);
            a64_cmp_ri(c, 0, A64_X13, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, b_i32);
            a64_ldr64(c, A64_X12, A64_X9, 16);
            a64_fmov_dx(c, A64_D1, A64_X12);
            a64_b_lbl(c, b_ok);
            tb_bind_label(c, b_i32);
            a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 16);
            a64_scvtf_dx32(c, A64_D1, A64_X12);
            a64_fmov_xd(c, A64_X12, A64_D1);
            tb_bind_label(c, b_ok);

            a64_fcmp_dd(c, A64_D0, A64_D1);
            a64_b_cond_lbl(c, A64_CC_VS, mm_nan);
            a64_ldrh(c, A64_X14, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.magic));
            a64_cbnz_lbl(c, 0, A64_X14, mm_is_max);
            a64_fcmp_dd(c, A64_D0, A64_D1);
            a64_b_cond_lbl(c, A64_CC_EQ, mm_eq_min);
            a64_b_cond_lbl(c, A64_CC_MI, cf_num_f64_commit);
            a64_b_lbl(c, mm_pick_b);
            tb_bind_label(c, mm_eq_min);
            a64_orr_rr(c, 1, A64_X0, A64_X0, A64_X12);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, cf_num_f64_commit);

            tb_bind_label(c, mm_is_max);
            a64_fcmp_dd(c, A64_D0, A64_D1);
            a64_b_cond_lbl(c, A64_CC_EQ, mm_eq_max);
            a64_b_cond_lbl(c, A64_CC_GT, cf_num_f64_commit);
            tb_bind_label(c, mm_pick_b);
            a64_mov_rr(c, 1, A64_X0, A64_X12);
            a64_fmov_dd(c, A64_D0, A64_D1);
            a64_b_lbl(c, cf_num_f64_commit);
            tb_bind_label(c, mm_eq_max);
            a64_and_rr(c, 1, A64_X0, A64_X0, A64_X12);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, cf_num_f64_commit);

            tb_bind_label(c, mm_nan);
            a64_mov_ri64(c, A64_X0, 0x7ff8000000000000ULL);
            a64_b_lbl(c, cf_sc_f64_commit);
        }

        tb_bind_label(c, cf_num_f64_commit);
        {
            a64_fcvtzs_xd32(c, A64_X12, A64_D0);
            a64_scvtf_dx32(c, A64_D1, A64_X12);
            a64_fmov_xd(c, A64_X13, A64_D1);
            a64_cmp_rr(c, 1, A64_X13, A64_X0);
            a64_b_cond_lbl(c, A64_CC_NE, cf_sc_f64_commit);
            a64_mov_rr(c, 0, A64_X0, A64_X12);
            a64_b_lbl(c, cf_sc_commit);
        }

        tb_bind_label(c, cf_h_pow2);
        a64_bti_c(c);
        {
            int32_t p2_chk_f64 = tb_new_label(c), p2_base_ok = tb_new_label(c),
                    p2_f64_exp = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 2);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X13, A64_X9, 24);
            a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X12, p2_chk_f64);
            a64_ldr32(c, A64_X12, A64_X9, 0);
            a64_cmp_ri(c, 0, A64_X12, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, p2_base_ok);
            a64_b_lbl(c, cf_h_direct_c);
            tb_bind_label(c, p2_chk_f64);
            a64_cmp_ri(c, 0, A64_X12, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X12, A64_X9, 0);
            a64_mov_ri64(c, A64_X13, 0x4000000000000000ULL);
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            tb_bind_label(c, p2_base_ok);
            a64_ldr32(c, A64_X12, A64_X9, 16);
            a64_cmp_ri(c, 0, A64_X12, 30);
            a64_b_cond_lbl(c, A64_CC_HI, p2_f64_exp);
            a64_mov_ri32(c, A64_X13, 1);
            a64_lslv_rr(c, 0, A64_X0, A64_X13, A64_X12);
            a64_b_lbl(c, cf_sc_commit);
            tb_bind_label(c, p2_f64_exp);
            a64_add_ri(c, 0, A64_X0, A64_X12, 1022);
            a64_cmp_ri(c, 0, A64_X0, 2045);
            a64_b_cond_lbl(c, A64_CC_HI, cf_h_direct_c);
            a64_add_ri(c, 0, A64_X0, A64_X0, 1);
            a64_lsl_ri(c, 1, A64_X0, A64_X0, 52);
            a64_b_lbl(c, cf_sc_f64_commit);
        }

        tb_bind_label(c, cf_sc_f64_commit);
        {
            int32_t sf_free = tb_new_label(c), sf_th_ok = tb_new_label(c);
            int32_t sf_fn_chk = tb_new_label(c);
            int32_t sf_fn1 = tb_new_label(c), sf_fn2 = tb_new_label(c);
            a64_mov_ri64(c, A64_X11, JS_TAG_FLOAT64);
            a64_tbnz_lbl(c, A64_X2, 2, sf_fn_chk);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            tb_bind_label(c, sf_fn_chk);
            a64_tbz_lbl(c, A64_X2, 0, sf_free);
            a64_tbnz_lbl(c, A64_X2, 3, sf_th_ok);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_tbz_lbl(c, A64_X13, 31, sf_th_ok);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sf_th_ok);
            a64_tbnz_lbl(c, A64_X2, 2, sf_fn1);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sf_fn1);
            a64_stp_jsval(c, A64_X0, A64_X11, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, sf_free);
            a64_tbnz_lbl(c, A64_X2, 2, sf_fn2);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, sf_fn2);
            a64_stp_jsval(c, A64_X0, A64_X11, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
        }

        /* AD4a: Pure-ASM Zero-Frame String.prototype.charCodeAt & String.fromCharCode */
        tb_bind_label(c, cf_h_charcodeat);
        a64_bti_c(c);
        {
            JSString dk_m, dk_s;
            memset(&dk_m, 0, sizeof(dk_m));
            dk_m.kind = 3;
            memset(&dk_s, 0, sizeof(dk_s));
            dk_s.kind = JS_STRING_KIND_SLICE;
            uint32_t kind_mask = 0, kind_slice = 0;
            memcpy(&kind_mask, (const uint8_t *)&dk_m + 4, 4);
            memcpy(&kind_slice, (const uint8_t *)&dk_s + 4, 4);

            int32_t cca_is_m = tb_new_label(c), cca_zero = tb_new_label(c),
                    cca_idx_ok = tb_new_label(c);
            int32_t cca_slice = tb_new_label(c), cca_ptr_ok = tb_new_label(c);
            int32_t cca_wide = tb_new_label(c), cca_oob = tb_new_label(c);

            a64_tbnz_lbl(c, A64_X2, 0, cca_is_m);
            a64_b_lbl(c, cf_h_direct_c);
            int32_t cca_have_str = tb_new_label(c);
            tb_bind_label(c, cca_is_m);
            a64_ldp_jsval(c, A64_X11, A64_X12, A64_X9, -32);
            a64_mov_ri32(c, A64_X13, JS_TAG_STRING);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, cca_have_str);
            a64_mov_ri32(c, A64_X14, JS_TAG_STRING_ROPE);
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldp_jsval(c, A64_X14, A64_X3, A64_X11, (int32_t)offsetof(JSStringRope, right));
            a64_cmp_rr(c, 0, A64_X3, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X14, A64_X14, 0);
            a64_cbnz_lbl(c, 0, A64_X14, cf_h_direct_c);
            a64_ldp_jsval(c, A64_X11, A64_X3, A64_X11, (int32_t)offsetof(JSStringRope, left));
            a64_cmp_rr(c, 0, A64_X3, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            tb_bind_label(c, cca_have_str);

            a64_cbz_lbl(c, 0, A64_X1, cca_zero);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr32(c, A64_X13, A64_X9, 8);
            a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
            a64_ldr32(c, A64_X12, A64_X9, 0);
            a64_b_lbl(c, cca_idx_ok);
            tb_bind_label(c, cca_zero);
            a64_movz(c, 0, A64_X12, 0, 0);
            tb_bind_label(c, cca_idx_ok);

            a64_ldr32(c, A64_X13, A64_X11, 4);
            a64_mov_ri32(c, A64_X14, (int32_t)kind_mask);
            a64_and_rr(c, 0, A64_X13, A64_X13, A64_X14);
            a64_cbnz_lbl(c, 0, A64_X13, cca_slice);
            a64_add_ri(c, 1, A64_X14, A64_X11, (int64_t)sizeof(JSString));
            a64_b_lbl(c, cca_ptr_ok);
            tb_bind_label(c, cca_slice);
            a64_mov_ri32(c, A64_X14, (int32_t)kind_slice);
            a64_cmp_rr(c, 0, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldr64(c, A64_X14, A64_X11,
                      (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
            a64_ldr32(c, A64_X13, A64_X11,
                      (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
            a64_add_ri(c, 1, A64_X14, A64_X14, (int64_t)sizeof(JSString));
            a64_add_rr(c, 1, A64_X14, A64_X14, A64_X13);

            tb_bind_label(c, cca_ptr_ok);
            a64_ldr32(c, A64_X13, A64_X11, 0);
            a64_tbnz_lbl(c, A64_X13, 31, cca_wide);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_HS, cca_oob);
            a64_add_rr(c, 1, A64_X14, A64_X14, A64_X12);
            a64_ldrb(c, A64_X0, A64_X14, 0);
            a64_b_lbl(c, cf_sc_commit);

            tb_bind_label(c, cca_wide);
            a64_ubfm(c, 0, A64_X13, A64_X13, 0, 30);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_HS, cca_oob);
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 1);
            a64_ldrh(c, A64_X0, A64_X14, 0);
            a64_b_lbl(c, cf_sc_commit);

            tb_bind_label(c, cca_oob);
            a64_mov_ri64(c, A64_X0, 0x7ff8000000000000ULL);
            a64_b_lbl(c, cf_sc_f64_commit);
        }

        tb_bind_label(c, cf_h_fromcharcode);
        a64_bti_c(c);
        {
            void **lc = tjit_ensure_latin1_chars(jrt);
            int32_t fcc_free = tb_new_label(c), fcc_th_ok = tb_new_label(c);
            int32_t fcc_fn1 = tb_new_label(c), fcc_fn2 = tb_new_label(c);
            if (!lc) {
                a64_b_lbl(c, cf_h_direct_c);
            } else {
                a64_cmp_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldr32(c, A64_X12, A64_X9, 8);
                a64_cbnz_lbl(c, 0, A64_X12, cf_h_direct_c);
                a64_ldrh(c, A64_X12, A64_X9, 0);
                a64_cmp_ri(c, 0, A64_X12, 255);
                a64_b_cond_lbl(c, A64_CC_HI, cf_h_direct_c);
                a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)lc);
                a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
                a64_ldr64(c, A64_X0, A64_X13, 0);
                a64_cbz_lbl(c, 1, A64_X0, cf_h_direct_c);

                a64_mov_ri64(c, A64_X11, JS_TAG_STRING);
                {
                    int32_t fcc_fn_chk = tb_new_label(c);
                    a64_tbnz_lbl(c, A64_X2, 2, fcc_fn_chk);
                    a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                    a64_cmp_ri(c, 0, A64_X14, 1);
                    a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
                    tb_bind_label(c, fcc_fn_chk);
                }
                a64_tbz_lbl(c, A64_X2, 0, fcc_free);
                a64_tbnz_lbl(c, A64_X2, 3, fcc_th_ok);
                a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
                a64_tbz_lbl(c, A64_X13, 31, fcc_th_ok);
                a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X14, 1);
                a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
                a64_cmp_rr(c, 1, A64_X12, A64_X10);
                a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, fcc_th_ok);
                a64_ldr32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_tbnz_lbl(c, A64_X2, 2, fcc_fn1);
                a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, fcc_fn1);
                a64_stp_jsval(c, A64_X0, A64_X11, A64_X9, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_ret(c);

                tb_bind_label(c, fcc_free);
                a64_ldr32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_tbnz_lbl(c, A64_X2, 2, fcc_fn2);
                a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, fcc_fn2);
                a64_stp_jsval(c, A64_X0, A64_X11, A64_X9, -16);
                a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_ret(c);
            }
        }

        /* AK2c: Pure-ASM Zero-Frame String.prototype.charAt & 1-char Latin-1 indexOf / includes */
        tb_bind_label(c, cf_h_charat);
        a64_bti_c(c);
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
                a64_b_lbl(c, cf_h_direct_c);
            } else {
                int32_t ca_m_ok = tb_new_label(c), ca_zero = tb_new_label(c),
                        ca_idx = tb_new_label(c);
                int32_t ca_slice = tb_new_label(c), ca_ptr_ok = tb_new_label(c);
                int32_t ca_oob = tb_new_label(c), ca_have = tb_new_label(c);
                int32_t ca_th_ok = tb_new_label(c), ca_fn_ok = tb_new_label(c),
                        ca_bail = tb_new_label(c);
                a64_tbnz_lbl(c, A64_X2, 0, ca_m_ok);
                a64_b_lbl(c, cf_h_direct_c);
                tb_bind_label(c, ca_m_ok);
                int32_t ca_have_str = tb_new_label(c);
                a64_ldp_jsval(c, A64_X11, A64_X13, A64_X9, -32);
                a64_cmn_ri(c, 0, A64_X13, 7); /* JS_TAG_STRING == -7 */
                a64_b_cond_lbl(c, A64_CC_EQ, ca_have_str);
                a64_mov_ri32(c, A64_X14, JS_TAG_STRING_ROPE);
                a64_cmp_rr(c, 0, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldp_jsval(c, A64_X14, A64_X3, A64_X11, (int32_t)offsetof(JSStringRope, right));
                a64_cmn_ri(c, 0, A64_X3, 7);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldr32(c, A64_X14, A64_X14, 0);
                a64_cbnz_lbl(c, 0, A64_X14, cf_h_direct_c);
                a64_ldp_jsval(c, A64_X11, A64_X3, A64_X11, (int32_t)offsetof(JSStringRope, left));
                a64_cmn_ri(c, 0, A64_X3, 7);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                tb_bind_label(c, ca_have_str);
                a64_cbz_lbl(c, 0, A64_X1, ca_zero);
                a64_cmp_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldr32(c, A64_X13, A64_X9, 8);
                a64_cbnz_lbl(c, 0, A64_X13, cf_h_direct_c);
                a64_ldr32(c, A64_X12, A64_X9, 0);
                a64_b_lbl(c, ca_idx);
                tb_bind_label(c, ca_zero);
                a64_movz(c, 0, A64_X12, 0, 0);
                tb_bind_label(c, ca_idx);

                a64_ldr32(c, A64_X13, A64_X11, 0);
                a64_tbnz_lbl(c, A64_X13, 31, ca_bail);
                a64_ldr32(c, A64_X14, A64_X11, 4);
                a64_mov_ri32(c, A64_IP0, (int32_t)kind_mask);
                a64_and_rr(c, 0, A64_X14, A64_X14, A64_IP0);
                a64_cbnz_lbl(c, 0, A64_X14, ca_slice);
                a64_add_ri(c, 1, A64_X14, A64_X11, (int64_t)sizeof(JSString));
                a64_b_lbl(c, ca_ptr_ok);
                tb_bind_label(c, ca_slice);
                a64_mov_ri32(c, A64_IP0, (int32_t)kind_slice);
                a64_cmp_rr(c, 0, A64_X14, A64_IP0);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldr64(c, A64_X14, A64_X11,
                          (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
                a64_ldr32(c, A64_IP0, A64_X11,
                          (int64_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
                a64_add_ri(c, 1, A64_X14, A64_X14, (int64_t)sizeof(JSString));
                a64_add_rr(c, 1, A64_X14, A64_X14, A64_IP0);

                tb_bind_label(c, ca_ptr_ok);
                a64_cmp_rr(c, 0, A64_X12, A64_X13);
                a64_b_cond_lbl(c, A64_CC_HS, ca_oob);
                a64_add_rr(c, 1, A64_X14, A64_X14, A64_X12);
                a64_ldrb(c, A64_X12, A64_X14, 0);
                a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)lc);
                a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
                a64_ldr64(c, A64_X0, A64_X13, 0);
                a64_cbz_lbl(c, 1, A64_X0, cf_h_direct_c);
                a64_b_lbl(c, ca_have);

                tb_bind_label(c, ca_oob);
                a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(JSRuntime, atom_array));
                a64_ldr64(c, A64_X0, A64_X13, (int64_t)(JS_ATOM_empty_string * sizeof(void *)));
                a64_cbz_lbl(c, 1, A64_X0, cf_h_direct_c);

                tb_bind_label(c, ca_have);
                a64_tbnz_lbl(c, A64_X2, 3, ca_th_ok);
                a64_ldr64(c, A64_X11, A64_X9, -32);
                a64_ldr32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X14, 1);
                a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, ca_th_ok);
                a64_ldr32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_tbnz_lbl(c, A64_X2, 2, ca_fn_ok);
                a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, ca_fn_ok);
                a64_mov_ri64(c, A64_X13, JS_TAG_STRING);
                a64_stp_jsval(c, A64_X0, A64_X13, A64_X9, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_ret(c);

                tb_bind_label(c, ca_bail);
                a64_b_lbl(c, cf_h_direct_c);
            }
        }

        /* 1b) Pure-ASM Array.isArray(x) */
        tb_bind_label(c, cf_h_is_array);
        a64_bti_c(c);
        {
            int32_t ia_not_obj = tb_new_label(c), ia_arg_noref = tb_new_label(c);
            int32_t ia_arg_ok = tb_new_label(c);
            int32_t ia_free = tb_new_label(c), ia_th_ok = tb_new_label(c);
            int32_t ia_fn_chk = tb_new_label(c);
            int32_t ia_fn1 = tb_new_label(c), ia_fn2 = tb_new_label(c);
            int32_t ia_dec_arg1 = tb_new_label(c), ia_dec_arg2 = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, 0);
            a64_cmn_ri(c, 0, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_NE, ia_not_obj);
            a64_ldrh(c, A64_X14, A64_X12, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X14, JS_CLASS_PROXY);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_cmp_ri(c, 0, A64_X14, JS_CLASS_ARRAY);
            a64_cset(c, 0, A64_X0, A64_CC_EQ);
            a64_tbnz_lbl(c, A64_X2, 1, ia_arg_noref);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_mov_rr(c, 1, A64_X11, A64_X12);
            a64_b_lbl(c, ia_arg_ok);

            tb_bind_label(c, ia_not_obj);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_tbnz_lbl(c, A64_X2, 1, ia_arg_noref);
            a64_tbz_lbl(c, A64_X13, 31, ia_arg_noref);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_mov_rr(c, 1, A64_X11, A64_X12);
            a64_b_lbl(c, ia_arg_ok);

            tb_bind_label(c, ia_arg_noref);
            a64_movz(c, 1, A64_X11, 0, 0);

            /* All bailouts happen BEFORE any ref_count decrement (X11 = owned arg0 ptr or 0). */
            tb_bind_label(c, ia_arg_ok);
            a64_mov_ri32(c, A64_X13, JS_TAG_BOOL);
            a64_tbnz_lbl(c, A64_X2, 2, ia_fn_chk);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            tb_bind_label(c, ia_fn_chk);
            a64_tbz_lbl(c, A64_X2, 0, ia_free);
            a64_tbnz_lbl(c, A64_X2, 3, ia_th_ok);
            a64_ldp_jsval(c, A64_X12, A64_X14, A64_X9, -32);
            a64_tbz_lbl(c, A64_X14, 31, ia_th_ok);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X10);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_cmp_rr(c, 1, A64_X12, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_direct_c);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_th_ok);
            a64_cbz_lbl(c, 1, A64_X11, ia_dec_arg1);
            a64_ldr32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_dec_arg1);
            a64_tbnz_lbl(c, A64_X2, 2, ia_fn1);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_fn1);
            a64_stp_jsval(c, A64_X0, A64_X13, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, ia_free);
            a64_cbz_lbl(c, 1, A64_X11, ia_dec_arg2);
            a64_ldr32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_dec_arg2);
            a64_tbnz_lbl(c, A64_X2, 2, ia_fn2);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, ia_fn2);
            a64_stp_jsval(c, A64_X0, A64_X13, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            /* AE4b: Pure-ASM Zero-Frame Number.isInteger / Number.isFinite / Number.isNaN */
            tb_bind_label(c, cf_h_num_pred);
            a64_bti_c(c);
            {
                int32_t np_f64 = tb_new_label(c), np_chk_fin = tb_new_label(c);
                int32_t np_chk_nan = tb_new_label(c), np_int_false = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, cf_h_direct_c);
                a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, 0);
                a64_ldr64(c, A64_X14, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
                a64_cbnz_lbl(c, 0, A64_X13, np_f64);
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)js_number_isNaN);
                a64_cmp_rr(c, 1, A64_X14, A64_IP0);
                a64_cset(c, 0, A64_X0, A64_CC_NE);
                a64_b_lbl(c, ia_arg_noref);

                tb_bind_label(c, np_f64);
                a64_cmp_ri(c, 0, A64_X13, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_NE, ia_not_obj);
                a64_lsl_ri(c, 1, A64_IP1, A64_X12, 1);
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)js_number_isInteger);
                a64_cmp_rr(c, 1, A64_X14, A64_IP0);
                a64_b_cond_lbl(c, A64_CC_NE, np_chk_fin);
                a64_mov_ri64(c, A64_IP0, 0xFFE0000000000000ULL);
                a64_cmp_rr(c, 1, A64_IP1, A64_IP0);
                a64_b_cond_lbl(c, A64_CC_HS, np_int_false);
                a64_fmov_dx(c, A64_D0, A64_X12);
                a64_frintz_d(c, A64_D1, A64_D0);
                a64_fcmp_dd(c, A64_D0, A64_D1);
                a64_cset(c, 0, A64_X0, A64_CC_EQ);
                a64_b_lbl(c, ia_arg_noref);
                tb_bind_label(c, np_int_false);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_b_lbl(c, ia_arg_noref);

                tb_bind_label(c, np_chk_fin);
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)js_number_isFinite);
                a64_cmp_rr(c, 1, A64_X14, A64_IP0);
                a64_b_cond_lbl(c, A64_CC_NE, np_chk_nan);
                a64_mov_ri64(c, A64_IP0, 0xFFE0000000000000ULL);
                a64_cmp_rr(c, 1, A64_IP1, A64_IP0);
                a64_cset(c, 0, A64_X0, A64_CC_LO);
                a64_b_lbl(c, ia_arg_noref);

                tb_bind_label(c, np_chk_nan);
                a64_mov_ri64(c, A64_IP0, 0xFFE0000000000000ULL);
                a64_cmp_rr(c, 1, A64_IP1, A64_IP0);
                a64_cset(c, 0, A64_X0, A64_CC_HI);
                a64_b_lbl(c, ia_arg_noref);
            }
        }

        /* 2) Borrow-Aware Pure-ASM Array.prototype.pop() & Array.prototype.push(...items) */
        tb_bind_label(c, cf_h_pop);
        a64_bti_c(c);
        {
            int32_t pop_empty = tb_new_label(c), pop_th_ok = tb_new_label(c);
            int32_t pop_fn1 = tb_new_label(c), pop_th1 = tb_new_label(c);
            int32_t pop_fn2 = tb_new_label(c), pop_th2 = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, slow_lbl);
            a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
            a64_ldrh(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.magic));
            a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
            a64_ldp_jsval(c, A64_X8, A64_X12, A64_X9, -32);
            a64_cmn_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_tbnz_lbl(c, A64_X2, 3, pop_th_ok);
            a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, pop_th_ok);
            a64_ldrh(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X12, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)bfl->obj_fast_arr_off);
            a64_mov_ri32(c, A64_X13, bfl->obj_fast_arr_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)bfl->obj_ext_off);
            a64_mov_ri32(c, A64_X13, bfl->obj_ext_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_ri(c, 0, A64_X12, A64_X12, 1);
            a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 2);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, hash_table));
            a64_mov_ri32(c, A64_X14, (int32_t)wr_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(JSProperty, u.value) + 8);
            a64_cbnz_lbl(c, 0, A64_X14, slow_lbl);
            a64_ldr32(c, A64_X14, A64_X13, (int64_t)offsetof(JSProperty, u.value));
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_cbz_lbl(c, 0, A64_X12, pop_empty);

            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_str32(c, A64_X12, A64_X13, (int64_t)offsetof(JSProperty, u.value));
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X14, 0);
            a64_tbnz_lbl(c, A64_X2, 2, pop_fn1);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pop_fn1);
            a64_tbnz_lbl(c, A64_X2, 3, pop_th1);
            a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pop_th1);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, pop_empty);
            a64_tbnz_lbl(c, A64_X2, 2, pop_fn2);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pop_fn2);
            a64_tbnz_lbl(c, A64_X2, 3, pop_th2);
            a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pop_th2);
            a64_mov_ri32(c, A64_X13, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
        }

        tb_bind_label(c, cf_h_push);
        a64_bti_c(c);
        {
            int32_t push_th_ok = tb_new_label(c);
            int32_t push_loop_own = tb_new_label(c), push_loop_bor = tb_new_label(c);
            int32_t push_bor_nx = tb_new_label(c), push_done = tb_new_label(c);
            int32_t push_fn_ok = tb_new_label(c), push_th_done = tb_new_label(c);
            a64_tbz_lbl(c, A64_X2, 0, slow_lbl);
            a64_ldrb(c, A64_X12, A64_TJIT_CTX, (int64_t)bfl->ctx_sap_off);
            a64_mov_ri32(c, A64_X13, bfl->ctx_sap_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_cmp_ri(c, 0, A64_X1, 8);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            a64_ldrh(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.magic));
            a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
            a64_ldp_jsval(c, A64_X8, A64_X12, A64_X9, -32);
            a64_cmn_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_tbnz_lbl(c, A64_X2, 3, push_th_ok);
            a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, push_th_ok);
            a64_ldrh(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X12, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)bfl->obj_fast_arr_off);
            a64_mov_ri32(c, A64_X13, bfl->obj_fast_arr_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)bfl->obj_ext_off);
            a64_mov_ri32(c, A64_X13, bfl->obj_ext_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_ri(c, 0, A64_X12, A64_X12, 1);
            a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 2);
            a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, hash_table));
            a64_mov_ri32(c, A64_X14, (int32_t)wr_mask);
            a64_tst_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);

            int32_t push_grow_lbl = tb_new_label(c), push_cap_ok = tb_new_label(c);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_mov_ri32(c, A64_X14, 0x7FFFFFF0);
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSProperty, u.value) + 8);
            a64_cbnz_lbl(c, 0, A64_X14, slow_lbl);
            a64_ldr32(c, A64_X14, A64_X15, (int64_t)offsetof(JSProperty, u.value));
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_add_rr(c, 0, A64_X13, A64_X12, A64_X1);
            a64_ldr32(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u1.size));
            a64_cmp_rr(c, 0, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_HI, push_grow_lbl);
            a64_b_lbl(c, push_cap_ok);

            /* Cold zero-frame capacity expansion via tjit_fast_grow_array_no_gc (16B-aligned SP-=80) */
            tb_bind_label(c, push_grow_lbl);
            a64_sub_ri(c, 1, A64_SP, A64_SP, 80);
            a64_stp64(c, A64_X30, A64_X8, A64_SP, 0);
            a64_stp64(c, A64_X9, A64_X10, A64_SP, 16);
            a64_stp64(c, A64_X1, A64_X2, A64_SP, 32);
            a64_stp64(c, A64_X3, A64_X4, A64_SP, 48);
            a64_stp64(c, A64_X12, A64_X13, A64_SP, 64);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X1, A64_X8);
            a64_mov_rr(c, 0, A64_X2, A64_X13);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_fast_grow_array_no_gc);
            a64_mov_rr(c, 0, A64_X14, A64_X0);
            a64_ldp64(c, A64_X30, A64_X8, A64_SP, 0);
            a64_ldp64(c, A64_X9, A64_X10, A64_SP, 16);
            a64_ldp64(c, A64_X1, A64_X2, A64_SP, 32);
            a64_ldp64(c, A64_X3, A64_X4, A64_SP, 48);
            a64_ldp64(c, A64_X12, A64_X13, A64_SP, 64);
            a64_add_ri(c, 1, A64_SP, A64_SP, 80);
            a64_cbnz_lbl(c, 0, A64_X14, slow_lbl);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
            tb_bind_label(c, push_cap_ok);

            /* X12 = old_count, X13 = new_count */
            a64_str32(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_str32(c, A64_X13, A64_X15, (int64_t)offsetof(JSProperty, u.value));
            a64_cbz_lbl(c, 0, A64_X1, push_done);
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
            a64_mov_rr(c, 1, A64_X15, A64_X9);
            a64_mov_rr(c, 0, A64_X11, A64_X1);
            a64_tbnz_lbl(c, A64_X2, 1, push_loop_bor);

            tb_bind_label(c, push_loop_own);
            a64_ldp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
            a64_stp_jsval(c, A64_X6, A64_X7, A64_X14, 0);
            a64_add_ri(c, 1, A64_X15, A64_X15, 16);
            a64_add_ri(c, 1, A64_X14, A64_X14, 16);
            a64_subs_ri32(c, A64_X11, A64_X11, 1);
            a64_b_cond_lbl(c, A64_CC_NE, push_loop_own);
            a64_b_lbl(c, push_done);

            tb_bind_label(c, push_loop_bor);
            a64_ldp_jsval(c, A64_X6, A64_X7, A64_X15, 0);
            a64_tbz_lbl(c, A64_X7, 31, push_bor_nx);
            a64_ldr32(c, A64_X12, A64_X6, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X6, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, push_bor_nx);
            a64_stp_jsval(c, A64_X6, A64_X7, A64_X14, 0);
            a64_add_ri(c, 1, A64_X15, A64_X15, 16);
            a64_add_ri(c, 1, A64_X14, A64_X14, 16);
            a64_subs_ri32(c, A64_X11, A64_X11, 1);
            a64_b_cond_lbl(c, A64_CC_NE, push_loop_bor);

            tb_bind_label(c, push_done);
            a64_tbnz_lbl(c, A64_X2, 2, push_fn_ok);
            a64_ldr32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, push_fn_ok);
            a64_tbnz_lbl(c, A64_X2, 3, push_th_done);
            a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, push_th_done);
            a64_stp_jsval(c, A64_X13, A64_XZR, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);
        }

        tb_bind_label(c, try_bound_lbl);
        {
            int32_t try_gen_fn_lbl = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BOUND_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, try_gen_fn_lbl);
            a64_emit_materialize_borrowed_asm(c, 0);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_asm_bound_call);
            a64_b_lbl(c, cf_h_direct_c);

            tb_bind_label(c, try_gen_fn_lbl);
            a64_cmp_ri(c, 0, A64_X7, JS_CLASS_GENERATOR_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_emit_materialize_borrowed_asm(c, 0);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_asm_gen_fn_call);
            a64_b_lbl(c, cf_h_direct_c);
        }

        /* 4) Pure-ASM AAPCS64 JS_CFUNC_generic + Reentrant & Direct Per-Family C Leaf Trampolines */
        {
            const int64_t c_sf_sz = (int64_t)((sizeof(JSStackFrame) + 15u) & ~(size_t)15u);
            const int64_t off_csf = 16;
            const int64_t off_argc = off_csf + c_sf_sz;
            const int64_t off_ism = off_argc + 4;
            const int64_t off_argv = off_argc + 8;
            const int64_t off_fn = off_argc + 16;
            const int64_t off_prev = off_argc + 24;
            const int64_t off_ret = off_argc + 32;
            const int64_t frame_sz = off_ret + 16; /* 16B aligned */
            const TJitBitfieldLayout *bf_g = tjit_bf_layout();
            const uint64_t free_vals_fn = a64_free_vals_fn_addr(jrt);

            int32_t gcf_stk_ok = tb_new_label(c), gcf_have_sf = tb_new_label(c);
            int32_t gcf_slow_sf = tb_new_label(c);
            int32_t gcf_strict0 = tb_new_label(c), gcf_strict_done = tb_new_label(c);
            int32_t gcf_meth_this = tb_new_label(c), gcf_do_call = tb_new_label(c);
            int32_t gcf_exc = tb_new_label(c), gcf_gen_commit = tb_new_label(c);
            int32_t gcf_free_fn0 = tb_new_label(c);
            int32_t gcf_args_done = tb_new_label(c);
            int32_t gcf_fn_rc1 = tb_new_label(c), gcf_fn_done = tb_new_label(c);
            int32_t gcf_store_m0 = tb_new_label(c);

            tb_bind_label(c, cf_h_generic_c);
            a64_bti_c(c);
            a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
            a64_b_cond_lbl(c, A64_CC_NE, cf_h_reentrant_c);
            a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
            a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)js_function_call);
            a64_cmp_rr(c, 1, A64_X11, A64_X12);
            a64_b_cond_lbl(c, A64_CC_EQ, cf_h_reentrant_c);
            a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.length));
            a64_cmp_rr(c, 0, A64_X1, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LO, cf_h_reentrant_c);
            a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, cf_h_reentrant_c);
            a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, stack_limit));
            a64_cbz_lbl(c, 1, A64_X12, gcf_stk_ok);
            a64_sub_ri(c, 1, A64_X14, A64_SP, 512);
            a64_cmp_rr(c, 1, A64_X14, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LO, cf_h_reentrant_c);
            tb_bind_label(c, gcf_stk_ok);

            /* Ensure caller sf is linked (inline root-leaf init or 1-shot lazy_init_leaf_sf) */
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbnz_lbl(c, 1, A64_X12, gcf_have_sf);
            a64_ldr64(c, A64_X14, A64_TJIT_ST, 184);
            a64_cbnz_lbl(c, 1, A64_X14, gcf_slow_sf);
            a64_ldr64(c, A64_X14, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
            a64_cmp_rr(c, 1, A64_X14, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, gcf_slow_sf);
            a64_ldr32(c, A64_X14, A64_TJIT_ST, (int64_t)offsetof(TJitState, new_target) + 8);
            a64_cmp_ri(c, 0, A64_X14, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_NE, gcf_slow_sf);
            a64_ldr64(c, A64_X14, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
            a64_ldrh(c, A64_X12, A64_X14, (int64_t)offsetof(JSFunctionBytecode, var_ref_count));
            a64_cbnz_lbl(c, 0, A64_X12, gcf_slow_sf);
#ifdef QJS_DEBUGGER
            a64_ldr64(c, A64_X12, A64_X14, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
            a64_cbz_lbl(c, 1, A64_X12, gcf_slow_sf);
            a64_ldr32(c, A64_X12, A64_X12, (int64_t)offsetof(TJitCode, flags));
            a64_tbnz_lbl(c, A64_X12, 22, gcf_slow_sf); /* TJIT_FLAG_ELIDED_ARGS == 1<<22 */
#endif

            /* Inline root leaf sf init at X12 = st - sizeof(JSStackFrame) (X13 = rt, X14 = b) */
            a64_sub_ri(c, 1, A64_X12, A64_TJIT_ST, (int64_t)sizeof(JSStackFrame));
            a64_ldr64(c, A64_X8, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
            a64_str64(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, prev_frame));
            a64_ldp_jsval(c, A64_X7, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, func_obj));
            a64_stp_jsval(c, A64_X7, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, cur_func));
            a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
            a64_str64(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, arg_buf));
            a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
            a64_str64(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, var_buf));
            a64_str64(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, var_refs));
            a64_strh(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, var_ref_count));
            a64_str64(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, cur_sp));
            a64_str64(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, cur_gc_obj));
            a64_strb(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, is_constructor));
            a64_ldr32(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
            a64_strh(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, arg_count));
            a64_ldrb(c, A64_X8, A64_X14, (int64_t)bf_g->fb_strict_off);
            a64_mov_ri32(c, A64_X7, (int32_t)bf_g->fb_strict_mask);
            a64_tst_rr(c, 0, A64_X8, A64_X7);
            a64_b_cond_lbl(c, A64_CC_EQ, gcf_strict0);
            a64_mov_ri32(c, A64_X8, 1);
            a64_strb(c, A64_X8, A64_X12, (int64_t)offsetof(JSStackFrame, is_strict_mode));
            a64_b_lbl(c, gcf_strict_done);
            tb_bind_label(c, gcf_strict0);
            a64_strb(c, A64_XZR, A64_X12, (int64_t)offsetof(JSStackFrame, is_strict_mode));
            tb_bind_label(c, gcf_strict_done);
            a64_str64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
            a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_b_lbl(c, gcf_have_sf);

            tb_bind_label(c, gcf_slow_sf);
            a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -64);
            a64_mov_sp(c, A64_FP, A64_SP);
            a64_str32(c, A64_X1, A64_SP, 16);
            a64_str32(c, A64_X2, A64_SP, 20);
            a64_stp64(c, A64_X5, A64_X9, A64_SP, 24);
            a64_stp64(c, A64_X10, A64_X11, A64_SP, 40);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
            a64_ldr32(c, A64_X1, A64_SP, 16);
            a64_ldr32(c, A64_X2, A64_SP, 20);
            a64_ldp64(c, A64_X5, A64_X9, A64_SP, 24);
            a64_ldp64(c, A64_X10, A64_X11, A64_SP, 40);
            a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 64);
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));

            tb_bind_label(c, gcf_have_sf);
            a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
            a64_add_ri(c, 1, A64_X13, A64_X5, 1);
            a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));

            a64_emit_materialize_borrowed_asm(c, 1);
            a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
            a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

            a64_sub_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_mov_sp(c, A64_FP, A64_SP);
            a64_str32(c, A64_X1, A64_SP, off_argc);
            a64_str32(c, A64_X2, A64_SP, off_ism);
            a64_str64(c, A64_X9, A64_SP, off_argv);
            a64_str64(c, A64_X10, A64_SP, off_fn);

            /* Initialize & link c_sf at [SP + off_csf .. off_csf + c_sf_sz - 1] */
            a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
            a64_str64(c, A64_X12, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, prev_frame));
            a64_str64(c, A64_X12, A64_SP, off_prev);
            a64_mov_ri64(c, A64_X14, JS_TAG_OBJECT);
            a64_stp_jsval(c, A64_X10, A64_X14, A64_SP,
                          off_csf + (int64_t)offsetof(JSStackFrame, cur_func));
            a64_str64(c, A64_X9, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, arg_buf));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, var_buf));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, var_refs));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, cur_pc));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, cur_sp));
            a64_str64(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, cur_gc_obj));
            a64_strh(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, var_ref_count));
            a64_strh(c, A64_X1, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, arg_count));
            a64_mov_ri32(c, A64_X12, 1);
            a64_strb(c, A64_X12, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, is_strict_mode));
            a64_strb(c, A64_XZR, A64_SP, off_csf + (int64_t)offsetof(JSStackFrame, is_constructor));
            a64_add_ri(c, 1, A64_X12, A64_SP, off_csf);
            a64_str64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));

            /* Invoke fn->u.cfunc.c_function.generic(ctx, this_val, argc, argv) directly! */
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 0, A64_X3, A64_X1);
            a64_mov_rr(c, 1, A64_X4, A64_X9);
            a64_tbnz_lbl(c, A64_X2, 0, gcf_meth_this);
            a64_movz(c, 1, A64_X1, 0, 0);
            a64_mov_ri64(c, A64_X2, JS_TAG_UNDEFINED);
            a64_b_lbl(c, gcf_do_call);
            tb_bind_label(c, gcf_meth_this);
            a64_ldp_jsval(c, A64_X1, A64_X2, A64_X9, -32);
            tb_bind_label(c, gcf_do_call);
            a64_blr(c, A64_X11);

            /* Unlink c_sf immediately (preserve X0:X1 return JSValue!) */
            a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_SP, off_prev);
            a64_str64(c, A64_X12, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));

            a64_cmp_ri(c, 0, A64_X1, JS_TAG_EXCEPTION);
            a64_b_cond_lbl(c, A64_CC_EQ, gcf_exc);

            a64_ldr64(c, A64_X9, A64_SP, off_argv);
            a64_ldr64(c, A64_X10, A64_SP, off_fn);
            a64_ldr32(c, A64_X12, A64_SP, off_argc);
            a64_ldr32(c, A64_X13, A64_SP, off_ism);
            a64_orr_rr(c, 0, A64_X14, A64_X12, A64_X13);
            a64_cbnz_lbl(c, 0, A64_X14, gcf_gen_commit);

            /* Zero-arg non-method fast commit */
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
            a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, gcf_free_fn0);
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, gcf_free_fn0);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X1, A64_X10);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
            a64_ldr64(c, A64_TJIT_SP, A64_SP, off_argv);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            /* General commit (argc > 0 or is_method): save return JSValue at [SP + off_ret] */
            tb_bind_label(c, gcf_gen_commit);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_SP, off_ret);
            a64_cbz_lbl(c, 0, A64_X12, gcf_args_done);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X1, A64_X9);
            a64_mov_rr(c, 0, A64_X2, A64_X12);
            a64_call_abs(c, free_vals_fn);
            a64_ldr64(c, A64_X9, A64_SP, off_argv);
            a64_ldr64(c, A64_X10, A64_SP, off_fn);

            tb_bind_label(c, gcf_args_done);
            a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, gcf_fn_rc1);
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_b_lbl(c, gcf_fn_done);

            tb_bind_label(c, gcf_fn_rc1);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_mov_rr(c, 1, A64_X1, A64_X10);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_obj);
            a64_ldr64(c, A64_X9, A64_SP, off_argv);

            tb_bind_label(c, gcf_fn_done);
            a64_ldr32(c, A64_X13, A64_SP, off_ism);
            a64_tbz_lbl(c, A64_X13, 0, gcf_store_m0);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_sub_ri(c, 1, A64_X1, A64_X9, 32);
            a64_mov_ri32(c, A64_X2, 1);
            a64_call_abs(c, free_vals_fn);
            a64_ldr64(c, A64_X9, A64_SP, off_argv);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, off_ret);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, gcf_store_m0);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, off_ret);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, gcf_exc);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_capture_backtrace_if_needed);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, frame_sz);
            a64_mov_ri32(c, A64_X0, 1);
            a64_ret(c);
        }

        /* Pure-ASM Zero-Frame Function.prototype.call(thisArg, ...args) Peeling Lane (AArch64) */
        tb_bind_label(c, cf_h_fncall);
        a64_bti_c(c);
        {
            int32_t fnc_fb = tb_new_label(c), fnc_this_ok = tb_new_label(c);
            int32_t fnc_rc_ok = tb_new_label(c), fnc_under = tb_new_label(c);
            int32_t fnc_ge_bor = tb_new_label(c), fnc_un_fast = tb_new_label(c);
            int32_t fnc_un_bmat = tb_new_label(c), fnc_do_call = tb_new_label(c);
            int32_t fnc_post = tb_new_label(c), fnc_exc = tb_new_label(c);

#ifdef QJS_DEBUGGER
            {
                int32_t fnc_dok = tb_new_label(c);
                a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
                a64_cbz_lbl(c, 1, A64_X12, fnc_dok);
                a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
                a64_cbnz_lbl(c, 1, A64_X13, fnc_fb);
                a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
                a64_cbz_lbl(c, 1, A64_X13, fnc_dok);
                a64_ldrb(c, A64_X13, A64_X12,
                         (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
                a64_cbnz_lbl(c, 0, A64_X13, fnc_fb);
                tb_bind_label(c, fnc_dok);
            }
#endif
            a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
            a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);
            a64_tbz_lbl(c, A64_X2, 0, fnc_fb);
            a64_cbz_lbl(c, 0, A64_X1, fnc_fb);
            a64_ldp_jsval(c, A64_X6, A64_X12, A64_X9, -32);
            a64_cmn_ri(c, 0, A64_X12, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);
            a64_ldrh(c, A64_X12, A64_X6, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X12, JS_CLASS_BYTECODE_FUNCTION);
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);
            a64_ldr64(c, A64_X11, A64_X6, (int64_t)offsetof(JSObject, u.func.function_bytecode));
            a64_cbz_lbl(c, 1, A64_X11, fnc_fb);
            a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
            a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);
            a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
            a64_cbz_lbl(c, 1, A64_X8, fnc_fb);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
            a64_cbnz_lbl(c, 0, A64_X12, fnc_fb);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
            a64_mov_ri32(c, A64_X13, TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE);
            a64_and_rr(c, 0, A64_X14, A64_X12, A64_X13);
            a64_cmp_ri(c, 0, A64_X14, TJIT_FLAG_FAST_CALL);
            a64_b_cond_lbl(c, A64_CC_NE, fnc_fb);

            a64_ldr32(c, A64_X13, A64_X9, 8);
            a64_cmn_ri(c, 0, A64_X13, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_EQ, fnc_this_ok);
            a64_tbz_lbl(c, A64_X12, 6, fnc_this_ok); /* TJIT_FLAG_USES_THIS == 64 */
            a64_ldrb(c, A64_X13, A64_X11, (int64_t)bfl->fb_strict_off);
            a64_mov_ri32(c, A64_X14, (int32_t)bfl->fb_strict_mask);
            a64_tst_rr(c, 0, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_EQ, fnc_fb);
            tb_bind_label(c, fnc_this_ok);

            a64_tbnz_lbl(c, A64_X2, 2, fnc_rc_ok);
            a64_ldr32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_LE, fnc_fb);
            a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
            a64_str32(c, A64_X13, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, fnc_rc_ok);

            a64_mov_rr(c, 1, A64_X10, A64_X6);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X9, 0);
            a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, -32);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_X9, -16);
            a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
            a64_stp_jsval(c, A64_X10, A64_X13, A64_X9, 0);
            a64_add_ri(c, 1, A64_X9, A64_X9, 16);
            a64_sub_ri(c, 0, A64_X1, A64_X1, 1);

            a64_mov_ri32(c, A64_X13, 2);
            a64_and_rr(c, 0, A64_X13, A64_X2, A64_X13);
            a64_lsl_ri(c, 0, A64_X14, A64_X13, 2);
            a64_orr_rr(c, 0, A64_X13, A64_X13, A64_X14);
            a64_mov_ri32(c, A64_X14, 8);
            a64_and_rr(c, 0, A64_X14, A64_X2, A64_X14);
            a64_lsr_ri(c, 0, A64_X14, A64_X14, 1);
            a64_orr_rr(c, 0, A64_X2, A64_X13, A64_X14);
            a64_mov_ri32(c, A64_X13, 1);
            a64_orr_rr(c, 0, A64_X2, A64_X2, A64_X13);

            a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -32);
            a64_mov_sp(c, A64_FP, A64_SP);
            a64_str64(c, A64_TJIT_SP, A64_SP, 16);

            a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
            a64_cmp_rr(c, 0, A64_X1, A64_X13);
            a64_b_cond_lbl(c, A64_CC_LO, fnc_under);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_HI, fnc_ge_bor);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_entry));
            a64_b_lbl(c, fnc_do_call);
            tb_bind_label(c, fnc_ge_bor);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_borrow_entry));
            a64_b_lbl(c, fnc_do_call);

            tb_bind_label(c, fnc_under);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LS, fnc_un_fast);
            a64_tbz_lbl(c, A64_X12, 20, fnc_un_bmat); /* TJIT_FLAG_BORROW_DCS == 1<<20 */
            tb_bind_label(c, fnc_un_fast);
            a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, fast_call_entry));
            a64_b_lbl(c, fnc_do_call);

            tb_bind_label(c, fnc_un_bmat);
            a64_bl_lbl(c, dcs_bmat_lbl);
            a64_b_lbl(c, fnc_post);

            tb_bind_label(c, fnc_do_call);
            a64_blr(c, A64_X15);

            tb_bind_label(c, fnc_post);
            a64_cbnz_lbl(c, 0, A64_X0, fnc_exc);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X3, A64_X4, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
            a64_ret(c);

            tb_bind_label(c, fnc_exc);
            a64_ldr64(c, A64_TJIT_SP, A64_SP, 16);
            a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
            a64_ret(c);

            tb_bind_label(c, fnc_fb);
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
        }

        tb_bind_label(c, cf_h_reentrant_c);
        a64_bti_c(c);
        a64_mov_rr(c, 1, A64_X8, A64_X15);
        a64_emit_materialize_borrowed_asm(c, 1);
        a64_mov_rr(c, 1, A64_X15, A64_X8);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);

        tb_bind_label(c, cf_h_direct_c);
        a64_bti_c(c);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -48);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str32(c, A64_X2, A64_SP, 20);
        a64_stp64(c, A64_X5, A64_X9, A64_SP, 24);
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_mov_rr(c, 0, A64_X3, A64_X2);
        a64_mov_rr(c, 0, A64_X2, A64_X1);
        a64_mov_rr(c, 1, A64_X1, A64_X9);
        a64_blr(c, A64_X15);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr32(c, A64_X2, A64_SP, 20);
        a64_ldp64(c, A64_X5, A64_X9, A64_SP, 24);
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 48);

        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
        a64_b_cond_lbl(c, A64_CC_GT, cf_exc_lbl);
        a64_tbz_lbl(c, A64_X2, 0, cf_m0_lbl);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);
        a64_ret(c);

        tb_bind_label(c, cf_m0_lbl);
        a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
        a64_ret(c);

        tb_bind_label(c, cf_exc_lbl);
        a64_mov_ri32(c, A64_X0, 1);
        a64_ret(c);
    }

    tb_bind_label(c, slow_lbl);
    a64_bti_c(c);
    a64_emit_materialize_borrowed_asm(c, 0);
    {
        int32_t sf_ok_lbl = tb_new_label(c);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -32);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_cbnz_lbl(c, 1, A64_X12, sf_ok_lbl);
        a64_str32(c, A64_X1, A64_SP, 16);
        a64_str32(c, A64_X2, A64_SP, 20);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        a64_ldr32(c, A64_X1, A64_SP, 16);
        a64_ldr32(c, A64_X2, A64_SP, 20);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        a64_ldr64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        tb_bind_label(c, sf_ok_lbl);
        a64_add_ri(c, 1, A64_X13, A64_X5, 1);
        a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_slow_call);
        a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
        a64_ret(c);
    }

    {
        int32_t dtr_go = tb_new_label(c);
        int32_t dtr_lane = tb_new_label(c);
        int32_t do_upg = tb_new_label(c);
        tb_bind_label(c, dcs_t2_cd_lbl);
        a64_bti_c(c);
#ifdef QJS_DEBUGGER
        {
            int32_t dtr_dok = tb_new_label(c);
            a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
            a64_cbz_lbl(c, 1, A64_X12, dtr_dok);
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
            a64_cbnz_lbl(c, 1, A64_X13, slow_lbl);
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
            a64_cbz_lbl(c, 1, A64_X13, dtr_dok);
            a64_ldrb(c, A64_X13, A64_X12,
                     (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
            a64_cbnz_lbl(c, 0, A64_X13, slow_lbl);
            tb_bind_label(c, dtr_dok);
        }
#endif
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
        a64_cbz_lbl(c, 0, A64_X12, dtr_go);
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
        a64_b_cond_lbl(c, A64_CC_EQ, do_upg);

        tb_bind_label(c, dtr_go);
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
        a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_entry_off));
        a64_cbz_lbl(c, 0, A64_X12, dtr_lane);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, entry));
        a64_add_rr(c, 1, A64_X15, A64_X15, A64_X12);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);

        tb_bind_label(c, dtr_lane);
        {
            int32_t dtr_dcs = tb_new_label(c);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_bkt));
            a64_cbz_lbl(c, 0, A64_X12, dtr_dcs);
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)&jrt->folded_prologues[0]);
            a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
            a64_ldr64(c, A64_IP0, A64_X13, 0);
            a64_cbz_lbl(c, 1, A64_IP0, dtr_dcs);
            a64_br(c, A64_IP0);
            tb_bind_label(c, dtr_dcs);
        }
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, dcs_lane_idx));
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)&jrt->dcs_lanes[0]);
        a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
        a64_ldr64(c, A64_X15, A64_X13, 0);
        a64_cbz_lbl(c, 1, A64_X15, slow_lbl);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);

        tb_bind_label(c, do_upg);
        a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -64);
        a64_mov_sp(c, A64_FP, A64_SP);
        a64_stp64(c, A64_X1, A64_X2, A64_SP, 16);
        a64_stp64(c, A64_X3, A64_X5, A64_SP, 32);
        a64_stp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_mov_rr(c, 1, A64_X0, A64_X10);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_tier2_upgrade);
        a64_mov_rr(c, 1, A64_X8, A64_X0);
        a64_ldp64(c, A64_X1, A64_X2, A64_SP, 16);
        a64_ldp64(c, A64_X3, A64_X5, A64_SP, 32);
        a64_ldp64(c, A64_X9, A64_X10, A64_SP, 48);
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));
        a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 64);
        a64_cbz_lbl(c, 1, A64_X8, slow_lbl);
        {
            int32_t b_ok2 = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LS, b_ok2);
            a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
            a64_tbnz_lbl(c, A64_X12, 20, b_ok2);
            a64_emit_materialize_borrowed_asm(c, 1);
            tb_bind_label(c, b_ok2);
        }
        a64_b_lbl(c, dtr_go);
    }

    /* Out-of-line Materializer Trampoline when !TJIT_FLAG_BORROW_DCS (zero C calls, zero stack spills) */
    tb_bind_label(c, dcs_bmat_lbl);
    a64_bti_c(c);
    a64_emit_materialize_borrowed_asm(c, 1);
    {
        int32_t bm_use_de = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_entry_off));
        a64_cbnz_lbl(c, 0, A64_X12, bm_use_de);
        a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, folded_bkt));
        a64_cbnz_lbl(c, 0, A64_X12, bm_use_de);
        a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
        a64_cmp_rr(c, 0, A64_X1, A64_X12);
        a64_b_cond_lbl(c, A64_CC_HS, bm_use_de);
        a64_b_lbl(c, dcs_go_lbl);
        tb_bind_label(c, bm_use_de);
        a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_entry));
        a64_cbz_lbl(c, 1, A64_X15, slow_lbl);
        a64_mov_rr(c, 1, A64_IP0, A64_X15);
        a64_br(c, A64_IP0);
    }

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_direct_call_stub");
    if (rx) {
        jrt->direct_call_stub = rx;
        jrt->direct_call_t2_stub = rx;
        jrt->direct_call_borrow_stub = rx;
        jrt->direct_call_borrow_t2_stub = rx;
        jrt->dcs_lanes[0] = rx + buf.labels[lane_tiny_nothis];
        jrt->dcs_lanes[1] = rx + buf.labels[lane_tiny_this];
        jrt->dcs_lanes[2] = rx + buf.labels[lane_compact];
        jrt->dcs_lanes[3] = rx + buf.labels[lane_general];
        jrt->dcs_lanes[4] = rx + buf.labels[lane_fclosure];
        jrt->dcs_lanes[5] = rx + buf.labels[slow_lbl];
        jrt->dcs_lanes[6] = rx + buf.labels[lane_tiny_nr_nothis];
        jrt->dcs_lanes[7] = rx + buf.labels[lane_tiny_nr_this];
        jrt->dcs_t2_cd_tramp = rx + buf.labels[dcs_t2_cd_lbl];
        jrt->dcs_bmat_tramp = rx + buf.labels[dcs_bmat_lbl];
        jrt->dcs_cfunc_fast_entry = rx + buf.labels[do_cfunc_lbl];
        jrt->dcs_cf_generic_c = rx + buf.labels[cf_h_generic_c];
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

/* Pre-Decoded Lightweight Direct Call Lanes (`jrt->light_call_lanes[0..8]`) */
/* AM1b: Shared Zero-C-Frame Pure-ASM Map/Set OP_for_of_next Stub (AArch64)
 * C ABI compatible signature: (X0 = ctx, X1 = sp_iter, X2 = sp_out) -> W0 = 0 (yielded),
 * tail-branches with LR intact to tjit_for_of_next_map_set_direct on done/tombstone/entries. */
