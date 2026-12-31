/* QuickJS-Turbo x86-64 TJIT Coroutine Resume Stub */
if (jrt->gen_for_of_next_stub)
    return jrt->gen_for_of_next_stub;
TJitBuf buf;
tb_init(&buf);
TJitBuf *c = &buf;
int32_t fb_lbl = tb_new_label(c), tail_lbl = tb_new_label(c);
const int32_t PGST_OFF = (int32_t)((sizeof(JSGeneratorData) + 15u) & ~15u);

x_arch_entry(c);
/* 1. Verify cached generator next C function (jrt->gen_next_ctx == R12 && sp[offset+1] == gen_next_cfunc_obj) */
x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)&jrt->gen_next_ctx);
x_cmp64_mr(c, X_R8, 0, X_R12);
x_jcc(c, X_CC_NE, fb_lbl);
x_cmp32_mi(c, X_RSI, 24, JS_TAG_OBJECT);
x_jcc(c, X_CC_NE, fb_lbl);
x_mov_rm(c, X_R9, X_RSI, 16);
x_mov_ri64(c, X_R8, (uint64_t)(uintptr_t)&jrt->gen_next_cfunc_obj);
x_cmp64_mr(c, X_R8, 0, X_R9);
x_jcc(c, X_CC_NE, fb_lbl);

/* 2. Load gs = go->u.generator_data, verify state in {SUSPENDED_START(0), SUSPENDED_YIELD(1)} && !throw_flag */
_Static_assert(JS_GENERATOR_STATE_SUSPENDED_START == 0 && JS_GENERATOR_STATE_SUSPENDED_YIELD == 1,
               "gen state order");
x_mov_rm(c, X_R8, X_RAX, offsetof(JSObject, u.generator_data));
x_test64_rr(c, X_R8, X_R8);
x_jcc(c, X_CC_E, fb_lbl);
if (sizeof(((JSGeneratorData *)0)->state) == 4)
    x_cmp32_mi(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_SUSPENDED_YIELD);
else
    x_cmp8_mi(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_SUSPENDED_YIELD);
x_jcc(c, X_CC_A, fb_lbl);
if (sizeof(((JSGeneratorData *)0)->func_state.throw_flag) == 4)
    x_cmp32_mi(c, X_R8, offsetof(JSGeneratorData, func_state.throw_flag), 0);
else
    x_cmp8_mi(c, X_R8, offsetof(JSGeneratorData, func_state.throw_flag), 0);
x_jcc(c, X_CC_NE, fb_lbl);

/* 3. Load gsf (&gs->func_state.frame), gfn, gb, gjc, and pgst */
x_lea(c, X_R9, X_R8, offsetof(JSGeneratorData, func_state.frame));
x_cmp32_mi(c, X_R9, offsetof(JSStackFrame, cur_func) + 8, JS_TAG_OBJECT);
x_jcc(c, X_CC_NE, fb_lbl);
x_mov_rm(c, X_R10, X_R9, offsetof(JSStackFrame, cur_func));
x_movzx16_rm(c, X_R11, X_R10, offsetof(JSObject, class_id));
x_cmp32_ri(c, X_R11, JS_CLASS_GENERATOR_FUNCTION);
x_jcc(c, X_CC_NE, fb_lbl);
x_mov_rm(c, X_R10, X_R10, offsetof(JSObject, u.func.function_bytecode)); /* gb */
x_mov_rm(c, X_R11, X_R10, offsetof(JSFunctionBytecode, tjit_code));      /* gjc */
x_test64_rr(c, X_R11, X_R11);
x_jcc(c, X_CC_E, fb_lbl);
x_cmp8_mi(c, X_R11, offsetof(TJitCode, disabled), 0);
x_jcc(c, X_CC_NE, fb_lbl);
{
    int32_t g_cd_ok = tb_new_label(c);
    x_cmp32_mi(c, X_R11, offsetof(TJitCode, tier2_countdown), 1);
    x_jcc(c, X_CC_E, fb_lbl);
    x_jcc(c, X_CC_B, g_cd_ok);
    x_sub32_mi(c, X_R11, offsetof(TJitCode, tier2_countdown), 1);
    tb_bind(c, g_cd_ok);
}

/* Verify embedded pgst is already warmed (pgst->b == gb && pgst->sf == gsf) */
x_lea(c, X_RDI, X_R8, PGST_OFF);
x_cmp64_mr(c, X_RDI, offsetof(TJitState, b), X_R10);
x_jcc(c, X_CC_NE, fb_lbl);
x_cmp64_mr(c, X_RDI, offsetof(TJitState, sf), X_R9);
x_jcc(c, X_CC_NE, fb_lbl);

/* 4. Check interrupt_counter > 1 & native stack margin */
x_cmp32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
x_jcc(c, X_CC_LE, fb_lbl);
x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, stack_limit));
x_add64_ri(c, X_RAX, 3072 * TJIT_STACK_MARGIN_SCALE);
x_cmp64_rr(c, X_RSP, X_RAX);
x_jcc(c, X_CC_B, fb_lbl);

/* 5. Match gsf->cur_pc - gb->byte_code_buf against gjc->last_resume_pc_off,
     *    or binary-search gjc->resume_tab inline for multi-yield generators (js-tokens)! */
{
    int32_t rs_hit = tb_new_label(c), rs_loop = tb_new_label(c), rs_gt = tb_new_label(c),
            rs_found = tb_new_label(c);
    x_mov_rm(c, X_RAX, X_R9, offsetof(JSStackFrame, cur_pc));
    x_mov_rm(c, X_RSI, X_R10, offsetof(JSFunctionBytecode, byte_code_buf));
    x_sub64_rr(c, X_RAX, X_RSI);
    x_jcc(c, X_CC_E, fb_lbl);
    x_mov32_rm(c, X_RSI, X_R11, offsetof(TJitCode, last_resume_pc_off));
    x_cmp64_rr(c, X_RAX, X_RSI);
    x_jcc(c, X_CC_E, rs_hit);

    /* Binary search gjc->resume_tab (8B entries: uint32_t pc_off, uint32_t code_off)
         * Preserve RDX (offset), RCX (after_pc), R8 (gs), R9 (gsf), R11 (gjc), RDI (pgst);
         * R10 is no longer needed once RAX = want is computed! */
    x_mov_rm(c, X_R10, X_R11, offsetof(TJitCode, resume_tab));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, fb_lbl);
    x_push(c, X_RDX);
    x_push(c, X_RCX);
    x_xor32_rr(c, X_RDX, X_RDX);                                   /* lo = 0 */
    x_movzx16_rm(c, X_RCX, X_R11, offsetof(TJitCode, resume_cnt)); /* hi = resume_cnt */
    tb_bind(c, rs_loop);
    x_cmp32_rr(c, X_RDX, X_RCX);
    if (1) {
        int32_t rs_miss = tb_new_label(c);
        x_jcc(c, X_CC_AE, rs_miss);
        x_lea(c, X_RSI, X_RDX, 0);
        x_add32_rr(c, X_RSI, X_RCX);
        x_shr32_ri(c, X_RSI, 1); /* mid = (lo + hi) >> 1 */
        /* Compare rtab[mid].pc_off (at [R10 + RSI*8]) vs EAX (want) */
        x_shl64_ri(c, X_RSI, 3);
        x_add64_rr(c, X_RSI, X_R10);
        x_cmp32_rm(c, X_RAX, X_RSI, 0);
        x_jcc(c, X_CC_E, rs_found);
        x_jcc(c, X_CC_A, rs_gt);
        /* rtab[mid].pc_off > want -> hi = mid */
        x_sub64_rr(c, X_RSI, X_R10);
        x_shr32_ri(c, X_RSI, 3);
        x_mov32_rr(c, X_RCX, X_RSI);
        x_jmp(c, rs_loop);
        tb_bind(c, rs_gt);
        /* rtab[mid].pc_off < want -> lo = mid + 1 */
        x_sub64_rr(c, X_RSI, X_R10);
        x_shr32_ri(c, X_RSI, 3);
        x_lea(c, X_RDX, X_RSI, 1);
        x_jmp(c, rs_loop);

        tb_bind(c, rs_miss);
        x_pop(c, X_RCX);
        x_pop(c, X_RDX);
        x_jmp(c, fb_lbl);
    }
    tb_bind(c, rs_found);
    x_mov32_mr(c, X_R11, offsetof(TJitCode, last_resume_pc_off), X_RAX);
    x_mov32_rm(c, X_RAX, X_RSI, 4);
    x_mov32_mr(c, X_R11, offsetof(TJitCode, last_resume_code_off), X_RAX);
    x_pop(c, X_RCX);
    x_pop(c, X_RDX);
    tb_bind(c, rs_hit);
}

/* === HOT ZERO-C-CALL GENERATOR RESUME! === */
x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
{
    int32_t gfn_sf_ok = tb_new_label(c);
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, gfn_sf_ok);
    x_sub64_ri(c, X_RSP, 56);
    x_mov_mr(c, X_RSP, 0, X_R8);
    x_mov_mr(c, X_RSP, 8, X_R9);
    x_mov_mr(c, X_RSP, 16, X_R11);
    x_mov_mr(c, X_RSP, 24, X_RDI);
    x_mov_mr(c, X_RSP, 32, X_RDX);
    x_mov_mr(c, X_RSP, 40, X_RCX);
    x_lea(c, X_RAX, X_RCX, -2);
    x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
    x_mov_rr(c, X_RDI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R8, X_RSP, 0);
    x_mov_rm(c, X_R9, X_RSP, 8);
    x_mov_rm(c, X_R11, X_RSP, 16);
    x_mov_rm(c, X_RDI, X_RSP, 24);
    x_mov_rm(c, X_RDX, X_RSP, 32);
    x_mov_rm(c, X_RCX, X_RSP, 40);
    x_add64_ri(c, X_RSP, 56);
    x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
    tb_bind(c, gfn_sf_ok);
}
x_mov_mr(c, X_RAX, offsetof(JSStackFrame, cur_pc), X_RCX);

x_sub64_ri(c, X_RSP, 56);        /* 56 + 8 ret = 64B (16B aligned!) */
x_mov_mr(c, X_RSP, 0, X_R8);     /* gs */
x_mov_mr(c, X_RSP, 8, X_R9);     /* gsf */
x_mov_mr(c, X_RSP, 16, X_R11);   /* gjc */
x_mov_mr(c, X_RSP, 24, X_RDI);   /* pgst */
x_mov32_mr(c, X_RSP, 32, X_RDX); /* offset */

x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);

/* Push (JS_UNDEFINED, GEN_MAGIC_NEXT) onto gsf->cur_sp only when state == SUSPENDED_YIELD */
{
    int32_t g_skip_push = tb_new_label(c);
    x_mov_rm(c, X_RAX, X_R9, offsetof(JSStackFrame, cur_sp));
    if (sizeof(((JSGeneratorData *)0)->state) == 4)
        x_cmp32_mi(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_SUSPENDED_START);
    else
        x_cmp8_mi(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_SUSPENDED_START);
    x_jcc(c, X_CC_E, g_skip_push);
    x_mov_mi32(c, X_RAX, -16, 0);
    x_mov_mi32(c, X_RAX, -8, JS_TAG_UNDEFINED);
    x_mov_mi32(c, X_RAX, 0, GEN_MAGIC_NEXT);
    x_mov_mi32(c, X_RAX, 8, JS_TAG_INT);
    x_add64_ri(c, X_RAX, 16);
    tb_bind(c, g_skip_push);
    x_xor32_rr(c, X_RCX, X_RCX);
    x_mov_mr(c, X_R9, offsetof(JSStackFrame, cur_sp), X_RCX);
    x_mov_mr(c, X_RDI, offsetof(TJitState, sp), X_RAX);
}

if (sizeof(((JSGeneratorData *)0)->state) == 4)
    x_mov32_mi32(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_EXECUTING);
else {
    x_mov8_mi(c, X_R8, (int32_t)offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_EXECUTING);
}

/* Link gsf into rt->current_stack_frame */
x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, rt));
x_mov_rm(c, X_RDX, X_RCX, offsetof(JSRuntime, current_stack_frame));
x_mov_mr(c, X_R9, offsetof(JSStackFrame, prev_frame), X_RDX);
x_mov_mr(c, X_RCX, offsetof(JSRuntime, current_stack_frame), X_R9);

/* Compute entry_pc = gjc->entry + gjc->last_resume_code_off */
x_mov_rm(c, X_RAX, X_R11, offsetof(TJitCode, entry));
x_mov32_rm(c, X_RDX, X_R11, offsetof(TJitCode, last_resume_code_off));
x_add64_rr(c, X_RDX, X_RAX);
x_mov_mr(c, X_RDI, offsetof(TJitState, pc), X_RDX);
x_mov32_mi32(c, X_RDI, offsetof(TJitState, exit_kind), TJIT_EXIT_BAILOUT);

x_call_reg(c, X_RAX);

x_mov_rm(c, X_R8, X_RSP, 0);
x_mov_rm(c, X_R9, X_RSP, 8);
x_mov_rm(c, X_R11, X_RSP, 16);
x_mov_rm(c, X_RDI, X_RSP, 24);

/* Unlink rt->current_stack_frame = gsf->prev_frame */
x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, rt));
x_mov_rm(c, X_RDX, X_R9, offsetof(JSStackFrame, prev_frame));
x_mov_mr(c, X_RCX, offsetof(JSRuntime, current_stack_frame), X_RDX);

x_cmp32_mi(c, X_RDI, offsetof(TJitState, exit_kind), TJIT_EXIT_YIELD);
x_jcc(c, X_CC_NE, tail_lbl);
x_cmp32_mi(c, X_RDI, offsetof(TJitState, result) + 8, JS_TAG_INT);
x_jcc(c, X_CC_NE, tail_lbl);
x_cmp32_mi(c, X_RDI, offsetof(TJitState, result), FUNC_RET_YIELD);
x_jcc(c, X_CC_NE, tail_lbl);

/* Fast FUNC_RET_YIELD transfer: g_sp[-1] -> caller sp[0], sp[1] = JS_FALSE */
x_mov32_mi32(c, X_R11, offsetof(TJitCode, bailout_streak), 0);
x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitState, pc));
x_mov_mr(c, X_R9, offsetof(JSStackFrame, cur_pc), X_RAX);
x_mov_rm(c, X_RCX, X_RDI, offsetof(TJitState, sp));
x_mov_mr(c, X_R9, offsetof(JSStackFrame, cur_sp), X_RCX);
if (sizeof(((JSGeneratorData *)0)->state) == 4)
    x_mov32_mi32(c, X_R8, offsetof(JSGeneratorData, state), JS_GENERATOR_STATE_SUSPENDED_YIELD);
else {
    x_mov8_mi(c, X_R8, (int32_t)offsetof(JSGeneratorData, state),
              JS_GENERATOR_STATE_SUSPENDED_YIELD);
}

x_load_jsval(c, X_RAX, X_RDX, X_RCX, -16);
x_mov_mi32(c, X_RCX, -16, 0);
x_mov_mi32(c, X_RCX, -8, JS_TAG_UNDEFINED);
x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
x_mov_mi32(c, X_R13, 16, 0);
x_mov_mi32(c, X_R13, 24, JS_TAG_BOOL);
x_add64_ri(c, X_RSP, 56);
x_xor32_rr(c, X_RAX, X_RAX);
x_ret(c);

/* Completion / YIELD_STAR / exception / bailout tail */
tb_bind(c, tail_lbl);
x_mov_rr(c, X_R9, X_RDI);        /* arg6: pgst */
x_mov_rr(c, X_RCX, X_R8);        /* arg4: gs */
x_mov_rr(c, X_R8, X_R11);        /* arg5: gjc */
x_mov32_rm(c, X_RDX, X_RSP, 32); /* arg3: offset */
x_mov_rr(c, X_RSI, X_R13);       /* arg2: sp */
x_mov_rr(c, X_RDI, X_R12);       /* arg1: ctx */
x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_finish_gen_for_of_tail);
x_call_c_reg(c, X_RAX);
x_add64_ri(c, X_RSP, 56);
x_ret(c);

/* Cold/initial miss -> tail-jump directly to tjit_for_of_next_gen_direct(ctx, sp, offset) */
tb_bind(c, fb_lbl);
x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
{
    int32_t gfb_sf_ok = tb_new_label(c);
    x_test64_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, gfb_sf_ok);
    x_sub64_ri(c, X_RSP, 24);
    x_mov_mr(c, X_RSP, 0, X_RDX);
    x_mov_mr(c, X_RSP, 8, X_RCX);
    x_lea(c, X_RAX, X_RCX, -2);
    x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
    x_mov_rr(c, X_RDI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_RDX, X_RSP, 0);
    x_mov_rm(c, X_RCX, X_RSP, 8);
    x_add64_ri(c, X_RSP, 24);
    x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
    tb_bind(c, gfb_sf_ok);
}
x_mov_mr(c, X_RAX, offsetof(JSStackFrame, cur_pc), X_RCX);
x_mov_rr(c, X_RDI, X_R12);
x_mov_rr(c, X_RSI, X_R13);
x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_for_of_next_gen_direct);
x_tailcall_c_reg(c, X_RAX);

if (!tb_link(c) || c->oom) {
    tb_free(&buf);
    return NULL;
}
jrt->gen_for_of_next_stub = tjit_arena_publish_stub(jrt, &buf, "gen_for_of_next_stub");
tb_free(&buf);
return jrt->gen_for_of_next_stub;
