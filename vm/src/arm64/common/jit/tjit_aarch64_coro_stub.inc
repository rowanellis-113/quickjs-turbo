/*
 * QuickJS-Turbo AArch64 Sync Generator for-of Resume RX Stub
 * Included from tjit_promise_coro.inc after JSGeneratorData is complete.
 */

static uint8_t *tjit_a64_ensure_gen_for_of_next_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->gen_for_of_next_stub)
        return jrt->gen_for_of_next_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    int32_t fb_lbl = tb_new_label(c);
    int32_t tail_lbl = tb_new_label(c);
    const int32_t PGST_OFF = (int32_t)((sizeof(JSGeneratorData) + 15u) & ~15u);

    a64_bti_c(c);
    /* 1. Verify cached generator next C function: jrt->gen_next_ctx == X20 && sp[offset+1] == gen_next_cfunc_obj */
    a64_mov_ri64(c, A64_X8, (uint64_t)(uintptr_t)&jrt->gen_next_ctx);
    a64_ldr64(c, A64_X8, A64_X8, 0);
    a64_cmp_rr(c, 1, A64_X8, A64_TJIT_CTX);
    a64_b_cond_lbl(c, A64_CC_NE, fb_lbl);

    a64_ldp_jsval(c, A64_X9, A64_X10, A64_X1, 16);
    a64_cmn_ri(c, 0, A64_X10, 1);
    a64_b_cond_lbl(c, A64_CC_NE, fb_lbl);
    a64_mov_ri64(c, A64_X8, (uint64_t)(uintptr_t)&jrt->gen_next_cfunc_obj);
    a64_ldr64(c, A64_X8, A64_X8, 0);
    a64_cmp_rr(c, 1, A64_X8, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, fb_lbl);

    /* 2. Load gs = go->u.generator_data (X8), verify state == SUSPENDED_YIELD && !throw_flag */
    a64_ldr64(c, A64_X8, A64_X0, (int64_t)offsetof(JSObject, u.generator_data));
    a64_cbz_lbl(c, 1, A64_X8, fb_lbl);
    if (sizeof(((JSGeneratorData *)0)->state) == 4)
        a64_ldr32(c, A64_X10, A64_X8, (int64_t)offsetof(JSGeneratorData, state));
    else
        a64_ldrb(c, A64_X10, A64_X8, (int64_t)offsetof(JSGeneratorData, state));
    a64_cmp_ri(c, 0, A64_X10, JS_GENERATOR_STATE_SUSPENDED_YIELD);
    a64_b_cond_lbl(c, A64_CC_HI, fb_lbl);

    if (sizeof(((JSGeneratorData *)0)->func_state.throw_flag) == 4)
        a64_ldr32(c, A64_X10, A64_X8, (int64_t)offsetof(JSGeneratorData, func_state.throw_flag));
    else
        a64_ldrb(c, A64_X10, A64_X8, (int64_t)offsetof(JSGeneratorData, func_state.throw_flag));
    a64_cbnz_lbl(c, 0, A64_X10, fb_lbl);

    /* 3. Load gsf = &gs->func_state.frame (X9), gfn, gb (X10), gjc (X11), pgst (X7) */
    a64_add_ri(c, 1, A64_X9, A64_X8, (int64_t)offsetof(JSGeneratorData, func_state.frame));
    a64_ldp_jsval(c, A64_X10, A64_X11, A64_X9, (int32_t)offsetof(JSStackFrame, cur_func));
    a64_cmn_ri(c, 0, A64_X11, 1);
    a64_b_cond_lbl(c, A64_CC_NE, fb_lbl);
    a64_ldrh(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_GENERATOR_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, fb_lbl);
    a64_ldr64(c, A64_X10, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));
    a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
    a64_cbz_lbl(c, 1, A64_X11, fb_lbl);
    a64_ldrb(c, A64_X12, A64_X11, (int64_t)offsetof(TJitCode, disabled));
    a64_cbnz_lbl(c, 0, A64_X12, fb_lbl);
    {
        int32_t g_cd_ok = tb_new_label(c);
        a64_ldr32(c, A64_X12, A64_X11, (int64_t)offsetof(TJitCode, tier2_countdown));
        a64_cbz_lbl(c, 0, A64_X12, g_cd_ok);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_EQ, fb_lbl);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X11, (int64_t)offsetof(TJitCode, tier2_countdown));
        tb_bind_label(c, g_cd_ok);
    }

    /* Verify embedded pgst is warmed (pgst->b == gb && pgst->sf == gsf) */
    a64_add_ri(c, 1, A64_X7, A64_X8, PGST_OFF);
    a64_ldr64(c, A64_X12, A64_X7, (int64_t)offsetof(TJitState, b));
    a64_cmp_rr(c, 1, A64_X12, A64_X10);
    a64_b_cond_lbl(c, A64_CC_NE, fb_lbl);
    a64_ldr64(c, A64_X12, A64_X7, (int64_t)offsetof(TJitState, sf));
    a64_cmp_rr(c, 1, A64_X12, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, fb_lbl);

    /* 4. Check interrupt_counter > 1 & native stack margin */
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_cmp_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, fb_lbl);
    a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(JSRuntime, stack_limit));
    a64_add_ri(c, 1, A64_X13, A64_X13, 3072 * TJIT_STACK_MARGIN_SCALE);
    a64_mov_sp(c, A64_X14, A64_SP);
    a64_cmp_rr(c, 1, A64_X14, A64_X13);
    a64_b_cond_lbl(c, A64_CC_LO, fb_lbl);

    /* 5. Match want = (gsf->cur_pc - gb->byte_code_buf) against gjc->last_resume_pc_off or binary-search resume_tab */
    {
        int32_t rs_hit = tb_new_label(c), rs_loop = tb_new_label(c);
        int32_t rs_gt = tb_new_label(c), rs_found = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_X9, (int64_t)offsetof(JSStackFrame, cur_pc));
        a64_ldr64(c, A64_X13, A64_X10, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        a64_sub_rr(c, 1, A64_X12, A64_X12, A64_X13); /* X12 = want */
        a64_cbz_lbl(c, 1, A64_X12, fb_lbl);
        a64_ldr32(c, A64_X13, A64_X11, (int64_t)offsetof(TJitCode, last_resume_pc_off));
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, rs_hit);

        /* Binary search gjc->resume_tab using X4=rtab, W5=lo, W6=hi, X14=mid, X15=entry_ptr */
        a64_ldr64(c, A64_X4, A64_X11, (int64_t)offsetof(TJitCode, resume_tab));
        a64_cbz_lbl(c, 1, A64_X4, fb_lbl);
        a64_movz(c, 0, A64_X5, 0, 0);
        a64_ldrh(c, A64_X6, A64_X11, (int64_t)offsetof(TJitCode, resume_cnt));
        tb_bind_label(c, rs_loop);
        a64_cmp_rr(c, 0, A64_X5, A64_X6);
        a64_b_cond_lbl(c, A64_CC_HS, fb_lbl);
        a64_add_rr(c, 0, A64_X14, A64_X5, A64_X6);
        a64_lsr_ri(c, 0, A64_X14, A64_X14, 1); /* mid */
        a64_add_ext64(c, A64_X15, A64_X4, A64_X14, 3);
        a64_ldr32(c, A64_X13, A64_X15, 0); /* rtab[mid].pc_off */
        a64_cmp_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, rs_found);
        a64_b_cond_lbl(c, A64_CC_HI, rs_gt);
        a64_mov_rr(c, 0, A64_X6, A64_X14);
        a64_b_lbl(c, rs_loop);
        tb_bind_label(c, rs_gt);
        a64_add_ri(c, 0, A64_X5, A64_X14, 1);
        a64_b_lbl(c, rs_loop);

        tb_bind_label(c, rs_found);
        a64_str32(c, A64_X12, A64_X11, (int64_t)offsetof(TJitCode, last_resume_pc_off));
        a64_ldr32(c, A64_X13, A64_X15, 4);
        a64_str32(c, A64_X13, A64_X11, (int64_t)offsetof(TJitCode, last_resume_code_off));
        tb_bind_label(c, rs_hit);
    }

    /* 6. Hot Zero-C-Call Generator Resume! Allocate 64B native frame:
     *    [0..15]: FP, LR | [16..31]: X8(gs), X9(gsf) | [32..47]: X11(gjc), X7(pgst) | [48..55]: W2(offset), X3(after_pc) */
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -64);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_stp64(c, A64_X8, A64_X9, A64_SP, 16);
    a64_stp64(c, A64_X11, A64_X7, A64_SP, 32);
    a64_str32(c, A64_X2, A64_SP, 48);
    a64_str64(c, A64_X3, A64_SP, 56);

    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    {
        int32_t gfn_sf_ok = tb_new_label(c);
        a64_cbnz_lbl(c, 1, A64_X12, gfn_sf_ok);
        a64_sub_ri(c, 1, A64_X13, A64_X3, 2);
        a64_str64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        a64_ldp64(c, A64_X8, A64_X9, A64_SP, 16);
        a64_ldp64(c, A64_X11, A64_X7, A64_SP, 32);
        a64_ldr64(c, A64_X3, A64_SP, 56);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        tb_bind_label(c, gfn_sf_ok);
    }
    a64_str64(c, A64_X3, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));

    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

    /* Push (JS_UNDEFINED, GEN_MAGIC_NEXT) onto gsf->cur_sp only when state == SUSPENDED_YIELD */
    {
        int32_t g_skip_push = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_X9, (int64_t)offsetof(JSStackFrame, cur_sp));
        if (sizeof(((JSGeneratorData *)0)->state) == 4)
            a64_ldr32(c, A64_X13, A64_X8, (int64_t)offsetof(JSGeneratorData, state));
        else
            a64_ldrb(c, A64_X13, A64_X8, (int64_t)offsetof(JSGeneratorData, state));
        a64_cbz_lbl(c, 0, A64_X13, g_skip_push);
        a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
        a64_stp_jsval(c, A64_XZR, A64_X13, A64_X12, -16);
        a64_mov_ri32(c, A64_X14, GEN_MAGIC_NEXT);
        a64_stp_jsval(c, A64_X14, A64_XZR, A64_X12, 0);
        a64_add_ri(c, 1, A64_X12, A64_X12, 16);
        tb_bind_label(c, g_skip_push);
        a64_str64(c, A64_XZR, A64_X9, (int64_t)offsetof(JSStackFrame, cur_sp));
        a64_str64(c, A64_X12, A64_X7, (int64_t)offsetof(TJitState, sp));
    }

    a64_mov_ri32(c, A64_X13, JS_GENERATOR_STATE_EXECUTING);
    if (sizeof(((JSGeneratorData *)0)->state) == 4)
        a64_str32(c, A64_X13, A64_X8, (int64_t)offsetof(JSGeneratorData, state));
    else
        a64_strb(c, A64_X13, A64_X8, (int64_t)offsetof(JSGeneratorData, state));

    /* Link gsf into rt->current_stack_frame */
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, current_stack_frame));
    a64_str64(c, A64_X13, A64_X9, (int64_t)offsetof(JSStackFrame, prev_frame));
    a64_str64(c, A64_X9, A64_X12, (int64_t)offsetof(JSRuntime, current_stack_frame));

    /* Compute entry_pc = gjc->entry + gjc->last_resume_code_off and invoke gjc->entry(pgst) */
    a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(TJitCode, entry));
    a64_ldr32(c, A64_X15, A64_X11, (int64_t)offsetof(TJitCode, last_resume_code_off));
    a64_add_rr(c, 1, A64_X15, A64_X14, A64_X15);
    a64_str64(c, A64_X15, A64_X7, (int64_t)offsetof(TJitState, pc));
    a64_mov_ri32(c, A64_X13, TJIT_EXIT_BAILOUT);
    a64_str32(c, A64_X13, A64_X7, (int64_t)offsetof(TJitState, exit_kind));

    a64_mov_rr(c, 1, A64_X0, A64_X7);
    a64_blr(c, A64_X14);

    a64_ldp64(c, A64_X8, A64_X9, A64_SP, 16);
    a64_ldp64(c, A64_X11, A64_X7, A64_SP, 32);

    /* Unlink rt->current_stack_frame = gsf->prev_frame */
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X13, A64_X9, (int64_t)offsetof(JSStackFrame, prev_frame));
    a64_str64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, current_stack_frame));

    a64_ldr32(c, A64_X12, A64_X7, (int64_t)offsetof(TJitState, exit_kind));
    a64_cmp_ri(c, 0, A64_X12, TJIT_EXIT_YIELD);
    a64_b_cond_lbl(c, A64_CC_NE, tail_lbl);
    a64_ldp_jsval(c, A64_X12, A64_X13, A64_X7, (int32_t)offsetof(TJitState, result));
    a64_cbnz_lbl(c, 0, A64_X13, tail_lbl); /* JS_TAG_INT == 0 */
    a64_cmp_ri(c, 0, A64_X12, FUNC_RET_YIELD);
    a64_b_cond_lbl(c, A64_CC_NE, tail_lbl);

    /* Fast FUNC_RET_YIELD transfer: g_sp[-1] -> caller sp[0], sp[1] = JS_FALSE */
    a64_str32(c, A64_XZR, A64_X11, (int64_t)offsetof(TJitCode, bailout_streak));
    a64_ldr64(c, A64_X12, A64_X7, (int64_t)offsetof(TJitState, pc));
    a64_str64(c, A64_X12, A64_X9, (int64_t)offsetof(JSStackFrame, cur_pc));
    a64_ldr64(c, A64_X12, A64_X7, (int64_t)offsetof(TJitState, sp));
    a64_str64(c, A64_X12, A64_X9, (int64_t)offsetof(JSStackFrame, cur_sp));
    a64_mov_ri32(c, A64_X13, JS_GENERATOR_STATE_SUSPENDED_YIELD);
    if (sizeof(((JSGeneratorData *)0)->state) == 4)
        a64_str32(c, A64_X13, A64_X8, (int64_t)offsetof(JSGeneratorData, state));
    else
        a64_strb(c, A64_X13, A64_X8, (int64_t)offsetof(JSGeneratorData, state));

    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X12, -16);
    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_X12, -16);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    a64_mov_ri64(c, A64_X14, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_SP, 16);
    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 64);
    a64_movz(c, 0, A64_X0, 0, 0);
    a64_ret(c);

    /* Completion / YIELD_STAR / exception / bailout tail: tjit_finish_gen_for_of_tail(ctx, sp, offset, gs, gjc, pgst) */
    tb_bind_label(c, tail_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_SP);
    a64_ldr32(c, A64_X2, A64_SP, 48);
    a64_mov_rr(c, 1, A64_X3, A64_X8);
    a64_mov_rr(c, 1, A64_X4, A64_X11);
    a64_mov_rr(c, 1, A64_X5, A64_X7);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_finish_gen_for_of_tail);
    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 64);
    a64_ret(c);

    /* Cold/initial miss -> invoke tjit_for_of_next_gen_direct(ctx, sp, offset) */
    tb_bind_label(c, fb_lbl);
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -32);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_str32(c, A64_X2, A64_SP, 16);
    a64_str64(c, A64_X3, A64_SP, 24);
    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    {
        int32_t gfb_sf_ok = tb_new_label(c);
        a64_cbnz_lbl(c, 1, A64_X12, gfb_sf_ok);
        a64_sub_ri(c, 1, A64_X13, A64_X3, 2);
        a64_str64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        a64_ldr32(c, A64_X2, A64_SP, 16);
        a64_ldr64(c, A64_X3, A64_SP, 24);
        a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
        tb_bind_label(c, gfb_sf_ok);
    }
    a64_str64(c, A64_X3, A64_X12, (int64_t)offsetof(JSStackFrame, cur_pc));
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_TJIT_SP);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_for_of_next_gen_direct);
    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 32);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_gen_for_of_next_stub");
    tb_free(&buf);
    if (rx)
        jrt->gen_for_of_next_stub = rx;
    return rx;
}
