/* QuickJS-Turbo AArch64 Tier-2 Submodule: Pass-1 Shell, Pass-2 Cold Tail & Publish */
static int a64_t2_emit_pass1(A64T2Ctx *cu)
{
    a64_t2_prescan_call_borrows(cu);
    JSContext *ctx = cu->ctx;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->code;

    cu->slim_std_frame = (cu->loop_cnt == 0 && !cu->has_inline_sites) ? 1 : 0;
    const uint32_t extra_bytes = cu->has_inline_sites ? (A64_T2_INL_EXTRA_BYTES + 16u) : 16u;
    if (cu->slim_std_frame)
        cu->frame_bytes = a64_emit_tjit_tier1_prologue(c, 0u);
    else
        cu->frame_bytes = a64_emit_tjit_prologue(c, extra_bytes);
    a64_mov_rr(c, 1, A64_TJIT_ST, A64_X0);
    a64_ldr64(c, A64_TJIT_CTX, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
    a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_ldr64(c, A64_TJIT_LOC, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
    a64_ldr64(c, A64_TJIT_ARG, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldr64(c, A64_TJIT_BC, A64_X9, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
    cu->body_start_lbl = tb_new_label(c);
    tb_bind_label(c, cu->body_start_lbl);
    a64_bti_c(c);

    int prev_uncond = 0;

    for (uint32_t pos = 0; pos < bc_len;) {
        if (cu->elide.elide_rest_loc >= 0 && pos == cu->elide.elide_rest_start) {
            pos = cu->elide.elide_rest_end;
            continue;
        }
        if (cu->elide.elide_args_loc >= 0 && pos == cu->elide.elide_args_start) {
            pos = cu->elide.elide_args_end;
            continue;
        }
        /* Handle fallthrough exit out of a pinned loop right before binding pc_labels[end_pc] */
        if (cu->cur_lp1 > 0) {
            const A64T2LoopPlan *active_lp = &cu->loops[cu->cur_lp1 - 1u];
            if (pos >= active_lp->end_pc) {
                a64_t2_flush_vs(cu, pos);
                if (!prev_uncond)
                    a64_t2_emit_loop_writeback(c, active_lp);
                cu->cur_lp1 = 0;
            }
        }

        int enter_lp = -1;
        for (uint8_t li = 0; li < cu->loop_cnt; li++) {
            if (pos == cu->loops[li].hdr_pc)
                enter_lp = (int)li;
            if (pos >= cu->loops[li].hdr_pc && pos < cu->loops[li].end_pc)
                cu->cur_lp1 = (uint8_t)(li + 1u);
        }

        if (cu->pc_labels[pos] >= 0) {
            /* Before entering a loop preheader from preceding fallthrough code, flush VStack! */
            uint8_t saved_lp1 = cu->cur_lp1;
            if (enter_lp >= 0)
                cu->cur_lp1 = 0;
            a64_t2_flush_vs(cu, pos);
            tb_bind_label(c, cu->pc_labels[pos]);
            if (cu->backedge_tgts[pos >> 3] & (1u << (pos & 7u)))
                a64_bti_c(c);

            /* Emit Loop Preheader LICM-1..4 Guards & Callee-Saved Register Preloads! */
            if (enter_lp >= 0) {
                const A64T2LoopPlan *lp = &cu->loops[enter_lp];
                int32_t hdr_deopt = a64_t2_add_deopt(cu, pos);
                a64_t2_emit_loop_preload_and_guards(c, lp, hdr_deopt);
                cu->cur_lp1 = saved_lp1;
                tb_bind_label(c, lp->inner_hdr_lbl);
                a64_bti_c(c);
            }
        }
        prev_uncond = 0;

        /* Loop back-edge interrupt counter poll */
        if (cu->backedge_tgts[pos >> 3] & (1u << (pos & 7u))) {
            uint32_t back_end = pos;
            for (uint32_t lp_p = pos; lp_p < bc_len;) {
                int lop = bc[lp_p], lsz = tc_opcode_size(lop);
                if (lsz <= 0 || lp_p + (uint32_t)lsz > bc_len)
                    break;
                if (tc_branch_target(bc, lp_p, lop) == (int32_t)pos)
                    back_end = lp_p + (uint32_t)lsz;
                lp_p += (uint32_t)lsz;
            }
            int32_t poll_step = 0;
            for (uint32_t lp_p = pos; lp_p < back_end && poll_step < 8;) {
                int lop = bc[lp_p], lsz = tc_opcode_size(lop);
                if (lsz <= 0 || lp_p + (uint32_t)lsz > bc_len)
                    break;
                if (tc_branch_target(bc, lp_p, lop) >= 0)
                    poll_step++;
                lp_p += (uint32_t)lsz;
            }
            if (poll_step < 1)
                poll_step = 1;
            a64_t2_flush_vs(cu, pos);
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_INTERRUPT, pos, pos, cont_lbl,
                                               (void *)(uintptr_t)tjit_slow_interrupt, 0, 0, NULL);
            a64_ldr32(c, A64_X9, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_subs_ri32(c, A64_X9, A64_X9, poll_step);
            a64_str32(c, A64_X9, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            tb_bind_label(c, cont_lbl);
        }

        int op = bc[pos];
        int sz = tc_opcode_size(op);
        uint32_t next_pos = pos + (uint32_t)sz;

        if (cu->elide.elide_args_loc >= 0) {
            int32_t gl = -1;
            if (op >= OP_get_loc0 && op <= OP_get_loc3)
                gl = op - OP_get_loc0;
            else if (op == OP_get_loc8)
                gl = bc[pos + 1u];
            else if (op == OP_get_loc)
                gl = (int32_t)get_u16(bc + pos + 1u);
            if (gl == cu->elide.elide_args_loc) {
                uint32_t p1 = next_pos;
                int op1 = bc[p1];
                a64_t2_flush_vs(cu, pos);
                if (op1 == OP_get_length) {
                    int32_t cont = tb_new_label(c);
                    int32_t slow = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, p1, p1 + 1u, cont,
                                                   (void *)(uintptr_t)tjit_slow_elided_args_length,
                                                   (uint32_t)cu->elide.elide_args_loc, 0, NULL);
                    a64_ldr32(c, A64_X10, A64_TJIT_LOC,
                              (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                    a64_cmn_ri(c, 0, A64_X10, 1); /* JS_TAG_OBJECT == -1 */
                    a64_b_cond_lbl(c, A64_CC_EQ, slow);
                    a64_ldr32(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                    a64_sxtw(c, A64_X0, A64_X0);
                    a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    tb_bind_label(c, cont);
                    pos = p1 + 1u;
                    continue;
                }
                int isz1 = tc_opcode_size(op1);
                uint32_t p2 = p1 + (uint32_t)isz1;
                int32_t cont = tb_new_label(c);
                int32_t slow_push = tb_new_label(c);
                int32_t slow = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, p2, p2 + 1u, cont,
                                               (void *)(uintptr_t)tjit_slow_elided_args_get,
                                               (uint32_t)cu->elide.elide_args_loc |
                                                   ((uint32_t)cu->elide.elide_args_is_mapped << 16),
                                               0, NULL);
                int is_const = 0;
                int32_t cidx = 0;
                int is_arg = 0;
                uint32_t sidx = 0;
                if (op1 == OP_push_minus1) {
                    is_const = 1;
                    cidx = -1;
                } else if (op1 >= OP_push_0 && op1 <= OP_push_7) {
                    is_const = 1;
                    cidx = op1 - OP_push_0;
                } else if (op1 == OP_push_i8) {
                    is_const = 1;
                    cidx = (int8_t)bc[p1 + 1u];
                } else if (op1 == OP_push_i16) {
                    is_const = 1;
                    cidx = (int16_t)get_u16(bc + p1 + 1u);
                } else if (op1 == OP_push_i32) {
                    is_const = 1;
                    cidx = (int32_t)get_u32(bc + p1 + 1u);
                } else if (op1 >= OP_get_loc0 && op1 <= OP_get_loc3) {
                    sidx = (uint32_t)(op1 - OP_get_loc0);
                } else if (op1 == OP_get_loc8) {
                    sidx = bc[p1 + 1u];
                } else if (op1 == OP_get_loc) {
                    sidx = get_u16(bc + p1 + 1u);
                } else if (op1 >= OP_get_arg0 && op1 <= OP_get_arg3) {
                    is_arg = 1;
                    sidx = (uint32_t)(op1 - OP_get_arg0);
                } else {
                    is_arg = 1;
                    sidx = get_u16(bc + p1 + 1u);
                }
                if (is_const) {
                    if (cidx >= 0 && cidx <= 65535) {
                        a64_ldr32(c, A64_X10, A64_TJIT_LOC,
                                  (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                        a64_cmn_ri(c, 0, A64_X10, 1); /* JS_TAG_OBJECT == -1 */
                        a64_b_cond_lbl(c, A64_CC_EQ, slow_push);
                        a64_ldr32(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                        a64_mov_ri32(c, A64_X9, cidx);
                        a64_cmp_rr(c, 0, A64_X9, A64_X8);
                        a64_b_cond_lbl(c, A64_CC_HS, slow_push);
                        a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X8, cidx * 16);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, cont);
                    }
                    tb_bind_label(c, slow_push);
                    a64_mov_ri32(c, A64_X0, cidx);
                    a64_sxtw(c, A64_X0, A64_X0);
                    a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_b_lbl(c, slow);
                } else {
                    const A64T2PinSlot *ps = a64_t2_find_pin(cu, is_arg, sidx);
                    if (ps && ps->kind == A64_PIN_I32) {
                        a64_ldr32(c, A64_X10, A64_TJIT_LOC,
                                  (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                        a64_cmn_ri(c, 0, A64_X10, 1); /* JS_TAG_OBJECT == -1 */
                        a64_b_cond_lbl(c, A64_CC_EQ, slow_push);
                        a64_ldr32(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                        a64_cmp_rr(c, 0, ps->reg, A64_X8);
                        a64_b_cond_lbl(c, A64_CC_HS, slow_push);
                        a64_uxtw(c, A64_X9, ps->reg);
                        a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
                        a64_add_ext64(c, A64_X8, A64_X8, A64_X9, 4);
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X8, 0);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, cont);
                        tb_bind_label(c, slow_push);
                        a64_sxtw(c, A64_X0, ps->reg);
                        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, slow);
                    } else if (ps && ps->kind == A64_PIN_F64) {
                        a64_fmov_xd(c, A64_X0, ps->reg);
                        a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, slow);
                    } else if (ps && ps->kind == A64_PIN_OBJ) {
                        a64_mov_rr(c, 1, A64_X0, ps->reg);
                        a64_mov_ri64(c, A64_X1, JS_TAG_OBJECT);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, slow);
                    } else {
                        int breg = is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                        a64_ldp_jsval(c, A64_X0, A64_X1, breg, (int32_t)(sidx * 16u));
                        a64_ldr32(c, A64_X10, A64_TJIT_LOC,
                                  (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                        a64_cmn_ri(c, 0, A64_X10, 1); /* JS_TAG_OBJECT == -1 */
                        a64_b_cond_lbl(c, A64_CC_EQ, slow_push);
                        a64_cbnz_lbl(c, 0, A64_X1, slow_push);
                        a64_ldr32(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                        a64_cmp_rr(c, 0, A64_X0, A64_X8);
                        a64_b_cond_lbl(c, A64_CC_HS, slow_push);
                        a64_uxtw(c, A64_X0, A64_X0);
                        a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
                        a64_add_ext64(c, A64_X8, A64_X8, A64_X0, 4);
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X8, 0);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, cont);
                        tb_bind_label(c, slow_push);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, slow);
                    }
                }
                tb_bind_label(c, cont);
                pos = p2 + 1u;
                continue;
            }
        }
        if (cu->elide.elide_rest_loc >= 0 && pos == cu->elide.elide_rest_apply_start) {
            a64_t2_flush_vs(cu, pos);
            int32_t cont = tb_new_label(c);
            int32_t slow = a64_t2_add_cold(
                cu, A64_T2_COLD_HELPER0_U32, cu->elide.elide_rest_apply_end - 3u,
                cu->elide.elide_rest_apply_end, cont,
                (void *)(uintptr_t)tjit_slow_apply_elided_rest,
                cu->elide.elide_rest_first | ((uint32_t)cu->elide.elide_rest_is_method << 8), 0,
                NULL);
            a64_b_lbl(c, slow);
            tb_bind_label(c, cont);
            pos = cu->elide.elide_rest_apply_end;
            continue;
        }

        /* ---- Super-Instruction 1: Fused Compare + Conditional Branch (2 AArch64 insns!) ---- */
        if ((op >= OP_lt && op <= OP_gte) || (op >= OP_eq && op <= OP_strict_neq)) {
            if (next_pos < bc_len && cu->pc_labels[next_pos] < 0 &&
                !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u)))) {
                int nop = bc[next_pos];
                if ((nop == OP_if_false8 || nop == OP_if_false || nop == OP_if_true8 ||
                     nop == OP_if_true) &&
                    cu->vs_depth >= 2u) {
                    A64T2VSlot *lhs = &cu->vs[cu->vs_depth - 2u];
                    A64T2VSlot *rhs = &cu->vs[cu->vs_depth - 1u];
                    if (a64_t2_vs_is_num(lhs) && a64_t2_vs_is_num(rhs)) {
                        int is_false_br = (nop == OP_if_false8 || nop == OP_if_false);
                        uint32_t br_tgt = (uint32_t)tc_branch_target(bc, next_pos, nop);
                        uint32_t after_br = next_pos + (uint32_t)tc_opcode_size(nop);

                        /* Flush any deeper VStack elements below [lhs, rhs] before branching */
                        while (cu->vs_depth > 2u)
                            a64_t2_flush_vs_bottom(cu, pos);
                        lhs = &cu->vs[0];
                        rhs = &cu->vs[1];

                        int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, br_tgt);

                        if (a64_t2_vs_is_i32(lhs) && a64_t2_vs_is_i32(rhs)) {
                            int lr = a64_t2_load_vs_i32_reg(c, lhs, A64_X8);
                            if (rhs->kind == A64_VS_IMM_I32 && rhs->imm32 >= 0 &&
                                rhs->imm32 <= 4095) {
                                a64_cmp_ri(c, 0, lr, rhs->imm32);
                            } else {
                                int rr = a64_t2_load_vs_i32_reg(c, rhs, A64_X9);
                                a64_cmp_rr(c, 0, lr, rr);
                            }
                            uint8_t true_cc = (op == OP_lt)                         ? A64_CC_LT
                                              : (op == OP_lte)                      ? A64_CC_LE
                                              : (op == OP_gt)                       ? A64_CC_GT
                                              : (op == OP_gte)                      ? A64_CC_GE
                                              : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                                                    : A64_CC_NE;
                            uint8_t cc = is_false_br ? (true_cc ^ 1u) : true_cc;
                            a64_b_cond_lbl(c, cc, br_lbl);
                        } else {
                            int ld = a64_t2_load_vs_f64_reg(c, lhs, A64_D0, A64_X8);
                            int rd = a64_t2_load_vs_f64_reg(c, rhs, A64_D1, A64_X9);
                            a64_fcmp_dd(c, ld, rd);
                            /* IEEE-754 NaN-exact branch: on NaN, NZCV = 0011 (N=0, Z=0, C=1, V=1) */
                            uint8_t true_cc = (op == OP_lt)                         ? A64_CC_MI
                                              : (op == OP_lte)                      ? A64_CC_LS
                                              : (op == OP_gt)                       ? A64_CC_GT
                                              : (op == OP_gte)                      ? A64_CC_GE
                                              : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                                                    : A64_CC_NE;
                            /* Notice: MI^1=PL, LS^1=HI, GT^1=LE, GE^1=LT, EQ^1=NE, NE^1=EQ —
                             * EVERY single inverted condition evaluates correctly under NZCV=0011 (NaN)!
                             *   NaN <  x (false): if_false -> PL (N==0 -> true, branches!)
                             *   NaN <= x (false): if_false -> HI (C==1 && Z==0 -> true, branches!)
                             *   NaN >  x (false): if_false -> LE (Z==1 || N!=V -> 0!=1 -> true, branches!)
                             *   NaN >= x (false): if_false -> LT (N!=V -> 0!=1 -> true, branches!)
                             *   NaN == x (false): if_false -> NE (Z==0 -> true, branches!)
                             *   NaN != x (true) : if_false -> EQ (Z==1 -> false, falls through!) */
                            uint8_t cc = is_false_br ? (true_cc ^ 1u) : true_cc;
                            a64_b_cond_lbl(c, cc, br_lbl);
                        }
                        a64_t2_release_vslot_reg(cu, lhs);
                        a64_t2_release_vslot_reg(cu, rhs);
                        cu->vs_depth = 0;
                        pos = after_br;
                        continue;
                    }
                    /* AC4: Zero-stack BORROW vs IMM_TAG(UNDEFINED/NULL/BOOL) & boxed compare+branch via a64_cmp_br_stub */
                    if (op == OP_strict_eq || op == OP_strict_neq) {
                        const A64T2VSlot *bv = NULL, *cv = NULL;
                        if (lhs->kind == A64_VS_BORROW && rhs->kind == A64_VS_IMM_TAG) {
                            bv = lhs;
                            cv = rhs;
                        } else if (rhs->kind == A64_VS_BORROW && lhs->kind == A64_VS_IMM_TAG) {
                            bv = rhs;
                            cv = lhs;
                        }
                        if (bv && bv->idx * 16u <= 496u &&
                            (cv->tag == JS_TAG_UNDEFINED || cv->tag == JS_TAG_NULL ||
                             cv->tag == JS_TAG_BOOL)) {
                            int is_false_br = (nop == OP_if_false8 || nop == OP_if_false);
                            int want_eq = (op == OP_strict_eq) ? !is_false_br : is_false_br;
                            uint32_t br_tgt = (uint32_t)tc_branch_target(bc, next_pos, nop);
                            uint32_t after_br = next_pos + (uint32_t)tc_opcode_size(nop);
                            while (cu->vs_depth > 2u)
                                a64_t2_flush_vs_bottom(cu, pos);
                            lhs = &cu->vs[0];
                            rhs = &cu->vs[1];
                            bv = (lhs->kind == A64_VS_BORROW) ? lhs : rhs;
                            cv = (lhs->kind == A64_VS_BORROW) ? rhs : lhs;
                            int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, br_tgt);
                            int breg = bv->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                            int64_t boff = (int64_t)(bv->idx * 16u);
                            a64_ldr32(c, A64_X8, breg, boff + 8);
                            a64_cmp_ri(c, 0, A64_X8, cv->tag);
                            if (cv->tag != JS_TAG_BOOL) {
                                a64_b_cond_lbl(c, want_eq ? A64_CC_EQ : A64_CC_NE, br_lbl);
                            } else {
                                int32_t fall_b = tb_new_label(c);
                                a64_b_cond_lbl(c, A64_CC_NE, want_eq ? fall_b : br_lbl);
                                a64_ldr32(c, A64_X9, breg, boff);
                                a64_cmp_ri(c, 0, A64_X9, (int32_t)cv->u64);
                                a64_b_cond_lbl(c, want_eq ? A64_CC_EQ : A64_CC_NE, br_lbl);
                                tb_bind_label(c, fall_b);
                            }
                            cu->vs_depth = 0;
                            pos = after_br;
                            continue;
                        }
                    }
                    {
                        uint8_t *cb_st = jrt ? tjit_a64_ensure_cmp_br_stub(jrt, op) : NULL;
                        if (cb_st) {
                            int is_false_br = (nop == OP_if_false8 || nop == OP_if_false);
                            uint32_t br_tgt = (uint32_t)tc_branch_target(bc, next_pos, nop);
                            uint32_t after_br = next_pos + (uint32_t)tc_opcode_size(nop);
                            a64_t2_flush_vs(cu, pos);
                            int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, br_tgt);
                            int32_t fall_lbl = tb_new_label(c), non_i32_lbl = tb_new_label(c),
                                    post_slow_lbl = tb_new_label(c);
                            int32_t slow_lbl = a64_t2_add_cold(
                                cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, post_slow_lbl,
                                (void *)(uintptr_t)tjit_slow_binop, (uint32_t)op, 0, NULL);
                            uint8_t true_cc = (op == OP_lt)                         ? A64_CC_LT
                                              : (op == OP_lte)                      ? A64_CC_LE
                                              : (op == OP_gt)                       ? A64_CC_GT
                                              : (op == OP_gte)                      ? A64_CC_GE
                                              : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                                                    : A64_CC_NE;
                            uint8_t taken_cc = is_false_br ? (true_cc ^ 1u) : true_cc;

                            a64_ldp_jsval(c, A64_X0, A64_X8, A64_TJIT_SP, -32);
                            a64_ldp_jsval(c, A64_X1, A64_X9, A64_TJIT_SP, -16);
                            a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
                            a64_cbnz_lbl(c, 0, A64_X10, non_i32_lbl);
                            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                            a64_cmp_rr(c, 0, A64_X0, A64_X1);
                            a64_b_cond_lbl(c, taken_cc, br_lbl);
                            a64_b_lbl(c, fall_lbl);

                            tb_bind_label(c, non_i32_lbl);
                            a64_mov_rr(c, 0, A64_X2, A64_X8);
                            a64_mov_rr(c, 0, A64_X3, A64_X9);
                            a64_call_stub_ptr(c, jrt, cb_st);
                            a64_cmp_ri(c, 0, A64_X0, 0);
                            a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                            a64_b_cond_lbl(c, is_false_br ? A64_CC_EQ : A64_CC_NE, br_lbl);
                            a64_b_lbl(c, fall_lbl);

                            tb_bind_label(c, post_slow_lbl);
                            a64_ldr32(c, A64_X0, A64_TJIT_SP, -16);
                            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                            if (is_false_br)
                                a64_cbz_lbl(c, 0, A64_X0, br_lbl);
                            else
                                a64_cbnz_lbl(c, 0, A64_X0, br_lbl);

                            tb_bind_label(c, fall_lbl);
                            pos = after_br;
                            continue;
                        }
                    }
                }
            }
        }

        /* ---- Super-Instruction 2: Wrapping 32-bit `(i32 +/- i32) | 0` (1 AArch64 insn!) ---- */
        if ((op == OP_add || op == OP_sub) && cu->vs_depth >= 2u && next_pos + 2u <= bc_len &&
            cu->pc_labels[next_pos] < 0 &&
            !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
            bc[next_pos] == OP_push_0 && cu->pc_labels[next_pos + 1u] < 0 &&
            !(cu->boundaries[(next_pos + 1u) >> 3] & (1u << ((next_pos + 1u) & 7u))) &&
            bc[next_pos + 1u] == OP_or) {
            A64T2VSlot lhs = cu->vs[cu->vs_depth - 2u];
            A64T2VSlot rhs = cu->vs[cu->vs_depth - 1u];
            if (a64_t2_vs_is_i32(&lhs) && a64_t2_vs_is_i32(&rhs)) {
                int lr = a64_t2_load_vs_i32_reg(c, &lhs, A64_X8);
                if (rhs.kind == A64_VS_IMM_I32 && rhs.imm32 >= 0 && rhs.imm32 <= 4095) {
                    if (op == OP_add)
                        a64_add_ri(c, 0, A64_X8, lr, rhs.imm32);
                    else
                        a64_sub_ri(c, 0, A64_X8, lr, rhs.imm32);
                } else {
                    int rr = a64_t2_load_vs_i32_reg(c, &rhs, A64_X9);
                    if (op == OP_add)
                        a64_add_rr(c, 0, A64_X8, lr, rr);
                    else
                        a64_sub_rr(c, 0, A64_X8, lr, rr);
                }
                a64_t2_release_vslot_reg(cu, &lhs);
                a64_t2_release_vslot_reg(cu, &rhs);
                cu->vs_depth -= 2u;
                uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
                a64_mov_rr(c, 0, dr, A64_X8);
                a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
                pos = next_pos + 2u;
                continue;
            }
        }

        switch (op) {
        case OP_nop:
#ifdef QJS_DEBUGGER
        {
            a64_t2_flush_vs(cu, pos);
            int32_t nop_skip = tb_new_label(c);
            a64_ldr64(c, A64_X0, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X0, A64_X0, (int64_t)offsetof(JSRuntime, debugger));
            a64_cbz_lbl(c, 1, A64_X0, nop_skip);
            int nop_did = 0;
            int32_t nop_ok = tb_new_label(c);
            a64_mov_ri32(c, A64_X1, (int32_t)pos);
            a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_debug_nop, 0, &nop_did);
            a64_cbz_lbl(c, 0, A64_X0, nop_ok);
            a64_cmp_ri(c, 0, A64_X0, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, cu->exit_return_lbl);
            a64_b_lbl(c, cu->exit_exception_lbl);
            tb_bind_label(c, nop_ok);
            if (nop_did) {
                uint8_t saved_lp1 = cu->cur_lp1;
                cu->cur_lp1 = 0; /* var_buf is already authoritative after synced helper */
                int32_t rel_deopt = a64_t2_add_deopt(cu, next_pos);
                cu->cur_lp1 = saved_lp1;
                a64_t2_emit_loop_preload_and_guards(c, &cu->loops[saved_lp1 - 1u], rel_deopt);
            }
            tb_bind_label(c, nop_skip);
        }
#endif
        break;

        /* ---- Constants & Immediates (0-instruction VStack push + LICM-2 Float64 Constant Hit!) ---- */
        case OP_push_minus1:
        case OP_push_0:
        case OP_push_1:
        case OP_push_2:
        case OP_push_3:
        case OP_push_4:
        case OP_push_5:
        case OP_push_6:
        case OP_push_7:
            a64_t2_push_imm_i32(cu, pos, op - OP_push_0);
            break;
        case OP_push_i8:
            a64_t2_push_imm_i32(cu, pos, (int8_t)bc[pos + 1]);
            break;
        case OP_push_i16:
            a64_t2_push_imm_i32(cu, pos, (int16_t)get_u16(bc + pos + 1));
            break;
#include "tjit_aarch64_t2_ops_alu.inc"
#include "tjit_aarch64_t2_ops_mem_calls.inc"
        default:
        a64_t2_default_op: {
            /* Flush VStack (and sync dirty loop registers around C helpers!) for remaining opcodes */
            a64_t2_flush_vs(cu, pos);
            int sync_lp = (cu->cur_lp1 > 0);
            int did_helper = 0;
            switch (op) {
            case OP_nip:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X8);
                break;
            case OP_nip1:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X8);
                break;
            case OP_dup1:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            case OP_dup2:
                for (int k = 0; k < 2; k++) {
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32 + k * 16);
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, k * 16);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                break;
            case OP_dup3:
                for (int k = 0; k < 3; k++) {
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48 + k * 16);
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, k * 16);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
                break;
            case OP_insert2:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            case OP_insert4:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                for (int k = -1; k >= -3; k--) {
                    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, (k - 1) * 16);
                    a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, k * 16);
                }
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            case OP_swap2:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -64);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                break;
            case OP_perm3:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                break;
            case OP_perm4:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -64);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
                break;
            case OP_perm5:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                for (int k = -2; k >= -4; k--) {
                    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, (k - 1) * 16);
                    a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, k * 16);
                }
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -80);
                break;
            case OP_rot3l:
            case OP_rot4l:
            case OP_rot5l: {
                int n = (op == OP_rot3l) ? 3 : ((op == OP_rot4l) ? 4 : 5);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -n * 16);
                for (int k = -n; k < -1; k++) {
                    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, (k + 1) * 16);
                    a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, k * 16);
                }
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                break;
            }
            case OP_rot3r:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
                break;

            case OP_set_loc_uninitialized: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t disp = (int32_t)(idx * 16u);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, disp);
                a64_mov_ri64(c, A64_X8, JS_TAG_UNINITIALIZED);
                a64_stp_jsval(c, A64_XZR, A64_X8, A64_TJIT_LOC, disp);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X9);
                break;
            }
            case OP_get_loc_check: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_loc_check, idx, 0u, NULL);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, (int32_t)(idx * 16u));
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                if (a64_t2_is_self_callee_push_pc(cu, pos)) {
                    a64_t2_emit_self_callee_push_x0_x1(cu);
                } else {
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_put_loc_check: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t disp = (int32_t)(idx * 16u);
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_loc_check, idx, 1u, NULL);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, disp);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_LOC, disp);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X10);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_put_loc_check_init: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t disp = (int32_t)(idx * 16u);
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_loc_check, idx, 2u, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_LOC, disp + 8);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_LOC, disp);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_get_var_ref0:
            case OP_get_var_ref1:
            case OP_get_var_ref2:
            case OP_get_var_ref3:
            case OP_get_var_ref:
            case OP_get_var_ref_check: {
                uint32_t idx = (op == OP_get_var_ref || op == OP_get_var_ref_check)
                                   ? get_u16(bc + pos + 1)
                                   : (uint32_t)(op - OP_get_var_ref0);

#ifdef QJS_PROPERTY_IC
                if (op != OP_get_var_ref_check && !a64_t2_is_self_callee_push_pc(cu, pos) &&
                    !(cu->borrow_push_pcs && cu->borrow_push_pcs[pos]) && next_pos + 1u < bc_len &&
                    cu->pc_labels[next_pos] < 0 &&
                    !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                    (bc[next_pos] == OP_get_length ||
                     (next_pos + 5u < bc_len && bc[next_pos] == OP_get_field &&
                      get_u32(bc + next_pos + 1u) == JS_ATOM_length))) {
                    uint32_t after_gf = next_pos + ((bc[next_pos] == OP_get_length) ? 1u : 5u);
                    if (!cu->cur_lp1 || after_gf < cu->loops[cu->cur_lp1 - 1u].end_pc) {
                        if (cu->pc_labels[after_gf] < 0)
                            cu->pc_labels[after_gf] = tb_new_label(c);
                        cu->boundaries[after_gf >> 3] |= (uint8_t)(1u << (after_gf & 7u));
                        int32_t vlen_miss = tb_new_label(c);
                        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                        a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
                        a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                        a64_add_ri(c, 0, A64_X8, A64_X1, 7);
                        a64_cmp_ri(c, 0, A64_X8, 1);
                        a64_b_cond_lbl(c, A64_CC_HI, vlen_miss);
                        a64_ldr32(c, A64_X0, A64_X0, 0);
                        a64_lsl_ri(c, 0, A64_X0, A64_X0, 1);
                        a64_lsr_ri(c, 0, A64_X0, A64_X0, 1);
                        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, cu->pc_labels[after_gf]);
                        tb_bind_label(c, vlen_miss);
                    }
                }
#endif
                int32_t cont_lbl = tb_new_label(c);
                a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                if (op == OP_get_var_ref_check) {
                    int32_t slow_lbl =
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                        (void *)(uintptr_t)tjit_slow_var_ref_tdz, idx, 0, NULL);
                    a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                }
                if (a64_t2_is_self_callee_push_pc(cu, pos)) {
                    a64_t2_emit_self_callee_push_x0_x1(cu);
                } else {
                    if (!(cu->borrow_push_pcs && cu->borrow_push_pcs[pos]))
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_put_var_ref0:
            case OP_put_var_ref1:
            case OP_put_var_ref2:
            case OP_put_var_ref3:
            case OP_put_var_ref:
            case OP_set_var_ref0:
            case OP_set_var_ref1:
            case OP_set_var_ref2:
            case OP_set_var_ref3:
            case OP_set_var_ref: {
                int is_set =
                    (op == OP_set_var_ref || (op >= OP_set_var_ref0 && op <= OP_set_var_ref3));
                uint32_t idx = (op == OP_put_var_ref || op == OP_set_var_ref)
                                   ? get_u16(bc + pos + 1)
                                   : (is_set ? (uint32_t)(op - OP_set_var_ref0)
                                             : (uint32_t)(op - OP_put_var_ref0));
                a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
                a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -16);
                if (is_set)
                    a64_emit_jsval_dup_inline(c, A64_X8, A64_X10, A64_X11);
                else
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                a64_stp_jsval(c, A64_X8, A64_X10, A64_X9, 0);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X11);
                break;
            }
            case OP_put_var_ref_check:
            case OP_put_var_ref_check_init: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_tdz =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_var_ref_tdz, idx, 0, NULL);
                a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                if (op == OP_put_var_ref_check) {
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_tdz);
                    a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -16);
                    a64_stp_jsval(c, A64_X8, A64_X10, A64_X9, 0);
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X11);
                } else {
                    a64_b_cond_lbl(c, A64_CC_NE, slow_tdz);
                    a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -16);
                    a64_stp_jsval(c, A64_X8, A64_X10, A64_X9, 0);
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_get_var:
            case OP_get_var_undef: {
                uint32_t atom = get_u32(bc + pos + 1);
                uint32_t is_u = (uint32_t)(op == OP_get_var_undef);
                int32_t cont_lbl = tb_new_label(c);
                TJitGlobalCell *gc = NULL;
#ifdef QJS_PROPERTY_IC
                if (ctx == b->realm) {
                    if (!jrt->gcell_pool)
                        jrt->gcell_pool = calloc(32768, sizeof(TJitGlobalCell));
                    if (jrt->gcell_pool && jrt->gcell_pool_next < 32768u)
                        gc = &((TJitGlobalCell *)jrt->gcell_pool)[jrt->gcell_pool_next++];
                }
#endif
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER3_VAR, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_get_var, atom, is_u, gc);
                if (gc) {
                    a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)gc);
                    a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                    a64_ldr64(c, A64_X10, A64_X10, 0);
                    a64_cbz_lbl(c, 1, A64_X10, slow_lbl);
                    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(TJitGlobalCell, epoch));
                    a64_cmp_rr(c, 1, A64_X12, A64_X10);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_ldr64(c, A64_X9, A64_X11, (int64_t)offsetof(TJitGlobalCell, slot));
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                    a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                    if (a64_t2_is_self_callee_push_pc(cu, pos)) {
                        a64_t2_emit_self_callee_push_x0_x1(cu);
                    } else {
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    }
                } else {
                    a64_b_lbl(c, slow_lbl);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_put_var:
            case OP_put_var_init: {
                uint32_t atom = get_u32(bc + pos + 1);
                uint32_t pflags = (uint32_t)(op - OP_put_var);
                int32_t cont_lbl = tb_new_label(c);
                TJitGlobalCell *gc = NULL;
#ifdef QJS_PROPERTY_IC
                if (op == OP_put_var && ctx == b->realm) {
                    if (!jrt->gcell_pool)
                        jrt->gcell_pool = calloc(32768, sizeof(TJitGlobalCell));
                    if (jrt->gcell_pool && jrt->gcell_pool_next < 32768u)
                        gc = &((TJitGlobalCell *)jrt->gcell_pool)[jrt->gcell_pool_next++];
                }
#endif
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER3_VAR, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_put_var, atom, pflags, gc);
                if (gc) {
                    int32_t w_ok = tb_new_label(c);
                    a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)gc);
                    a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                    a64_ldr64(c, A64_X10, A64_X10, 0);
                    a64_cbz_lbl(c, 1, A64_X10, slow_lbl);
                    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(TJitGlobalCell, epoch));
                    a64_cmp_rr(c, 1, A64_X12, A64_X10);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_ldrb(c, A64_X12, A64_X11, (int64_t)offsetof(TJitGlobalCell, writable));
                    a64_movz(c, 0, A64_X13, 1, 0);
                    a64_tst_rr(c, 0, A64_X12, A64_X13);
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                    a64_ldr64(c, A64_X9, A64_X11, (int64_t)offsetof(TJitGlobalCell, slot));
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                    a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                    a64_cmn_ri(c, 0, A64_X1, 9);
                    a64_b_cond_lbl(c, A64_CC_LO, w_ok);
                    a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
                    a64_cmp_ri(c, 0, A64_X8, 1);
                    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                    a64_sub_ri(c, 0, A64_X8, A64_X8, 1);
                    a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
                    tb_bind_label(c, w_ok);
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, 0);
                    a64_stp_jsval(c, A64_X8, A64_X10, A64_X9, 0);
                } else {
                    a64_b_lbl(c, slow_lbl);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_pow:
                a64_mov_ri32(c, A64_X1, OP_pow);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_binop, 1,
                                          &did_helper);
                break;
            case OP_plus: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                                   (void *)(uintptr_t)tjit_slow_plus, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cbz_lbl(c, 0, A64_X1, cont_lbl);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_is_undefined:
            case OP_is_null:
            case OP_is_undefined_or_null: {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                if (op == OP_is_undefined_or_null) {
                    a64_sub_ri(c, 0, A64_X8, A64_X1, JS_TAG_NULL);
                    a64_cmp_ri(c, 0, A64_X8, 1);
                    a64_cset(c, 0, A64_X8, A64_CC_LS);
                } else {
                    a64_cmp_ri(c, 0, A64_X1,
                               (op == OP_is_undefined) ? JS_TAG_UNDEFINED : JS_TAG_NULL);
                    a64_cset(c, 0, A64_X8, A64_CC_EQ);
                }
                a64_mov_ri64(c, A64_X9, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X10);
                break;
            }
            case OP_typeof: {
                if (next_pos + 5u < bc_len &&
                    !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                    bc[next_pos] == OP_push_atom_value &&
                    !(cu->boundaries[(next_pos + 5u) >> 3] & (1u << ((next_pos + 5u) & 7u)))) {
                    int cop2 = bc[next_pos + 5u];
                    uint32_t t_atom = get_u32(bc + next_pos + 1u);
                    if ((cop2 == OP_strict_eq || cop2 == OP_strict_neq || cop2 == OP_eq ||
                         cop2 == OP_neq) &&
                        (t_atom == JS_ATOM_string || t_atom == JS_ATOM_number ||
                         t_atom == JS_ATOM_boolean || t_atom == JS_ATOM_symbol ||
                         t_atom == JS_ATOM_bigint || t_atom == JS_ATOM_undefined)) {
                        int is_neq = (cop2 == OP_strict_neq || cop2 == OP_neq);
                        size_t hdda_o = tjit_bf_layout()->obj_htmldda_off;
                        uint8_t hdda_m = tjit_bf_layout()->obj_htmldda_mask;
                        int32_t tf_t = tb_new_label(c), tf_f = tb_new_label(c),
                                tf_done = tb_new_label(c);
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                        if (t_atom == JS_ATOM_number) {
                            a64_cbz_lbl(c, 0, A64_X1, tf_t);
                            a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else if (t_atom == JS_ATOM_string) {
                            a64_cmn_ri(c, 0, A64_X1, -JS_TAG_STRING);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_cmn_ri(c, 0, A64_X1, -JS_TAG_STRING_ROPE);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else if (t_atom == JS_ATOM_boolean) {
                            a64_cmp_ri(c, 0, A64_X1, JS_TAG_BOOL);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else if (t_atom == JS_ATOM_symbol) {
                            a64_cmn_ri(c, 0, A64_X1, -JS_TAG_SYMBOL);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else if (t_atom == JS_ATOM_bigint) {
                            a64_cmp_ri(c, 0, A64_X1, JS_TAG_SHORT_BIG_INT);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_cmn_ri(c, 0, A64_X1, -JS_TAG_BIG_INT);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else {
                            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            if (hdda_m) {
                                a64_cmn_ri(c, 0, A64_X1, 1);
                                a64_b_cond_lbl(c, A64_CC_NE, tf_f);
                                a64_ldrb(c, A64_X4, A64_X0, (int64_t)hdda_o);
                                a64_mov_ri32(c, A64_X5, hdda_m);
                                a64_tst_rr(c, 0, A64_X4, A64_X5);
                                a64_b_cond_lbl(c, A64_CC_NE, tf_t);
                            }
                            a64_b_lbl(c, tf_f);
                        }
                        tb_bind_label(c, tf_t);
                        a64_mov_ri32(c, A64_X8, is_neq ? 0 : 1);
                        a64_b_lbl(c, tf_done);
                        tb_bind_label(c, tf_f);
                        a64_mov_ri32(c, A64_X8, is_neq ? 1 : 0);
                        tb_bind_label(c, tf_done);
                        a64_mov_ri64(c, A64_X9, JS_TAG_BOOL);
                        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                        next_pos += 6u;
                        a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X10);
                        break;
                    }
                }
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_typeof, 1,
                                          &did_helper);
                break;
            }
            case OP_typeof_is_undefined:
            case OP_typeof_is_function:
                a64_mov_ri32(c, A64_X1, (op == OP_typeof_is_function) ? 1 : 0);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_typeof_is, 1,
                                          &did_helper);
                break;
            case OP_in: {
                uint8_t *in_st = jrt ? tjit_a64_ensure_in_fast_stub(jrt) : NULL;
                if (in_st) {
                    int32_t cont_lbl = tb_new_label(c);
                    int32_t slow_lbl =
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                        (void *)(uintptr_t)tjit_slow_in, 0, 0, NULL);
                    a64_call_stub_ptr(c, jrt, in_st);
                    a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                    tb_bind_label(c, cont_lbl);
                    break;
                }
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_in, 1, &did_helper);
                break;
            }
            case OP_instanceof: {
                TJitInstanceOfCache *io_c = NULL;
#ifdef QJS_PROPERTY_IC
                if (!jrt->io_pool)
                    jrt->io_pool = calloc(1024, sizeof(TJitInstanceOfCache));
                if (jrt->io_pool && jrt->io_pool_next < 1024u)
                    io_c = &((TJitInstanceOfCache *)jrt->io_pool)[jrt->io_pool_next++];
                if (io_c) {
                    int32_t io_ok = tb_new_label(c);
                    int32_t io_sl =
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_PTR, pos, next_pos, io_ok,
                                        (void *)(uintptr_t)tjit_slow_instanceof, 0, 0, io_c);
                    a64_emit_inline_instanceof_ic(c, ctx, io_c, io_sl, io_ok);
                    break;
                }
#endif
                a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)io_c);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_instanceof, 1,
                                          &did_helper);
                break;
            }
            case OP_get_array_el2: {
                size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
                uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_get_array_el2, 0, 0, NULL);
                a64_ldp_jsval(c, A64_X8, A64_X2, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X9, A64_X3, A64_TJIT_SP, -16);
                a64_cmn_ri(c, 0, A64_X2, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_cbnz_lbl(c, 0, A64_X3, slow_lbl);
                a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldrb(c, A64_X5, A64_X8, (int64_t)fa_o);
                a64_mov_ri32(c, A64_X6, fa_m);
                a64_tst_rr(c, 0, A64_X5, A64_X6);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                a64_ldr32(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
                a64_cmp_rr(c, 0, A64_X9, A64_X5);
                a64_b_cond_lbl(c, A64_CC_HS, slow_lbl);
                a64_uxtw(c, A64_X9, A64_X9);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X5);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_throw:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_throw, 1,
                                          &did_helper);
                a64_b_lbl(c, cu->exit_exception_lbl);
                prev_uncond = 1;
                break;
            case OP_throw_error:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_throw_error, 1,
                                          &did_helper);
                a64_b_lbl(c, cu->exit_exception_lbl);
                prev_uncond = 1;
                break;
            case OP_object: {
                TJitObjLitSite *matched_site = NULL;
                const A64ObjLitPlan *matched_plan = NULL;
                for (uint32_t i = 0; i < cu->obj_plan_cnt; i++) {
                    if (cu->obj_plans[i].obj_pos == pos) {
                        matched_site = &cu->obj_sites[i];
                        matched_plan = &cu->obj_plans[i];
                        break;
                    }
                }
                if (matched_site) {
                    TJitObjLitFieldSpec fspecs[12];
                    int can_fuse_all = 0;
#ifndef QJS_DEBUGGER
                    if (matched_plan && matched_plan->count >= 1u && matched_plan->count <= 12u) {
                        can_fuse_all = 1;
                        for (uint32_t fk = 0; fk < matched_plan->count; fk++) {
                            uint32_t fs =
                                (fk == 0u) ? (pos + 1u) : (matched_plan->def_pos[fk - 1u] + 5u);
                            uint32_t fe = matched_plan->def_pos[fk];
                            if ((cu->boundaries[fs >> 3] & (1u << (fs & 7u))) ||
                                (cu->boundaries[fe >> 3] & (1u << (fe & 7u))) ||
                                cu->pc_labels[fs] >= 0 || cu->pc_labels[fe] >= 0 ||
                                !tjit_decode_objlit_pure_push(b, bc, fs, fe, &fspecs[fk])) {
                                can_fuse_all = 0;
                                break;
                            }
                            if (fspecs[fk].kind == 1 || fspecs[fk].kind == 2) {
                                if (a64_t2_find_pin(cu, fspecs[fk].kind == 2, fspecs[fk].slot) !=
                                    NULL) {
                                    can_fuse_all = 0;
                                    break;
                                }
                            }
                        }
                    }
#endif
                    if (can_fuse_all) {
                        uint32_t fused_end = matched_plan->def_pos[matched_plan->count - 1u] + 5u;
                        matched_site->fused_all_pure = 1u;
                        int32_t cont_lbl = tb_new_label(c);
                        int32_t slow_lbl = a64_t2_add_cold(
                            cu, A64_T2_COLD_HELPER0_PTR, pos, fused_end, cont_lbl,
                            (void *)(uintptr_t)tjit_fast_objlit_alloc, 0, 0, matched_site);
                        uint8_t *ol_st = tjit_a64_ensure_objlit_alloc_stub(jrt);
                        uint8_t *ol_nz = (ol_st && jrt) ? jrt->objlit_alloc_nozero_stub : NULL;
                        if (ol_nz) {
                            a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)matched_site);
                            a64_call_stub_ptr(c, jrt, ol_nz);
                            a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                            for (uint32_t fk = 0; fk < matched_plan->count; fk++) {
                                int32_t pdst = (int32_t)(fk * sizeof(JSProperty) +
                                                         offsetof(JSProperty, u.value));
                                const TJitObjLitFieldSpec *fs = &fspecs[fk];
                                if (fs->kind == 1 || fs->kind == 2) {
                                    int breg = (fs->kind == 2) ? A64_TJIT_ARG : A64_TJIT_LOC;
                                    a64_ldp_jsval(c, A64_X8, A64_X9, breg,
                                                  (int32_t)(fs->slot * 16u));
                                    a64_emit_jsval_dup_inline(c, A64_X8, A64_X9, A64_X10);
                                    a64_stp_jsval(c, A64_X8, A64_X9, A64_X2, pdst);
                                } else if (fs->is_ref) {
                                    a64_mov_ri64(c, A64_X8, fs->bits);
                                    a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
                                    a64_add_ri(c, 0, A64_X10, A64_X10, 1);
                                    a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
                                    a64_mov_ri64(c, A64_X9, JS_TAG_STRING);
                                    a64_stp_jsval(c, A64_X8, A64_X9, A64_X2, pdst);
                                } else if (fs->tag == JS_TAG_FLOAT64) {
                                    if (fs->bits == 0ULL)
                                        a64_movz(c, 1, A64_X8, 0, 0);
                                    else
                                        a64_mov_ri64(c, A64_X8, fs->bits);
                                    a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
                                    a64_stp_jsval(c, A64_X8, A64_X9, A64_X2, pdst);
                                } else {
                                    if ((int32_t)fs->bits == 0)
                                        a64_movz(c, 1, A64_X8, 0, 0);
                                    else
                                        a64_mov_ri64(c, A64_X8,
                                                     (uint64_t)(int64_t)(int32_t)fs->bits);
                                    if (fs->tag == 0)
                                        a64_movz(c, 1, A64_X9, 0, 0);
                                    else
                                        a64_mov_ri64(c, A64_X9, (uint64_t)(int64_t)fs->tag);
                                    a64_stp_jsval(c, A64_X8, A64_X9, A64_X2, pdst);
                                }
                            }
                        } else {
                            a64_b_lbl(c, slow_lbl);
                        }
                        tb_bind_label(c, cont_lbl);
                        next_pos = fused_end;
                        break;
                    }
                    int32_t cont_lbl = tb_new_label(c);
                    int32_t slow_lbl = a64_t2_add_cold(
                        cu, A64_T2_COLD_HELPER0_PTR, pos, next_pos, cont_lbl,
                        (void *)(uintptr_t)tjit_fast_objlit_alloc, 0, 0, matched_site);
                    uint8_t *ol_st = tjit_a64_ensure_objlit_alloc_stub(jrt);
                    if (ol_st) {
                        a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)matched_site);
                        a64_call_stub_ptr(c, jrt, ol_st);
                        a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                    } else {
                        a64_b_lbl(c, slow_lbl);
                    }
                    tb_bind_label(c, cont_lbl);
                    break;
                }
                uint32_t def_cnt = 0;
                for (uint32_t scan = next_pos; scan < bc_len;) {
                    if (cu->boundaries[scan >> 3] & (1u << (scan & 7u)))
                        break;
                    int sop = bc[scan], ssz = tc_opcode_size(sop);
                    if (ssz <= 0 || scan + (uint32_t)ssz > bc_len)
                        break;
                    if (sop == OP_object || sop == OP_array_from || sop == OP_return ||
                        sop == OP_return_undef || tc_branch_target(bc, scan, sop) >= 0)
                        break;
                    if (sop == OP_define_field)
                        def_cnt++;
                    scan += (uint32_t)ssz;
                }
                uint32_t pre_cap =
                    (def_cnt == 0)
                        ? 0u
                        : (def_cnt <= 4u ? 4u : (def_cnt <= 6u ? 6u : (def_cnt <= 9u ? 9u : 0u)));
                a64_mov_ri32(c, A64_X1, (int32_t)pre_cap);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_object, 1,
                                          &did_helper);
                break;
            }
            case OP_define_field: {
                uint32_t atom = get_u32(bc + pos + 1);
                TJitObjLitSite *def_site = NULL;
                uint32_t def_slot = 0;
                for (uint32_t i = 0; i < cu->obj_plan_cnt && !def_site; i++) {
                    for (uint32_t k = 0; k < cu->obj_plans[i].count; k++) {
                        if (cu->obj_plans[i].def_pos[k] == pos) {
                            def_site = &cu->obj_sites[i];
                            def_slot = k;
                            break;
                        }
                    }
                }
                if (def_site) {
                    int32_t cont_lbl = tb_new_label(c);
                    int32_t slow_lbl =
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                        (void *)(uintptr_t)tjit_slow_define_field, atom, 0, NULL);
                    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                    a64_cmn_ri(c, 0, A64_X9, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)def_site);
                    a64_ldr64(c, A64_X10, A64_X10, (int64_t)offsetof(TJitObjLitSite, shape));
                    a64_cbz_lbl(c, 1, A64_X10, slow_lbl);
                    a64_ldr64(c, A64_X11, A64_X8, (int64_t)offsetof(JSObject, shape));
                    a64_cmp_rr(c, 1, A64_X11, A64_X10);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, prop));
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                    a64_stp_jsval(
                        c, A64_X0, A64_X1, A64_X10,
                        (int32_t)(def_slot * sizeof(JSProperty) + offsetof(JSProperty, u.value)));
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    tb_bind_label(c, cont_lbl);
                    break;
                }
                a64_mov_ri32(c, A64_X1, (int32_t)atom);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_field, 1,
                                          &did_helper);
                break;
            }
            case OP_define_array_el:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_array_el, 1,
                                          &did_helper);
                break;
            case OP_array_from: {
                uint32_t af_argc = get_u16(bc + pos + 1);
                a64_mov_ri32(c, A64_X1, (int32_t)af_argc);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_array_from, 1,
                                          &did_helper);
                break;
            }
            case OP_append:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_append, 1,
                                          &did_helper);
                break;
            case OP_apply:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u16(bc + pos + 1));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_apply, 1,
                                          &did_helper);
                break;
            case OP_regexp:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_regexp, 1,
                                          &did_helper);
                break;
            case OP_fclosure8:
            case OP_fclosure: {
                uint32_t fidx = (op == OP_fclosure8) ? bc[pos + 1] : get_u32(bc + pos + 1);
                if (cu->b->cpool && fidx < (uint32_t)cu->b->cpool_count) {
                    JSValue cval = cu->b->cpool[fidx];
                    if (JS_VALUE_GET_TAG(cval) == JS_TAG_FUNCTION_BYTECODE) {
                        JSFunctionBytecode *ccb = (JSFunctionBytecode *)JS_VALUE_GET_PTR(cval);
                        if (tc_can_fast_fclosure_refs(ccb)) {
                            int32_t cont_lbl = tb_new_label(c);
                            int32_t slow_lbl = a64_t2_add_cold(
                                cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                (void *)(uintptr_t)tjit_slow_fclosure, fidx, 0, NULL);
                            TJitClosSite *csite =
                                jrt ? tjit_alloc_clos_site(jrt, cu->b, ccb) : NULL;
                            uint8_t *fc_st =
                                (csite && jrt) ? tjit_a64_ensure_fclosure_fast_stub(jrt) : NULL;
                            if (csite && fc_st) {
                                a64_mov_ri64(c, A64_X2, (uint64_t)(uintptr_t)csite);
                                a64_call_stub_ptr(c, jrt, fc_st);
                            } else if (csite) {
                                a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                                a64_mov_rr(c, 1, A64_X1, A64_TJIT_ST);
                                a64_mov_ri64(c, A64_X2, (uint64_t)(uintptr_t)csite);
                                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_fast_fclosure_site_cold);
                            } else {
                                a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                                if (ccb->closure_var_count == 0) {
                                    a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)ccb);
                                    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_fast_fclosure0);
                                } else {
                                    a64_mov_rr(c, 1, A64_X1, A64_TJIT_ST);
                                    a64_mov_ri64(c, A64_X2, (uint64_t)(uintptr_t)ccb);
                                    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_fast_fclosure_refs);
                                }
                            }
                            a64_cbz_lbl(c, 1, A64_X0, slow_lbl);
                            a64_mov_ri64(c, A64_X1, (uint64_t)(int64_t)JS_TAG_OBJECT);
                            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                            tb_bind_label(c, cont_lbl);
                            break;
                        }
                    }
                }
                a64_mov_ri32(c, A64_X1, (int32_t)fidx);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_fclosure, 1,
                                          &did_helper);
                break;
            }
            case OP_close_loc: {
                uint32_t idx = get_u16(bc + pos + 1);
                int vri = (b->vardefs && idx < (uint32_t)b->var_count)
                              ? b->vardefs[b->arg_count + idx].var_ref_idx
                              : -1;
                if (vri >= 0 && vri < b->var_ref_count && vri < 4096) {
                    int32_t skip_lbl = tb_new_label(c);
                    if (cu->cur_lp1 == 0) {
                        int32_t slow_lbl =
                            a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, skip_lbl,
                                            (void *)(uintptr_t)tjit_slow_close_loc, idx, 0, NULL);
                        a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
                        a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                        a64_ldr64(c, A64_X0, A64_X0, (int64_t)offsetof(JSStackFrame, var_refs));
                        a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                        a64_ldr64(c, A64_X0, A64_X0, (int64_t)vri * 8);
                        a64_cbnz_lbl(c, 1, A64_X0, slow_lbl);
                        tb_bind_label(c, skip_lbl);
                        break;
                    }
                    a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
                    a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                    a64_ldr64(c, A64_X0, A64_X0, (int64_t)offsetof(JSStackFrame, var_refs));
                    a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                    a64_ldr64(c, A64_X0, A64_X0, (int64_t)vri * 8);
                    a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                    a64_mov_ri32(c, A64_X1, (int32_t)idx);
                    a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_close_loc, 1,
                                              &did_helper);
                    tb_bind_label(c, skip_lbl);
                    break;
                }
                a64_mov_ri32(c, A64_X1, (int32_t)idx);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_close_loc, 1,
                                          &did_helper);
                break;
            }
            case OP_set_name:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_set_name, 1,
                                          &did_helper);
                break;
            case OP_special_object: {
                uint8_t sarg = bc[pos + 1];
                if (sarg == OP_SPECIAL_OBJECT_NULL_PROTO) {
                    a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_null_proto, 1,
                                              &did_helper);
                    break;
                }
                if (sarg == OP_SPECIAL_OBJECT_THIS_FUNC && a64_t2_is_self_callee_push_pc(cu, pos)) {
                    a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, func_obj));
                    a64_mov_ri32(c, A64_X1, TJIT_TAG_BORROWED_SELF);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    break;
                }
                int32_t soff = (sarg == OP_SPECIAL_OBJECT_THIS_FUNC)
                                   ? (int32_t)offsetof(TJitState, func_obj)
                                   : (int32_t)offsetof(TJitState, new_target);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, soff);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            }
            case OP_rest:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u16(bc + pos + 1));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_rest, 1,
                                          &did_helper);
                break;
            case OP_check_ctor: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_check_ctor, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_ST, (int64_t)(offsetof(TJitState, new_target) + 8));
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_check_ctor_return: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t push_true_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_check_ctor_ret, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
                a64_b_cond_lbl(c, A64_CC_NE, push_true_lbl);
                a64_mov_ri32(c, A64_X0, 0);
                a64_mov_ri32(c, A64_X1, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, cont_lbl);
                tb_bind_label(c, push_true_lbl);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_mov_ri32(c, A64_X0, 1);
                a64_mov_ri32(c, A64_X1, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_get_super:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_get_super, 1,
                                          &did_helper);
                break;
            case OP_get_super_value:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_get_super_value, 1,
                                          &did_helper);
                break;
            case OP_check_object: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_check_object, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_to_object: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_to_object, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_to_propkey: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_to_propkey, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cbz_lbl(c, 0, A64_X1, cont_lbl);
                a64_cmn_ri(c, 0, A64_X1, 7);
                a64_b_cond_lbl(c, A64_CC_EQ, cont_lbl);
                a64_cmn_ri(c, 0, A64_X1, 8);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_to_propkey2: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_to_propkey2, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -24);
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_copy_data_properties:
                a64_mov_ri32(c, A64_X1, bc[pos + 1]);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_copy_data_props, 1,
                                          &did_helper);
                break;
            case OP_define_method:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
                a64_mov_ri32(c, A64_X2, bc[pos + 5]);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_method, 1,
                                          &did_helper);
                break;
            case OP_define_method_computed:
                a64_mov_ri32(c, A64_X1, 0);
                a64_mov_ri32(c, A64_X2, (int32_t)(bc[pos + 1] | 0x100u));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_method, 1,
                                          &did_helper);
                break;
            case OP_define_class:
            case OP_define_class_computed:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
                a64_mov_ri32(
                    c, A64_X2,
                    (int32_t)(bc[pos + 5] | (op == OP_define_class_computed ? 0x100u : 0u)));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_class, 1,
                                          &did_helper);
                break;
            case OP_delete:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_delete, 1,
                                          &did_helper);
                break;
            case OP_for_in_start:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_for_in_start, 1,
                                          &did_helper);
                break;
            case OP_for_in_next: {
                uint8_t *fi_st = jrt ? tjit_a64_ensure_for_in_next_stub(jrt) : NULL;
                if (fi_st) {
                    int32_t cont_lbl = tb_new_label(c);
                    int32_t slow_lbl =
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                        (void *)(uintptr_t)tjit_slow_for_in_next, 0, 0, NULL);
                    a64_call_stub_ptr(c, jrt, fi_st);
                    a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                    tb_bind_label(c, cont_lbl);
                    break;
                }
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_for_in_next, 1,
                                          &did_helper);
                break;
            }
            case OP_for_of_start:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_for_of_start, 1,
                                          &did_helper);
                break;
            case OP_for_of_next: {
                uint32_t depth = bc[pos + 1];
                int32_t off_b = (-3 - (int32_t)depth) * 16;
                int32_t cont_lbl = tb_new_label(c);
                int32_t check_done_lbl = tb_new_label(c);
                int32_t already_done_lbl = tb_new_label(c);
                int32_t try_gen_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_for_of_next, depth, 0, NULL);
                int32_t fused_body_lbl = -1;
                if (next_pos < bc_len &&
                    !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                    cu->pc_labels[next_pos] < 0 &&
                    (bc[next_pos] == OP_if_false8 || bc[next_pos] == OP_if_false)) {
                    int32_t btgt = tc_branch_target(bc, next_pos, bc[next_pos]);
                    if (btgt >= 0 && (uint32_t)btgt < bc_len && cu->pc_labels[btgt] >= 0)
                        fused_body_lbl = a64_t2_get_branch_target_lbl(cu, (uint32_t)btgt);
                }

                a64_ldp_jsval(c, A64_X9, A64_X10, A64_TJIT_SP, off_b + 16);
                a64_mov_ri32(c, A64_X11, (int32_t)TJIT_TAG_FAST_ARR_ITER);
                a64_cmp_rr(c, 0, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_NE, try_gen_lbl);
                a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, off_b);
                a64_cmn_ri(c, 0, A64_X10, 1);
                a64_b_cond_lbl(c, A64_CC_NE, already_done_lbl);

                {
                    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
                    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
                    a64_ldrb(c, A64_X11, A64_X8, (int64_t)fa_o);
                    a64_mov_ri32(c, A64_X12, fa_m);
                    a64_tst_rr(c, 0, A64_X11, A64_X12);
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                }
                a64_ldr32(c, A64_X11, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
                a64_cmp_rr(c, 0, A64_X9, A64_X11);
                a64_b_cond_lbl(c, A64_CC_HS, check_done_lbl);

                a64_add_ri(c, 0, A64_X12, A64_X9, 1);
                a64_str32(c, A64_X12, A64_TJIT_SP, off_b + 16);
                a64_uxtw(c, A64_X9, A64_X9);
                a64_ldr64(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
                a64_add_ext64(c, A64_X12, A64_X12, A64_X9, 4);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X12, 0);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X13);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                if (fused_body_lbl >= 0) {
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_b_lbl(c, fused_body_lbl);
                } else {
                    a64_mov_ri64(c, A64_X13, JS_TAG_BOOL);
                    a64_stp_jsval(c, A64_XZR, A64_X13, A64_TJIT_SP, 16);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                    a64_b_lbl(c, cont_lbl);
                }

                tb_bind_label(c, check_done_lbl);
                a64_ldr64(c, A64_X12, A64_X8, (int64_t)offsetof(JSObject, prop));
                a64_ldp_jsval(c, A64_X13, A64_X14, A64_X12, 0);
                a64_cbnz_lbl(c, 0, A64_X14, slow_lbl);
                a64_cmp_rr(c, 0, A64_X11, A64_X13);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X12, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
                a64_str32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X13, A64_TJIT_SP, off_b);

                tb_bind_label(c, already_done_lbl);
                a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X13, A64_TJIT_SP, 0);
                a64_mov_ri32(c, A64_X14, 1);
                a64_mov_ri64(c, A64_X15, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X14, A64_X15, A64_TJIT_SP, 16);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, cont_lbl);

                tb_bind_label(c, try_gen_lbl);
                {
                    int32_t gen_done_true = tb_new_label(c), stub_gen_exc = tb_new_label(c);
                    int32_t try_ms_lbl = tb_new_label(c), ms_done_lbl = tb_new_label(c);
                    a64_ldp_jsval(c, A64_X0, A64_X10, A64_TJIT_SP, off_b);
                    a64_cmn_ri(c, 0, A64_X10, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_ldrh(c, A64_X11, A64_X0, (int64_t)offsetof(JSObject, class_id));
                    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_GENERATOR);
                    a64_b_cond_lbl(c, A64_CC_NE, try_ms_lbl);
                    uint8_t *gf_stub = tjit_a64_ensure_gen_for_of_next_stub(jrt);
                    if (gf_stub) {
                        a64_add_ri(c, 1, A64_X1, A64_TJIT_SP, off_b);
                        a64_mov_ri32(c, A64_X2, -3 - (int32_t)depth);
                        a64_add_ri(c, 1, A64_X3, A64_TJIT_BC, (int64_t)(pos + 2u));
                        a64_call_stub_ptr(c, jrt, gf_stub);
                        a64_cmp_ri(c, 0, A64_X0, 0);
                        a64_b_cond_lbl(c, A64_CC_GT, slow_lbl);
                        a64_b_cond_lbl(c, A64_CC_LT, stub_gen_exc);
                        if (fused_body_lbl >= 0) {
                            a64_ldr32(c, A64_X12, A64_TJIT_SP, 16);
                            a64_cbnz_lbl(c, 0, A64_X12, gen_done_true);
                            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                            a64_b_lbl(c, fused_body_lbl);
                            tb_bind_label(c, gen_done_true);
                        }
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                        a64_b_lbl(c, cont_lbl);

                    } else {
                        a64_b_lbl(c, slow_lbl);
                    }

                    /* AH2: Zero-JSStackFrame Map/Set iterator step with fused_body_lbl branch fusion! */
                    tb_bind_label(c, try_ms_lbl);
                    a64_sub_ri(c, 0, A64_X11, A64_X11, JS_CLASS_MAP_ITERATOR);
                    a64_cmp_ri(c, 0, A64_X11, 1);
                    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
                    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                    a64_add_ri(c, 1, A64_X1, A64_TJIT_SP, off_b);
                    a64_mov_rr(c, 1, A64_X2, A64_TJIT_SP);
                    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_for_of_next_map_set_direct);
                    a64_cmp_ri(c, 0, A64_X0, 0);
                    a64_b_cond_lbl(c, A64_CC_LT, stub_gen_exc);
                    a64_b_cond_lbl(c, A64_CC_NE, ms_done_lbl);
                    if (fused_body_lbl >= 0) {
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, fused_body_lbl);
                    } else {
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                        a64_b_lbl(c, cont_lbl);
                    }
                    tb_bind_label(c, ms_done_lbl);
                    a64_cmp_ri(c, 0, A64_X0, 2);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                    a64_b_lbl(c, cont_lbl);

                    tb_bind_label(c, stub_gen_exc);
                    if (cu->cur_lp1 > 0)
                        a64_t2_emit_loop_writeback(c, &cu->loops[cu->cur_lp1 - 1u]);
                    a64_add_ri(c, 1, A64_X9, A64_TJIT_BC, (int64_t)pos);
                    a64_str64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
                    a64_b_lbl(c, cu->exit_exception_lbl);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_iterator_next:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_iterator_next, 1,
                                          &did_helper);
                break;
            case OP_iterator_get_value_done:
                a64_t2_emit_synced_helper(
                    cu, pos, (void *)(uintptr_t)tjit_slow_iterator_get_value_done, 1, &did_helper);
                break;
            case OP_iterator_call:
                a64_mov_ri32(c, A64_X1, bc[pos + 1]);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_iterator_call, 1,
                                          &did_helper);
                break;
            case OP_iterator_close: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t drop_done_lbl = tb_new_label(c);
                int32_t chk_fast_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_iterator_close, 0, 0, NULL);
                a64_ldr32(c, A64_X10, A64_TJIT_SP, -40);
                a64_cmp_ri(c, 0, A64_X10, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_NE, chk_fast_lbl);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_cmn_ri(c, 0, A64_X9, 9);
                a64_b_cond_lbl(c, A64_CC_LO, drop_done_lbl);
                a64_ldr32(c, A64_X11, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X11, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_sub_ri(c, 0, A64_X11, A64_X11, 1);
                a64_str32(c, A64_X11, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_b_lbl(c, drop_done_lbl);

                tb_bind_label(c, chk_fast_lbl);
                if (jrt && ctx == b->realm) {
                    a64_ldr32(c, A64_X9, A64_TJIT_SP, -24);
                    a64_mov_ri32(c, A64_X11, (int32_t)TJIT_TAG_FAST_ARR_ITER);
                    a64_cmp_rr(c, 0, A64_X9, A64_X11);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_ldr64(c, A64_X11, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                    a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSRuntime, property_ic_epoch));
                    a64_cbz_lbl(c, 1, A64_X11, slow_lbl);
                    a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->no_ret_epoch);
                    a64_ldr64(c, A64_X12, A64_X12, 0);
                    a64_cmp_rr(c, 1, A64_X11, A64_X12);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_cmn_ri(c, 0, A64_X10, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_ldr64(c, A64_X8, A64_TJIT_SP, -48);
                    a64_ldr32(c, A64_X11, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_cmp_ri(c, 0, A64_X11, 1);
                    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                    a64_sub_ri(c, 0, A64_X11, A64_X11, 1);
                    a64_str32(c, A64_X11, A64_X8, A64_QJS_REF_COUNT_OFF);
                } else {
                    a64_b_lbl(c, slow_lbl);
                }
                tb_bind_label(c, drop_done_lbl);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_private_symbol: {
                uint32_t patom = get_u32(bc + pos + 1);
                a64_mov_ri32(c, A64_X1, op);
                a64_mov_ri32(c, A64_X2, (int32_t)patom);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_private_op, 1,
                                          &did_helper);
                break;
            }
            case OP_get_private_field:
            case OP_put_private_field:
            case OP_check_brand:
            case OP_define_private_field:
            case OP_private_in:
            case OP_add_brand:
            case OP_set_proto:
            case OP_set_name_computed:
            case OP_set_home_object:
                a64_mov_ri32(c, A64_X1, op);
                a64_mov_ri32(c, A64_X2, 0);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_private_op, 1,
                                          &did_helper);
                break;
            default:
                /* Any unhandled rare opcode gracefully declines Tier-2 compile so Tier-1 remains active */
                return 0;
            }
            if (sync_lp && did_helper && !prev_uncond) {
                uint8_t saved_lp1 = cu->cur_lp1;
                cu->cur_lp1 = 0; /* var_buf is already authoritative after synced helper */
                int32_t rel_deopt = a64_t2_add_deopt(cu, next_pos);
                cu->cur_lp1 = saved_lp1;
                a64_t2_emit_loop_preload_and_guards(c, &cu->loops[saved_lp1 - 1u], rel_deopt);
            }
            break;
        }
        }

        pos = next_pos;
    }

    a64_t2_flush_vs(cu, 0);
    return !c->oom;
}

/* ============================================================================
 * Pass 2: Loop-Exit Write-Back Shims, Cold/Deopt Tail & Arena Publishing
 * ============================================================================ */
static int a64_t2_emit_pass2_and_publish(A64T2Ctx *cu)
{
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->code;

    const int pre_nr =
        (cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0)
            ? a64_prove_no_ref_locals(b, cu->aliased_loc_mask, cu->has_high_loc_alias)
            : 0;
    if (cu->elide.elide_rest_loc < 0 &&
        (!cu->has_fclosure || (!cu->has_define_class && b->var_ref_count <= 8))) {
        int sv_kind = (cu->loop_cnt > 0) ? 2 : 0;
        cu->has_folded_entry = a64_emit_folded_direct_frame_common(
            c, jrt, b, sv_kind, cu->has_inline_sites ? 1 : 0, cu->uses_this, cu->has_fclosure,
            cu->elide.elide_args_is_mapped, pre_nr, cu->has_arg_mut, cu->body_start_lbl,
            &cu->folded_entry_lbl, &cu->folded_epilogue_lbl, &cu->folded_cst_off);
    }

    if (cu->has_folded_entry && cu->folded_epilogue_lbl >= 0) {
        const int sv_kind = (cu->loop_cnt > 0) ? 2 : 0;
        const int32_t stk_off = cu->has_inline_sites ? 464 : ((sv_kind == 2) ? 160 : 48);
        const int32_t stk_slots = (b->stack_size > 0) ? (int32_t)b->stack_size : 1;
        const int32_t pad_off = stk_off + stk_slots * 16;
        const int32_t var_off = pad_off + (int32_t)b->arg_count * 16;
        const int32_t cst_off = cu->folded_cst_off;
        const int32_t fold_sz = cst_off + 208;
        int32_t stk_margin = ((fold_sz + 1024 + 511) & ~511) * TJIT_STACK_MARGIN_SCALE;
        if (stk_margin < 1536 * TJIT_STACK_MARGIN_SCALE)
            stk_margin = 1536 * TJIT_STACK_MARGIN_SCALE;

        if (cu->has_self_fast_entry && cu->self_fast_entry_lbl >= 0) {
            int32_t self_ovf_lbl = tb_new_label(c);
            tb_bind_label(c, cu->self_fast_entry_lbl);
            a64_bti_c(c);
#ifdef QJS_DEBUGGER
            {
                int32_t s_dok = tb_new_label(c);
                a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
                a64_cbz_lbl(c, 1, A64_X12, s_dok);
                a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
                a64_cbnz_lbl(c, 1, A64_X13, self_ovf_lbl);
                a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
                a64_cbz_lbl(c, 1, A64_X13, s_dok);
                a64_ldrb(c, A64_X13, A64_X12,
                         (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
                a64_cbnz_lbl(c, 0, A64_X13, self_ovf_lbl);
                tb_bind_label(c, s_dok);
            }
#endif
            a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
            a64_mov_ri32(c, A64_X13, stk_margin);
            a64_add_rr(c, 1, A64_X12, A64_X12, A64_X13);
            a64_mov_sp(c, A64_X13, A64_SP);
            a64_cmp_rr(c, 1, A64_X13, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LO, self_ovf_lbl);
            a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, self_ovf_lbl);
            a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

            a64_sub_ri(c, 1, A64_SP, A64_SP, fold_sz);
            a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_mov_sp(c, A64_FP, A64_SP);
            a64_stp64(c, A64_X22, A64_X23, A64_SP, 16);
            a64_stp64(c, A64_X24, A64_X25, A64_SP, 32);
            if (sv_kind == 2) {
                a64_stp64(c, A64_X26, A64_X27, A64_SP, 48);
                a64_str64(c, A64_X28, A64_SP, 64);
                a64_fstp64(c, A64_D8, A64_D9, A64_SP, 80);
                a64_fstp64(c, A64_D10, A64_D11, A64_SP, 96);
                a64_fstp64(c, A64_D12, A64_D13, A64_SP, 112);
                a64_fstp64(c, A64_D14, A64_D15, A64_SP, 128);
            }

            a64_mov_rr(c, 1, A64_X13, A64_TJIT_ST);
            a64_add_ri(c, 1, A64_TJIT_ST, A64_SP, cst_off);
            a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_stp64(c, A64_X22, A64_X23, A64_TJIT_ST, 168);
            a64_stp64(c, A64_X13, A64_X5, A64_TJIT_ST, 184);

            a64_ldr64(c, A64_X10, A64_X13, (int64_t)offsetof(TJitState, func_obj));
            a64_mov_ri64(c, A64_X12, JS_TAG_OBJECT);
            a64_stp_jsval(c, A64_X10, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, func_obj));
            if (b->closure_var_count > 0) {
                a64_ldr64(c, A64_X15, A64_X13, (int64_t)offsetof(TJitState, var_refs));
                a64_str64(c, A64_X15, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
            }

            a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
            if (b->var_count > 0) {
                a64_add_ri(c, 1, A64_TJIT_LOC, A64_SP, var_off);
                a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
                for (int k = 0; k < b->var_count; k++)
                    a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_LOC, k * 16);
            }
            a64_mov_rr(c, 1, A64_TJIT_ARG, A64_X9);

            if (cu->use_thin_self_st) {
                a64_mov_sp(c, A64_X12, A64_SP);
                a64_mvn_rr(c, 1, A64_X12, A64_X12);
                a64_str64(c, A64_X12, A64_TJIT_ST, 200);
                a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
                a64_str64(c, A64_TJIT_ARG, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
                a64_mov_ri32(
                    c, A64_X12,
                    (int32_t)((uint32_t)(uint16_t)cst_off | ((uint32_t)(uint16_t)stk_off << 16)));
                a64_str32(c, A64_X12, A64_TJIT_ST, 160);
                a64_mov_ri32(c, A64_X12, TJIT_CALL_MODE_THIN_SELF);
                a64_orr_rr(c, 0, A64_X12, A64_X2, A64_X12);
                a64_str32(c, A64_X12, A64_TJIT_ST, 164);
                if (b->cpool_count > 0) {
                    a64_ldr64(c, A64_X12, A64_X13, (int64_t)offsetof(TJitState, cpool));
                    a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                }
            } else {
                if (b->var_count == 0)
                    a64_add_ri(c, 1, A64_TJIT_LOC, A64_SP, var_off);
                a64_mov_ri32(c, A64_X12, (int32_t)b->arg_count);
                a64_str32(c, A64_X12, A64_TJIT_ST, 160);
                a64_str32(c, A64_X2, A64_TJIT_ST, 164);
                a64_mov_sp(c, A64_X12, A64_SP);
                a64_mvn_rr(c, 1, A64_X12, A64_X12);
                a64_str64(c, A64_X12, A64_TJIT_ST, 200);
                a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)b);
                a64_stp64(c, A64_TJIT_CTX, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, ctx));
                a64_stp64(c, A64_TJIT_LOC, A64_TJIT_ARG, A64_TJIT_ST,
                          (int32_t)offsetof(TJitState, var_buf));
                a64_stp64(c, A64_TJIT_SP, A64_XZR, A64_TJIT_ST, (int32_t)offsetof(TJitState, sp));
                if (b->cpool_count > 0) {
                    a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)b->cpool);
                    a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                } else {
                    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                }
                if (b->closure_var_count == 0)
                    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
                a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, new_target));
                a64_mov_ri32(c, A64_X12, (int32_t)b->arg_count);
                a64_stp64(c, A64_TJIT_ARG, A64_X12, A64_TJIT_ST,
                          (int32_t)offsetof(TJitState, argv));
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
            }
            a64_b_lbl(c, cu->body_start_lbl);

            tb_bind_label(c, self_ovf_lbl);
            if (cu->thin_mat_lbl >= 0) {
                a64_mov_rr(c, 1, A64_X15, A64_LR);
                a64_bl_lbl(c, cu->thin_mat_lbl);
                a64_mov_rr(c, 1, A64_LR, A64_X15);
            }
            a64_ldr64(c, A64_X10, A64_TJIT_ST, (int64_t)offsetof(TJitState, func_obj));
            a64_mov_ri64(c, A64_X12, JS_TAG_OBJECT);
            a64_str64(c, A64_X12, A64_X9, -8);
            a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)b);
            a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
            a64_mov_ri32(c, A64_X1, (int32_t)b->arg_count);
            a64_mov_ri32(c, A64_X12, 4);
            a64_orr_rr(c, 0, A64_X2, A64_X2, A64_X12);
            if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5])) {
                a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
            } else {
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
                a64_br(c, A64_IP0);
            }

            if (cu->thin_mat_lbl >= 0) {
                int32_t tm_done = tb_new_label(c);
                tb_bind_label(c, cu->thin_mat_lbl);
                a64_stp64_pre(c, A64_X12, A64_X13, A64_SP, -16);
                a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
                a64_cbnz_lbl(c, 1, A64_X12, tm_done);
                a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)b);
                a64_stp64(c, A64_TJIT_CTX, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, ctx));
                if (b->var_count > 0) {
                    a64_stp64(c, A64_TJIT_LOC, A64_TJIT_ARG, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, var_buf));
                } else {
                    a64_sub_ri(c, 1, A64_X12, A64_TJIT_ST, cst_off - var_off);
                    a64_stp64(c, A64_X12, A64_TJIT_ARG, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, var_buf));
                }
                a64_stp64(c, A64_TJIT_SP, A64_XZR, A64_TJIT_ST, (int32_t)offsetof(TJitState, sp));
                a64_sub_ri(c, 1, A64_X12, A64_TJIT_ST, cst_off);
                a64_add_ri(c, 1, A64_X13, A64_X12, stk_off);
                a64_str64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
                a64_mvn_rr(c, 1, A64_X12, A64_X12);
                a64_str64(c, A64_X12, A64_TJIT_ST, 200);
                if (b->cpool_count > 0) {
                    a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)b->cpool);
                    a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                } else {
                    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                }
                if (b->closure_var_count == 0)
                    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X13, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
                a64_stp_jsval(c, A64_XZR, A64_X13, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, new_target));
                a64_mov_ri32(c, A64_X12, (int32_t)b->arg_count);
                a64_stp64(c, A64_TJIT_ARG, A64_X12, A64_TJIT_ST,
                          (int32_t)offsetof(TJitState, argv));
                a64_str32(c, A64_X12, A64_TJIT_ST, 160);
                a64_ldrb(c, A64_X13, A64_TJIT_ST, 164);
                a64_mov_ri32(c, A64_X12, ~TJIT_CALL_MODE_THIN_SELF);
                a64_and_rr(c, 0, A64_X13, A64_X13, A64_X12);
                a64_str32(c, A64_X13, A64_TJIT_ST, 164);
                tb_bind_label(c, tm_done);
                a64_ldp64_post(c, A64_X12, A64_X13, A64_SP, 16);
                a64_ret(c);
            }

            if (cu->self_tco_lbl >= 0) {
                int32_t tco_call_fb = tb_new_label(c);
                int32_t tco_irq_lbl = tb_new_label(c);
                tb_bind_label(c, cu->self_tco_lbl);
#ifdef QJS_DEBUGGER
                a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
                a64_cbnz_lbl(c, 1, A64_X12, tco_call_fb);
#endif
                a64_add_ri(c, 1, A64_X12, A64_SP, cst_off);
                a64_cmp_rr(c, 1, A64_TJIT_ST, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                a64_add_ri(c, 1, A64_X12, A64_SP, stk_off);
                a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
                a64_cmp_rr(c, 1, A64_X13, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                a64_mov_sp(c, A64_X12, A64_SP);
                a64_mvn_rr(c, 1, A64_X12, A64_X12);
                a64_ldr64(c, A64_X13, A64_TJIT_ST, 200);
                a64_cmp_rr(c, 1, A64_X12, A64_X13);
                a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
                a64_cbnz_lbl(c, 1, A64_X12, tco_call_fb);
                if (cu->use_thin_self_st) {
                    int32_t tco_mode_ok = tb_new_label(c);
                    a64_ldrb(c, A64_X12, A64_TJIT_ST, 164);
                    a64_tbnz_lbl(c, A64_X12, 6, tco_mode_ok);
                    a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
                    a64_cbz_lbl(c, 1, A64_X13, tco_call_fb);
                    a64_ldr32(c, A64_X13, A64_TJIT_ST, 160);
                    a64_cmp_ri(c, 0, A64_X13, (int32_t)b->arg_count);
                    a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                    a64_mov_ri32(c, A64_X13, ~2);
                    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    a64_cmp_ri(c, 0, A64_X12, 4);
                    a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                    tb_bind_label(c, tco_mode_ok);
                } else {
                    a64_ldr32(c, A64_X12, A64_TJIT_ST, 160);
                    a64_cmp_ri(c, 0, A64_X12, (int32_t)b->arg_count);
                    a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                    a64_ldrb(c, A64_X12, A64_TJIT_ST, 164);
                    a64_mov_ri32(c, A64_X13, ~2);
                    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    a64_cmp_ri(c, 0, A64_X12, 4);
                    a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                }
                if (b->arg_count > 0) {
                    a64_ldr32(c, A64_X12, A64_TJIT_ARG, 8);
                    a64_ldr32(c, A64_X13, A64_X9, 8);
                    a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    for (int k = 1; k < b->arg_count; k++) {
                        a64_ldr32(c, A64_X13, A64_TJIT_ARG, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                        a64_ldr32(c, A64_X13, A64_X9, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    }
                    a64_tbnz_lbl(c, A64_X12, 31, tco_call_fb);
                }
                a64_ldr32(c, A64_X12, A64_TJIT_CTX,
                          (int64_t)offsetof(JSContext, interrupt_counter));
                a64_subs_ri32(c, A64_X12, A64_X12, 1);
                a64_b_cond_lbl(c, A64_CC_LE, tco_irq_lbl);
                a64_str32(c, A64_X12, A64_TJIT_CTX,
                          (int64_t)offsetof(JSContext, interrupt_counter));
                for (int k = 0; k < b->arg_count; k++) {
                    a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, k * 16);
                    a64_stp_jsval(c, A64_X12, A64_X13, A64_TJIT_ARG, k * 16);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
                a64_b_lbl(c, cu->body_start_lbl);

                tb_bind_label(c, tco_irq_lbl);
                for (int k = 0; k < b->arg_count; k++) {
                    a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, k * 16);
                    a64_stp_jsval(c, A64_X12, A64_X13, A64_TJIT_ARG, k * 16);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
                a64_mov_rr(c, 1, A64_X1, A64_TJIT_CTX);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_tco_poll_interrupts);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_b_lbl(c, cu->body_start_lbl);

                tb_bind_label(c, tco_call_fb);
                a64_bl_lbl(c, cu->self_fast_entry_lbl);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_b_lbl(c, cu->fast_ret_dispatch_lbl);
            }
        }

        if (cu->fast_ret_dispatch_lbl >= 0) {
            int32_t fr_not_fold = tb_new_label(c);
            int32_t fr_spill_ep = tb_new_label(c);
            int32_t fr_commit_x9 = tb_new_label(c);
            tb_bind_label(c, cu->fast_ret_dispatch_lbl);
            cu->fast_ret_dispatch_lbl = -1;
            a64_add_ri(c, 1, A64_X12, A64_SP, cst_off);
            a64_cmp_rr(c, 1, A64_TJIT_ST, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, fr_not_fold);
            a64_add_ri(c, 1, A64_X12, A64_SP, stk_off);
            a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
            a64_cmp_rr(c, 1, A64_X13, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, fr_not_fold);
            a64_mov_sp(c, A64_X12, A64_SP);
            a64_mvn_rr(c, 1, A64_X12, A64_X12);
            a64_ldr64(c, A64_X13, A64_TJIT_ST, 200);
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, fr_not_fold);
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbnz_lbl(c, 1, A64_X12, fr_spill_ep);
            if (!pre_nr && b->var_count > 0) {
                if (b->var_count <= 8) {
                    a64_ldr32(c, A64_X12, A64_TJIT_LOC, 8);
                    for (int k = 1; k < b->var_count; k++) {
                        a64_ldr32(c, A64_X13, A64_TJIT_LOC, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    }
                    a64_tbnz_lbl(c, A64_X12, 31, fr_spill_ep);
                } else {
                    a64_b_lbl(c, fr_spill_ep);
                }
            }
            a64_ldrb(c, A64_X12, A64_TJIT_ST, 164);
            if (cu->has_self_fast_entry && cu->use_thin_self_st) {
                int32_t fr_not_thin = tb_new_label(c);
                int32_t fr_thin_ok = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X12, TJIT_CALL_MODE_THIN_SELF | 6);
                a64_b_cond_lbl(c, A64_CC_EQ, fr_thin_ok);
                a64_cmp_ri(c, 0, A64_X12, TJIT_CALL_MODE_THIN_SELF | 4);
                a64_b_cond_lbl(c, A64_CC_NE, fr_not_thin);
                if (b->arg_count > 0) {
                    a64_ldr32(c, A64_X13, A64_TJIT_ARG, 8);
                    for (int k = 1; k < b->arg_count; k++) {
                        a64_ldr32(c, A64_X14, A64_TJIT_ARG, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X13, A64_X13, A64_X14);
                    }
                    a64_tbnz_lbl(c, A64_X13, 31, fr_spill_ep);
                }
                tb_bind_label(c, fr_thin_ok);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ARG, -16);
                a64_mov_rr(c, 1, A64_TJIT_SP, A64_TJIT_ARG);
                a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
                if (sv_kind == 2) {
                    a64_fldp64(c, A64_D14, A64_D15, A64_SP, 128);
                    a64_fldp64(c, A64_D12, A64_D13, A64_SP, 112);
                    a64_fldp64(c, A64_D10, A64_D11, A64_SP, 96);
                    a64_fldp64(c, A64_D8, A64_D9, A64_SP, 80);
                    a64_ldr64(c, A64_X28, A64_SP, 64);
                    a64_ldp64(c, A64_X26, A64_X27, A64_SP, 48);
                }
                a64_ldp64(c, A64_X22, A64_X23, A64_SP, 16);
                a64_ldp64(c, A64_X24, A64_X25, A64_SP, 32);
                a64_ldr64(c, A64_TJIT_ST, A64_TJIT_ST, 184);
                a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
                a64_add_ri(c, 1, A64_SP, A64_SP, fold_sz);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_ret(c);
                tb_bind_label(c, fr_not_thin);
            }
            if (!cu->has_arg_mut) {
                a64_cmp_ri(c, 0, A64_X12, 6);
                a64_b_cond_lbl(c, A64_CC_EQ, fr_commit_x9);
            }
            if (cu->has_self_fast_entry) {
                int32_t fr_not_s4 = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X12, 4);
                a64_b_cond_lbl(c, A64_CC_NE, fr_not_s4);
                if (b->arg_count > 0) {
                    a64_ldr32(c, A64_X13, A64_TJIT_ARG, 8);
                    for (int k = 1; k < b->arg_count; k++) {
                        a64_ldr32(c, A64_X14, A64_TJIT_ARG, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X13, A64_X13, A64_X14);
                    }
                    a64_tbnz_lbl(c, A64_X13, 31, fr_spill_ep);
                }
                a64_b_lbl(c, fr_commit_x9);
                tb_bind_label(c, fr_not_s4);
            }
            a64_b_lbl(c, fr_spill_ep);

            tb_bind_label(c, fr_commit_x9);
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
            if (sv_kind == 2) {
                a64_fldp64(c, A64_D14, A64_D15, A64_SP, 128);
                a64_fldp64(c, A64_D12, A64_D13, A64_SP, 112);
                a64_fldp64(c, A64_D10, A64_D11, A64_SP, 96);
                a64_fldp64(c, A64_D8, A64_D9, A64_SP, 80);
                a64_ldr64(c, A64_X28, A64_SP, 64);
                a64_ldp64(c, A64_X26, A64_X27, A64_SP, 48);
            }
            a64_ldp64(c, A64_X22, A64_X23, A64_SP, 16);
            a64_ldp64(c, A64_X24, A64_X25, A64_SP, 32);
            a64_ldr64(c, A64_TJIT_ST, A64_TJIT_ST, 184);
            a64_ldp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_add_ri(c, 1, A64_SP, A64_SP, fold_sz);
            a64_movz(c, 0, A64_X0, 0, 0);
            a64_ret(c);

            tb_bind_label(c, fr_spill_ep);
            if (cu->thin_mat_lbl >= 0)
                a64_bl_lbl(c, cu->thin_mat_lbl);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
            a64_b_lbl(c, cu->folded_epilogue_lbl);

            tb_bind_label(c, fr_not_fold);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
            a64_b_lbl(c, cu->exit_return_lbl);
        }
    }
    if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] < 0) {
        tb_bind_label(c, cu->thin_mat_lbl);
        a64_ret(c);
    }
    if (cu->fast_ret_dispatch_lbl >= 0) {
        tb_bind_label(c, cu->fast_ret_dispatch_lbl);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
        a64_b_lbl(c, cu->exit_return_clean_lbl);
        cu->fast_ret_dispatch_lbl = -1;
    }

    /* 1. Out-of-line Loop Exit Write-Back Shims */
    for (uint32_t si = 0; si < cu->exit_shim_cnt; si++) {
        const A64T2ExitShim *es = &cu->exit_shims[si];
        tb_bind_label(c, es->shim_lbl);
        a64_t2_emit_loop_writeback(c, &cu->loops[es->lp_idx]);
        a64_b_lbl(c, cu->pc_labels[es->tgt_pc]);
    }

    /* 2. Out-of-line Cold Slow & Speculative Deoptimization Stubs
     *    Note: `cu->stub_cnt` is snapshotted first in case loop reload guards append cold deopt entries,
     *    so iterating `i < cu->stub_cnt` processes every appended deopt stub in a single clean sweep! */
    for (uint32_t i = 0; i < cu->stub_cnt; i++) {
        /* Re-index cu->stubs[i] on each iteration in case realloc occurred! */
        A64T2ColdStub s = cu->stubs[i];
        tb_bind_label(c, s.stub_lbl);
        if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] >= 0 &&
            s.kind != A64_T2_COLD_FREE_VAL)
            a64_bl_lbl(c, cu->thin_mat_lbl);

        if (s.kind == A64_T2_COLD_SPEC_DEOPT) {
            /* 1) Materialize any live VStack items onto [X21] BEFORE overwriting var_buf */
            for (uint8_t k = 0; k < s.vs_cnt; k++) {
                uint8_t skt = (s.vs_snap[k].sid < 16u)
                                  ? cu->sound_kt[(size_t)s.pc_off * 16u + s.vs_snap[k].sid]
                                  : A64_KT_BOT;
                a64_t2_emit_materialize_vslot(c, &s.vs_snap[k], skt);
            }
            /* 2) Flush dirty loop-carried registers into var_buf/arg_buf */
            if (s.active_lp1 > 0)
                a64_t2_emit_loop_writeback(c, &cu->loops[s.active_lp1 - 1u]);
            /* 2b) Materialize elided arguments / rest array before resuming in NO_SPEC/Tier-0 */
            if (cu->elide.elide_args_loc >= 0 && s.pc_off >= cu->elide.elide_args_end) {
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
                a64_mov_ri32(c, A64_X1,
                             (int32_t)((uint32_t)cu->elide.elide_args_loc |
                                       ((uint32_t)cu->elide.elide_args_is_mapped << 16)));
                a64_mov_ri32(c, A64_X2, (int32_t)s.pc_off);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_elided_args);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
            } else if (cu->elide.elide_rest_loc >= 0 && s.pc_off >= cu->elide.elide_rest_end &&
                       s.pc_off < cu->elide.elide_rest_apply_end) {
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
                a64_mov_ri32(c, A64_X1, cu->elide.elide_rest_loc);
                a64_mov_ri32(c, A64_X2,
                             (int32_t)((cu->elide.elide_rest_first & 0xffffu) |
                                       (((uint32_t)cu->elide.elide_rest_kind & 1u) << 16)));
                a64_mov_ri32(c, A64_X3, (int32_t)s.pc_off);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_elided_rest);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
            }
            /* 3) Sync st->sp and invoke tjit_spec_deopt_continue(st, s.pc_off) */
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
            a64_mov_ri32(c, A64_X1, (int32_t)s.pc_off);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_spec_deopt_continue);
            a64_b_lbl(c, cu->exit_return_lbl);
            continue;
        }

        /* P1c: Fast bracket RX stubs (str_key_get_stub, get_el2_stub, and put_el_tail_stub when
         * the loop has no hoisted shape/fast-array guards) preserve X19..X28 & D8..D15 and never
         * touch var_buf/arg_buf, so a stub hit resumes directly without loop writeback/reload! */
        uint8_t *pre_fstub = NULL;
        if (s.kind == A64_T2_COLD_HELPER0) {
            if (s.fn_ptr == (void *)(uintptr_t)tjit_slow_get_array_el) {
                pre_fstub = tjit_a64_ensure_str_key_get_stub(jrt);
            } else if (s.fn_ptr == (void *)(uintptr_t)tjit_slow_get_array_el2) {
                pre_fstub = tjit_a64_ensure_get_el2_stub(jrt);
            } else if (s.fn_ptr == (void *)(uintptr_t)tjit_slow_put_array_el) {
                int lp_has_obj_guard = 0;
                if (s.active_lp1 > 0) {
                    const A64T2LoopPlan *lp_g = &cu->loops[s.active_lp1 - 1u];
                    for (uint8_t pi = 0; pi < lp_g->nslots; pi++) {
                        if (lp_g->slots[pi].hoist_shape || lp_g->slots[pi].hoist_fast_arr) {
                            lp_has_obj_guard = 1;
                            break;
                        }
                    }
                }
                if (!lp_has_obj_guard)
                    pre_fstub = tjit_a64_ensure_put_el_tail_stub(jrt);
            }
            if (pre_fstub && s.resume_lbl >= 0) {
                a64_call_stub_ptr(c, jrt, pre_fstub);
                a64_cbz_lbl(c, 0, A64_X0, s.resume_lbl);
            }
        }

        /* Non-deopt cold helper/IC stub: if inside a pinned loop, flush dirty registers before calling C! */
        if (s.active_lp1 > 0 && s.kind != A64_T2_COLD_POLY_GET && s.kind != A64_T2_COLD_POLY_PUT) {
            /* Preserve u_reg/tag_reg if A64_T2_COLD_FREE_VAL uses X0/X1 (writeback only clobbers X8, X9!) */
            a64_t2_emit_loop_writeback(c, &cu->loops[s.active_lp1 - 1u]);
        }

        int32_t resume_target = s.resume_lbl;
        int32_t post_reload_lbl = -1;
        if (s.active_lp1 > 0 && s.resume_lbl >= 0 && s.kind != A64_T2_COLD_POLY_GET &&
            s.kind != A64_T2_COLD_POLY_PUT) {
            post_reload_lbl = tb_new_label(c);
            resume_target = post_reload_lbl;
        }

        switch (s.kind) {
        case A64_T2_COLD_FREE_VAL: {
            if (s.tag_reg == A64_X1 && s.u_reg != A64_X1) {
                a64_mov_rr(c, 0, A64_X2, A64_X1);
                a64_mov_rr(c, 1, A64_X1, s.u_reg);
            } else {
                a64_mov_rr(c, 1, A64_X1, s.u_reg);
                a64_mov_rr(c, 0, A64_X2, s.tag_reg);
            }
            uint8_t *fv_st = jrt ? tjit_a64_ensure_free_val_stub(jrt) : NULL;
            if (fv_st) {
                a64_call_stub_ptr(c, jrt, fv_st);
            } else {
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_val_ctx);
            }
            a64_b_lbl(c, resume_target);
            break;
        }
        case A64_T2_COLD_HELPER0:
            if (!pre_fstub && s.fn_ptr == (void *)(uintptr_t)tjit_slow_put_array_el) {
                uint8_t *fstub = tjit_a64_ensure_put_el_tail_stub(jrt);
                if (fstub) {
                    a64_call_stub_ptr(c, jrt, fstub);
                    a64_cbz_lbl(c, 0, A64_X0, resume_target);
                }
            }
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_HELPER0_U32:
            a64_mov_ri32(c, A64_X1, (int32_t)s.arg1);
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_HELPER0_PTR:
            a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)s.ptr_arg);
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_HELPER2_U32:
            a64_mov_ri32(c, A64_X1, (int32_t)s.arg1);
            a64_mov_ri32(c, A64_X2, (int32_t)s.arg2);
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_HELPER3_VAR:
            a64_mov_ri32(c, A64_X1, (int32_t)s.arg1);
            a64_mov_ri32(c, A64_X2, (int32_t)s.arg2);
            a64_mov_ri64(c, A64_X3, (uint64_t)(uintptr_t)s.ptr_arg);
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_INTERRUPT:
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 0);
            a64_cbz_lbl(c, 0, A64_X0, resume_target);
            a64_cmp_ri(c, 0, A64_X0, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, cu->exit_return_lbl);
            a64_b_lbl(c, cu->exit_exception_lbl);
            break;
        case A64_T2_COLD_TO_BOOL_BR:
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 0);
            if (post_reload_lbl >= 0) {
                /* Re-verify & reload pinned registers before either branch_lbl or s.resume_lbl! */
                const A64T2LoopPlan *lp = &cu->loops[s.active_lp1 - 1u];
                int32_t saved_w0_true = tb_new_label(c);
                uint8_t saved_cur_lp1 = cu->cur_lp1;
                cu->cur_lp1 = 0; /* already written back! */
                int32_t rel_deopt_f = a64_t2_add_deopt(cu, s.resume_pc_off);
                int br_in_lp = (s.branch_pc_off >= lp->hdr_pc && s.branch_pc_off < lp->end_pc);
                int32_t rel_deopt_t = br_in_lp ? a64_t2_add_deopt(cu, s.branch_pc_off) : -1;
                cu->cur_lp1 = saved_cur_lp1;
                if (s.is_false_br)
                    a64_cbz_lbl(c, 0, A64_X0, saved_w0_true);
                else
                    a64_cbnz_lbl(c, 0, A64_X0, saved_w0_true);
                a64_t2_emit_loop_preload_and_guards(c, lp, rel_deopt_f);
                a64_b_lbl(c, s.resume_lbl);
                tb_bind_label(c, saved_w0_true);
                if (br_in_lp)
                    a64_t2_emit_loop_preload_and_guards(c, lp, rel_deopt_t);
                a64_b_lbl(c, s.branch_lbl);
                post_reload_lbl = -1;
            } else {
                if (s.is_false_br)
                    a64_cbz_lbl(c, 0, A64_X0, s.branch_lbl);
                else
                    a64_cbnz_lbl(c, 0, A64_X0, s.branch_lbl);
                a64_b_lbl(c, s.resume_lbl);
            }
            break;
        case A64_T2_COLD_POLY_GET:
            a64_mov_ri32(c, A64_X3, (int32_t)s.arg1);
            a64_mov_ri32(c, A64_X4, (int32_t)s.arg2);
            a64_call_stub_ptr(c, jrt, (uint8_t *)(uintptr_t)s.fn_ptr);
            a64_cbz_lbl(c, 0, A64_X0, s.resume_lbl);
            a64_b_lbl(c, s.branch_lbl);
            break;
        case A64_T2_COLD_POLY_PUT:
            a64_mov_ri32(c, A64_X3, (int32_t)s.arg1);
            a64_call_stub_ptr(c, jrt, (uint8_t *)(uintptr_t)s.fn_ptr);
            a64_cbz_lbl(c, 0, A64_X0, s.resume_lbl);
            a64_b_lbl(c, s.branch_lbl);
            break;
        }

        if (post_reload_lbl >= 0) {
            tb_bind_label(c, post_reload_lbl);
            uint8_t saved_cur_lp1 = cu->cur_lp1;
            cu->cur_lp1 = 0; /* var_buf is already authoritative! */
            int32_t rel_deopt = a64_t2_add_deopt(cu, s.resume_pc_off);
            cu->cur_lp1 = saved_cur_lp1;
            a64_t2_emit_loop_preload_and_guards(c, &cu->loops[s.active_lp1 - 1u], rel_deopt);
            a64_b_lbl(c, s.resume_lbl);
        }
    }

    /* 3. Exception Unwind Epilogue */
    tb_bind_label(c, cu->exit_exception_lbl);
    if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] >= 0)
        a64_bl_lbl(c, cu->thin_mat_lbl);
    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_mov_ri32(c, A64_X9, TJIT_EXIT_EXCEPTION);
    a64_str32(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_b_lbl(c, cu->exit_return_lbl);

    /* 4. Clean Return Drain Epilogue */
    tb_bind_label(c, cu->exit_return_clean_lbl);
    if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] >= 0)
        a64_bl_lbl(c, cu->thin_mat_lbl);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
    a64_cmp_rr(c, 1, A64_TJIT_SP, A64_X9);
    a64_b_cond_lbl(c, A64_CC_LS, cu->exit_return_lbl);
    a64_sub_rr(c, 1, A64_X2, A64_TJIT_SP, A64_X9);
    a64_lsr_ri(c, 1, A64_X2, A64_X2, 4);
    a64_str64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, A64_X9);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));

    tb_bind_label(c, cu->exit_return_lbl);
    if (cu->has_folded_entry) {
        const int32_t exit_stk_off = cu->has_inline_sites ? 464 : ((cu->loop_cnt > 0) ? 160 : 48);
        int32_t not_fold = tb_new_label(c);
        a64_add_ri(c, 1, A64_X12, A64_SP, cu->folded_cst_off);
        a64_cmp_rr(c, 1, A64_TJIT_ST, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, not_fold);
        a64_add_ri(c, 1, A64_X12, A64_SP, exit_stk_off);
        a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, not_fold);
        a64_mov_sp(c, A64_X12, A64_SP);
        a64_mvn_rr(c, 1, A64_X12, A64_X12);
        a64_ldr64(c, A64_X13, A64_TJIT_ST, 200);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_EQ, cu->folded_epilogue_lbl);
        tb_bind_label(c, not_fold);
    }
    if (cu->slim_std_frame)
        a64_emit_tjit_tier1_epilogue(c, cu->frame_bytes);
    else
        a64_emit_tjit_epilogue(c, cu->frame_bytes);

    /* 5. Secondary Loop-Backedge OSR Entry Trampoline (160B Tier-2 frame -> jumps to orig_hdr_lbl preheader!) */
    int32_t osr_tramp_lbl = -1;
    if (cu->has_loop_backedge && cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0) {
        osr_tramp_lbl = tb_new_label(c);
        tb_bind_label(c, osr_tramp_lbl);
        if (cu->slim_std_frame)
            a64_emit_tjit_tier1_prologue(c, 0u);
        else
            a64_emit_tjit_prologue(c, cu->has_inline_sites ? (A64_T2_INL_EXTRA_BYTES + 16u) : 16u);
        a64_mov_rr(c, 1, A64_TJIT_ST, A64_X0);
        a64_ldr64(c, A64_TJIT_CTX, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
        a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_ldr64(c, A64_TJIT_LOC, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
        a64_ldr64(c, A64_TJIT_ARG, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
        a64_ldr64(c, A64_TJIT_BC, A64_X9, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_br(c, A64_X9);
    }

    if (!tb_link(c) || c->oom)
        return 0;

    uint8_t *rx = tjit_arena_publish_buf_ex(jrt, c, 0);
    if (!rx)
        return 0;

    TJitCode *jc = cu->jc;
    jc->entry = rx;
    jc->tier = 2;
    jc->tier2_countdown = 0;
    jc->code_size = c->len;
    jc->bytecode_len = bc_len;
    jc->flags =
        (cu->has_loop_backedge ? TJIT_FLAG_HAS_LOOP : 0u) |
        (cu->has_fclosure ? TJIT_FLAG_HAS_FCLOSURE : 0u) |
        ((!cu->has_arg_mut && !(cu->elide.elide_rest_loc >= 0 && cu->elide.elide_rest_kind == 1))
             ? TJIT_FLAG_NO_PUT_ARG
             : 0u) |
        (cu->uses_this ? TJIT_FLAG_USES_THIS : 0u);
    if (cu->prev_jc && cu->jc->call_ic_cnt == 0 && cu->prev_jc->call_ic_cnt > 0) {
        jc->call_ic_base = cu->prev_jc->call_ic_base;
        jc->call_ic_cnt = cu->prev_jc->call_ic_cnt;
    }
    if (cu->prev_jc && cu->jc->ctor_ic_cnt == 0 && cu->prev_jc->ctor_ic_cnt > 0) {
        jc->ctor_ic_base = cu->prev_jc->ctor_ic_base;
        jc->ctor_ic_cnt = cu->prev_jc->ctor_ic_cnt;
    }
    jc->owner_bc = (void *)b;
    jc->folded_entry_off =
        (cu->has_folded_entry && cu->folded_entry_lbl >= 0 && c->labels[cu->folded_entry_lbl] > 0)
            ? (uint32_t)c->labels[cu->folded_entry_lbl]
            : 0u;
    jc->last_resume_pc_off = UINT32_MAX;
    jc->osr_entry_off = (osr_tramp_lbl >= 0 && c->labels[osr_tramp_lbl] >= 0)
                            ? (uint32_t)c->labels[osr_tramp_lbl]
                            : 0u;
    jc->dcs_lane_idx = 5;
    jc->pcs_lane_idx = 3;

    if (cu->obj_sites && cu->obj_plan_cnt <= 65535u) {
        jc->obj_sites = cu->obj_sites;
        jc->obj_site_cnt = (uint16_t)cu->obj_plan_cnt;
        cu->obj_sites = NULL;
        jc->next_code = jrt->code_list;
        if (jrt->code_list)
            jrt->code_list->prev_code = jc;
        jrt->code_list = jc;
    } else if (cu->obj_sites) {
        free(cu->obj_sites);
        cu->obj_sites = NULL;
    }

    if (jc->osr_entry_off > 0) {
        uint32_t osr_cnt = 0;
        for (uint32_t h = 0; h < bc_len; h++) {
            if ((cu->backedge_tgts[h >> 3] & (1u << (h & 7u))) && cu->pc_labels[h] >= 0 &&
                c->labels[cu->pc_labels[h]] >= 0)
                osr_cnt++;
        }
        if (osr_cnt > 0 && osr_cnt <= 65535u) {
            TJitResumeEntry *rtab = (TJitResumeEntry *)malloc(osr_cnt * sizeof(TJitResumeEntry));
            if (rtab) {
                uint32_t wi = 0;
                for (uint32_t h = 0; h < bc_len; h++) {
                    if ((cu->backedge_tgts[h >> 3] & (1u << (h & 7u))) && cu->pc_labels[h] >= 0 &&
                        c->labels[cu->pc_labels[h]] >= 0) {
                        /* Note: cu->pc_labels[h] is orig_hdr_lbl (the preheader!), so OSR runs preloads! */
                        rtab[wi].pc_off = h;
                        rtab[wi].code_off = (uint32_t)c->labels[cu->pc_labels[h]];
                        wi++;
                    }
                }
                jc->resume_cnt = (uint16_t)wi;
                jc->resume_tab = rtab;
            }
        }
    }

    if (cu->elide.elide_args_loc >= 0) {
        jc->flags |= TJIT_FLAG_ELIDED_ARGS;
        cu->jrt->has_elided_args_code = 1;
    }
    if (b->var_count <= 256 && b->stack_size <= 128 && b->arg_count <= 16 &&
        b->var_ref_count <= 32) {
        const int no_ref_locs = pre_nr;
        jc->flags |= TJIT_FLAG_FAST_CALL;
        if (no_ref_locs)
            jc->flags |= TJIT_FLAG_NO_REF_LOCALS;
        if (cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0 && !cu->has_js_call &&
            !cu->has_fclosure && !b->need_home_object && b->var_count <= 8 && b->arg_count <= 8 &&
            b->stack_size <= 20)
            jc->flags |= TJIT_FLAG_LEAF_SIMPLE | TJIT_FLAG_LEAF_PURE;
        if (!cu->has_fclosure || (!cu->has_define_class && b->var_ref_count <= 8)) {
            if (cu->has_fclosure)
                jc->flags |= TJIT_FLAG_LAZY_VREFS;
            if (b->stack_size <= 8 && b->var_count <= 4 && b->arg_count <= 8) {
                jc->flags |= TJIT_FLAG_TINY_CALL | TJIT_FLAG_COMPACT_CALL;
                jc->dcs_lane_idx =
                    (uint8_t)(no_ref_locs ? (cu->uses_this ? 7 : 6) : (cu->uses_this ? 1 : 0));
            } else if (b->stack_size <= 16 && b->var_count <= 16 && b->arg_count <= 8 &&
                       (uint32_t)b->arg_count + (uint32_t)b->var_count <= 16u) {
                jc->flags |= TJIT_FLAG_COMPACT_CALL;
                jc->dcs_lane_idx = 2;
            } else if (b->stack_size <= 32 && b->var_count <= 64 &&
                       (uint32_t)b->arg_count + (uint32_t)b->var_count <= 64u) {
                jc->dcs_lane_idx = 3;
            } else if (cu->has_fclosure) {
                jc->flags &= ~TJIT_FLAG_LAZY_VREFS;
            }
        } else if (b->var_ref_count <= 8 && b->stack_size <= 24 && b->var_count <= 64 &&
                   (uint32_t)b->arg_count + (uint32_t)b->var_count <= 64u) {
            jc->dcs_lane_idx = 4;
        }
        if (!cu->has_arg_mut && !cu->has_op_rest && cu->elide.elide_rest_loc < 0 &&
            !cu->has_mapped_args && cu->aliased_arg_mask == 0 && !cu->has_high_arg_alias) {
            jc->flags |= TJIT_FLAG_BORROW_ARGS;
            if (jc->dcs_lane_idx != 5 || jc->folded_entry_off > 0u || jc->folded_bkt > 0u)
                jc->flags |= TJIT_FLAG_BORROW_DCS;
        }
    }

    (void)tjit_a64_ensure_direct_call_stub(jrt);
    (void)tjit_a64_ensure_light_call_stub(jrt);
    tjit_sync_code_call_entries(jrt, jc);
    if (jrt->perf_map_fp) {
        char fn_buf[128], file_buf[128];
        fn_buf[0] = '\0';
        file_buf[0] = '\0';
        if (b->func_name != JS_ATOM_NULL)
            (void)JS_AtomGetStrRT(cu->rt, fn_buf, (int)sizeof(fn_buf), b->func_name);
        if (b->filename != JS_ATOM_NULL)
            (void)JS_AtomGetStrRT(cu->rt, file_buf, (int)sizeof(file_buf), b->filename);
        fprintf((FILE *)jrt->perf_map_fp, "%lx %x tjit_T2:%s@%s:%d:%d:bc%d\n",
                (unsigned long)(uintptr_t)rx, c->len, fn_buf[0] ? fn_buf : "<anonymous>",
                file_buf[0] ? file_buf : "<eval>", b->line_num, b->col_num, b->byte_code_len);
        fflush((FILE *)jrt->perf_map_fp);
    }
    jrt->compiled_funcs++;
    return 1;
}

static TJitCode *tjit_a64_compile_tier2(JSContext *ctx, JSFunctionBytecode *b,
                                        JSVarRef **live_var_refs, const TJitCode *prev_jc)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt || !jrt->enabled || b->func_kind != JS_FUNC_NORMAL)
        return NULL;
    if (!b->byte_code_buf || b->byte_code_len <= 0 || b->byte_code_len > 16384)
        return NULL;

    uint8_t *hstub = tjit_a64_ensure_helper_stub(jrt);
    if (!hstub)
        return NULL;
    uint8_t *lhstub = tjit_a64_ensure_leaf_helper_stub(jrt);

    uint32_t bc_len = (uint32_t)b->byte_code_len;
    A64T2Ctx cu;
    memset(&cu, 0, sizeof(cu));
    cu.ctx = ctx;
    cu.rt = rt;
    cu.jrt = jrt;
    cu.b = b;
    cu.live_var_refs = live_var_refs;
    cu.prev_jc = prev_jc;
    cu.bc = b->byte_code_buf;
    cu.bc_len = bc_len;
    cu.helper_stub = hstub;
    cu.leaf_helper_stub = lhstub;
    tb_init(&cu.code);

    cu.pc_labels = (int32_t *)malloc(bc_len * sizeof(int32_t));
    cu.boundaries = (uint8_t *)calloc((bc_len + 7u) / 8u + 1u, 1);
    cu.backedge_tgts = (uint8_t *)calloc((bc_len + 7u) / 8u + 1u, 1);
    cu.sp_h = (int16_t *)malloc(bc_len * sizeof(int16_t));
    cu.sound_kt = (uint8_t *)calloc((size_t)bc_len * 16u, 1);
    if (!cu.pc_labels || !cu.boundaries || !cu.backedge_tgts || !cu.sp_h || !cu.sound_kt) {
        a64_t2_cleanup(&cu, 1);
        return NULL;
    }
    for (uint32_t i = 0; i < bc_len; i++)
        cu.pc_labels[i] = -1;

    tjit_begin_compile_pic_deps(jrt, b);
    if (!a64_t2_analyze(&cu) || !a64_t2_emit_pass1(&cu) || !a64_t2_emit_pass2_and_publish(&cu)) {
        tjit_end_compile_pic_deps(jrt);
        a64_t2_cleanup(&cu, 1);
        return NULL;
    }

    TJitCode *jc = cu.jc;
    tjit_finalize_compile_pic_deps(jrt, jc);
    a64_t2_cleanup(&cu, 0);
    return jc;
}

static TJitCode *tjit_compile_function_tiered(JSContext *ctx, JSFunctionBytecode *b,
                                              JSVarRef **live_var_refs, int tier,
                                              const TJitCode *prev_jc)
{
    if (tier == 2)
        return tjit_a64_compile_tier2(ctx, b, live_var_refs, prev_jc);

    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt || !jrt->enabled)
        return NULL;
    if (!b->byte_code_buf || b->byte_code_len <= 0 || b->byte_code_len > 65536)
        return NULL;

    uint32_t bc_len = (uint32_t)b->byte_code_len;
    const uint8_t *bc = b->byte_code_buf;
    if (tier == 1 && !jrt->threshold_custom && bc_len > 16384u && b->func_kind == JS_FUNC_NORMAL &&
        b->tjit_hotness < 64u && !tjit_bc_has_backedge(bc, bc_len))
        return NULL;

    uint8_t *hstub = tjit_a64_ensure_helper_stub(jrt);
    if (!hstub)
        return NULL;
    uint8_t *lhstub = tjit_a64_ensure_leaf_helper_stub(jrt);

    A64CompileCtx cu;
    memset(&cu, 0, sizeof(cu));
    cu.ctx = ctx;
    cu.rt = rt;
    cu.jrt = jrt;
    cu.b = b;
    cu.bc = bc;
    cu.bc_len = bc_len;
    cu.is_coro = (b->func_kind != JS_FUNC_NORMAL);
    cu.tier = (tier >= 3) ? 2 : 1;
    cu.force_no_spec = (tier >= 3) ? 1 : 0;
    cu.helper_stub = hstub;
    cu.leaf_helper_stub = lhstub;
    tb_init(&cu.code);
    cu.pc_labels = (int32_t *)malloc(bc_len * sizeof(int32_t));
    cu.boundaries = (uint8_t *)calloc((bc_len + 7u) / 8u + 1u, 1);
    cu.backedge_tgts = (uint8_t *)calloc((bc_len + 7u) / 8u + 1u, 1);
    if (!cu.pc_labels || !cu.boundaries || !cu.backedge_tgts) {
        a64_cleanup_ctx(&cu, 1);
        return NULL;
    }
    for (uint32_t i = 0; i < bc_len; i++)
        cu.pc_labels[i] = -1;

    tjit_begin_compile_pic_deps(jrt, b);
    if (!a64_pass0_scan(&cu) || !a64_emit_pass1(&cu) || !a64_emit_pass2_and_publish(&cu)) {
        tjit_end_compile_pic_deps(jrt);
        a64_cleanup_ctx(&cu, 1);
        return NULL;
    }

    TJitCode *jc = cu.jc;
    tjit_finalize_compile_pic_deps(jrt, jc);
    a64_cleanup_ctx(&cu, 0);
    return jc;
}

static TJitCode *tjit_compile_function_ex(JSContext *ctx, JSFunctionBytecode *b,
                                          JSVarRef **live_var_refs)
{
    return tjit_compile_function_tiered(ctx, b, live_var_refs, 1, NULL);
}
