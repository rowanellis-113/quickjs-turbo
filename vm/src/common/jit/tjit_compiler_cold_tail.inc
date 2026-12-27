/* QuickJS-Turbo TJIT Submodule: Known-Shape/Array Helpers & Pass-2 Out-of-Line Cold Slow-Path Tail */
static void tc_emit_fast_arr_get(TJitBuf *c, int base1, uint32_t loc1, int32_t tail_sl,
                                 int32_t cont)
{
    {
        int32_t try_ta = tb_new_label(c), try_i32 = tb_new_label(c), try_u32 = tb_new_label(c),
                try_f64 = tb_new_label(c), try_f32 = tb_new_label(c), try_u8 = tb_new_label(c),
                u8_ok = tb_new_label(c), try_u16 = tb_new_label(c), try_i16 = tb_new_label(c),
                try_i8 = tb_new_label(c);
        size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
        uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
        x_cmp32_mi(c, base1, (int32_t)(loc1 * 16 + 8), JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, tail_sl);
        x_mov_rm(c, X_R8, base1, (int32_t)(loc1 * 16));
        x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
        x_cmp32_rr(c, X_RCX, X_R10);
        x_jcc(c, X_CC_AE, tail_sl);
        x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_NE, try_ta);
        x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
        x_jcc(c, X_CC_E, tail_sl);
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, cont);

        tb_bind(c, try_ta);
        x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
        x_jcc(c, X_CC_B, tail_sl);
        x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT64_ARRAY);
        x_jcc(c, X_CC_A, tail_sl);
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
        x_test64_rr(c, X_R10, X_R10);
        x_jcc(c, X_CC_E, tail_sl);
        x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
        x_jcc(c, X_CC_NE, tail_sl);

        x_cmp32_ri(c, X_R9, JS_CLASS_UINT8_ARRAY);
        x_jcc(c, X_CC_NE, try_i32);
        tb_bind(c, u8_ok);
        x_mov32_rr(c, X_RCX, X_RCX);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint8_ptr));
        x_movzx8_rm_idx(c, X_RAX, X_R9, X_RCX, 0, 0);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_jmp(c, cont);

        tb_bind(c, try_i32);
        x_cmp32_ri(c, X_R9, JS_CLASS_INT32_ARRAY);
        x_jcc(c, X_CC_NE, try_u32);
        x_mov32_rr(c, X_RCX, X_RCX);
        x_shl64_ri(c, X_RCX, 2);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int32_ptr));
        x_add64_rr(c, X_R9, X_RCX);
        x_mov32_rm(c, X_RAX, X_R9, 0);
        x_movsxd(c, X_RAX, X_RAX);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_jmp(c, cont);

        tb_bind(c, try_u32);
        {
            int32_t u32_hi = tb_new_label(c);
            x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
            x_jcc(c, X_CC_NE, try_f64);
            x_mov32_rr(c, X_RCX, X_RCX);
            x_shl64_ri(c, X_RCX, 2);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint32_ptr));
            x_add64_rr(c, X_R9, X_RCX);
            x_mov32_rm(c, X_RAX, X_R9, 0);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_S, u32_hi);
            x_xor32_rr(c, X_RDX, X_RDX);
            x_jmp(c, cont);
            tb_bind(c, u32_hi);
            x_cvtsi2sd64(c, 1, X_RAX);
            x_movq_rx(c, X_RAX, 1);
            x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
            x_jmp(c, cont);
        }

        tb_bind(c, try_f64);
        x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT64_ARRAY);
        x_jcc(c, X_CC_NE, try_f32);
        x_mov32_rr(c, X_RCX, X_RCX);
        x_shl64_ri(c, X_RCX, 3);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.double_ptr));
        x_add64_rr(c, X_R9, X_RCX);
        x_mov_rm(c, X_RAX, X_R9, 0);
        x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
        x_jmp(c, cont);

        tb_bind(c, try_f32);
        x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT32_ARRAY);
        x_jcc(c, X_CC_NE, try_u8);
        x_mov32_rr(c, X_RCX, X_RCX);
        x_shl64_ri(c, X_RCX, 2);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.ptr));
        x_add64_rr(c, X_R9, X_RCX);
        x_cvtss2sd_rm(c, 1, X_R9, 0);
        x_movq_rx(c, X_RAX, 1);
        x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
        x_jmp(c, cont);

        tb_bind(c, try_u8);
        x_cmp32_ri(c, X_R9, JS_CLASS_UINT8C_ARRAY);
        x_jcc(c, X_CC_E, u8_ok);

        tb_bind(c, try_u16);
        x_cmp32_ri(c, X_R9, JS_CLASS_UINT16_ARRAY);
        x_jcc(c, X_CC_NE, try_i16);
        x_mov32_rr(c, X_RCX, X_RCX);
        x_shl64_ri(c, X_RCX, 1);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.uint16_ptr));
        x_add64_rr(c, X_R9, X_RCX);
        x_movzx16_rm(c, X_RAX, X_R9, 0);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_jmp(c, cont);

        tb_bind(c, try_i16);
        x_cmp32_ri(c, X_R9, JS_CLASS_INT16_ARRAY);
        x_jcc(c, X_CC_NE, try_i8);
        x_mov32_rr(c, X_RCX, X_RCX);
        x_shl64_ri(c, X_RCX, 1);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int16_ptr));
        x_add64_rr(c, X_R9, X_RCX);
        x_movsx16_rm(c, X_RAX, X_R9, 0);
        x_movsxd(c, X_RAX, X_RAX);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_jmp(c, cont);

        tb_bind(c, try_i8);
        x_cmp32_ri(c, X_R9, JS_CLASS_INT8_ARRAY);
        x_jcc(c, X_CC_NE, tail_sl);
        x_mov32_rr(c, X_RCX, X_RCX);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int8_ptr));
        x_add64_rr(c, X_R9, X_RCX);
        x_movsx8_rm(c, X_RAX, X_R9, 0);
        x_movsxd(c, X_RAX, X_RAX);
        x_xor32_rr(c, X_RDX, X_RDX);
    }
}

static void tc_emit_known_gf_load(TJitCompiler *ptc, int obj_reg, int32_t obj_disp, int lrk,
                                  uint32_t slot, JSObject *holder, int is_f2)
{
    TJitBuf *c = &ptc->code;
    if (lrk == TJIT_LBBV_UNSET && !is_f2) {
        tc_vs_push_imm(ptc, 0, JS_TAG_UNDEFINED);
        return;
    }
    if (is_f2)
        tc_flush_tos(ptc);
    else
        tc_vs_prepare_push_rax(ptc);
    x_mov_rm(c, X_R8, obj_reg, obj_disp);
    if (lrk == TJIT_LBBV_UNSET) {
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
    } else if (lrk == TJIT_LBBV_PROTO) {
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)holder);
        x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, (int32_t)(slot * 16u));
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    } else {
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, (int32_t)(slot * 16u));
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    }
    if (is_f2) {
        x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_mov_mr(c, X_R13, 0, X_R8);
        x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
        x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
        x_add64_ri(c, X_R13, 32);
    } else {
        tc_vs_push_reg(ptc, TJIT_VS_VAL_REG);
    }
}

static void tc_emit_known_replace_store(TJitCompiler *ptc, uint8_t br, int32_t bd, uint32_t slot,
                                        int32_t cont, int32_t slow)
{
    TJitBuf *c = &ptc->code;
    int32_t pdisp = (int32_t)(slot * 16u);
    int32_t pf_st_ok = tb_new_label(c), pf_fb = tb_new_label(c);
    x_mov_rm(c, X_R8, br, bd);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_mov32_rm(c, X_RCX, X_R9, pdisp + 8);
    x_test32_rr(c, X_RCX, X_RCX);
    x_jcc(c, X_CC_NS, pf_st_ok);
    x_mov_rm(c, X_R10, X_R9, pdisp);
    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, pf_fb);
    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
    tb_bind(c, pf_st_ok);
    if (ptc->vs[1].kind == TJIT_VS_CONST_IMM) {
        x_mov_mi32(c, X_R9, pdisp, ptc->vs[1].imm);
        x_mov_mi32(c, X_R9, pdisp + 4, ptc->vs[1].imm < 0 ? -1 : 0);
        x_mov_mi32(c, X_R9, pdisp + 8, ptc->vs[1].tag);
    } else if (ptc->vs[1].kind == TJIT_VS_INT_RAX || ptc->vs[1].kind == TJIT_VS_BOOL_RAX) {
        x_mov32_mr(c, X_R9, pdisp, X_RAX);
        x_mov_mi32(c, X_R9, pdisp + 8,
                   ptc->vs[1].kind == TJIT_VS_BOOL_RAX ? JS_TAG_BOOL : JS_TAG_INT);
    } else if (ptc->vs[1].kind == TJIT_VS_F64_XMM0) {
        x_movsd_mr(c, X_R9, pdisp, 0);
        x_mov_mi32(c, X_R9, pdisp + 8, JS_TAG_FLOAT64);
    } else if (ptc->vs[1].kind == TJIT_VS_VAL_REG) {
        x_store_jsval(c, X_R9, pdisp, X_RAX, X_RDX);
    } else {
        x_load_jsval(c, X_RAX, X_RDX, ptc->vs[1].base_reg, ptc->vs[1].disp);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_store_jsval(c, X_R9, pdisp, X_RAX, X_RDX);
    }
    x_jmp(c, cont);
    tb_bind(c, pf_fb);
    tc_flush_tos(ptc);
    x_jmp(c, slow);
    tb_bind(c, cont);
}

static void tc_emit_cold_slow_tail(TJitCompiler *ptc, TJitBuf *c, TJitRuntime *jrt,
                                   JSFunctionBytecode *b, uint32_t bc_len, int is_coro,
                                   int32_t elide_rest_loc, uint32_t max_inl_slots, int has_catch_op,
                                   int32_t exit_return_clean_lbl, int32_t frame_rsp_sub,
                                   int has_folded_entry, int32_t folded_cst_off, int32_t folded_sub,
                                   int32_t folded_epilogue_lbl, int32_t thin_mat_lbl,
                                   int has_loop_backedge, int force_no_spec,
                                   const TJitDfgPlan *pdfg, const TJitInlineSitePlan *inl_plans,
                                   uint32_t *osr_hdr_pcs, int32_t *osr_hdr_lbls,
                                   uint32_t *p_osr_hdr_shim_cnt)
{
    /* Pass 2a: Out-of-Line Cold Property-Get Fallback Islands (keeps Pass-1 hot blocks fallthrough-contiguous!) */
    for (uint32_t gi = 0; gi < ptc->cold_gf_cnt; gi++) {
        struct TJitColdGf *cg = &ptc->cold_gfs[gi];
        int32_t orig_cg_cont = cg->cont;
        int32_t cg_rel_lbl = -1;
        int cg_lp_idx = -1;
        if (pdfg->valid && pdfg->loop_cnt > 0 && cg->cont >= 0) {
            for (uint32_t si_k = 0; si_k < ptc->stub_cnt; si_k++) {
                if (ptc->stubs[si_k].stub_lbl == cg->slow_gf) {
                    uint32_t cpc = ptc->stubs[si_k].pc_off;
                    for (uint8_t li_k = 0; li_k < pdfg->loop_cnt; li_k++) {
                        if (cpc >= pdfg->loops[li_k].hdr_pc && cpc < pdfg->loops[li_k].end_pc) {
                            cg_lp_idx = (int)li_k;
                            break;
                        }
                    }
                    break;
                }
            }
            if (cg_lp_idx >= 0) {
                cg_rel_lbl = tb_new_label(c);
                cg->cont = cg_rel_lbl;
            }
        }
        if (cg->kind == 1) {
            tb_bind(c, cg->fb_lbl);
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
            x_mov_rm(c, X_R9, X_R9, (int32_t)(cg->vidx * 8));
            x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, cg->slow_gf);
        } else if (cg->kind == 2) {
            tb_bind(c, cg->fb_lbl);
            if (cg->sp_x3)
                tc_emit_push_vslot_code(c, cg->sp_x3, 0, 0, 0, 0);
            tb_bind(c, cg->fb_spilled);
            if (cg->strict_this) {
                x_load_jsval(c, X_RAX, X_RDX, X_RBX, offsetof(TJitState, this_obj));
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, cg->slow_gf);
            } else {
                x_jmp(c, cg->slow_pt);
            }
            if (!cg->is_f2) {
                tb_bind(c, cg->slow_res);
                x_sub64_ri(c, X_R13, 16);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                if (cg->sp_x3) {
                    x_sub64_ri(c, X_R13, 16);
                    tc_emit_reload_xmm3_from_r13(c, cg->sp_x3);
                }
                x_jmp(c, cg->cont);
            }
        } else if (cg->kind == 3) {
            tb_bind(c, cg->fb_lbl);
            if (cg->sp_x3)
                tc_emit_push_vslot_code(c, cg->sp_x3, 0, 0, 0, 0);
            tb_bind(c, cg->fb_spilled);
            x_load_jsval(c, X_RAX, X_RDX, cg->base_reg, cg->disp);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, cg->slow_gf);
            if (!cg->is_f2) {
                tb_bind(c, cg->slow_res);
                x_sub64_ri(c, X_R13, 16);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                if (cg->sp_x3) {
                    x_sub64_ri(c, X_R13, 16);
                    tc_emit_reload_xmm3_from_r13(c, cg->sp_x3);
                }
                x_jmp(c, cg->cont);
            }
        } else if (cg->kind == 4) {
            tb_bind(c, cg->fb_lbl);
            if (cg->sp_x3)
                tc_emit_push_vslot_code(c, cg->sp_x3, 0, 0, 0, 0);
            tb_bind(c, cg->fb_spilled);
            if (cg->is_vreg) {
                x_mov_mr(c, X_R13, 0, X_R8);
                x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
                x_add64_ri(c, X_R13, 16);
            } else {
                tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cg->base_reg, cg->disp, 0, 0);
            }
            x_jmp(c, cg->slow_gf);

            if (cg->is_vreg) {
                tb_bind(c, cg->exc_vr);
                x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jmp(c, ptc->exit_exception_lbl);
            }

            tb_bind(c, cg->fb_push);
            if (cg->is_vreg) {
                if (cg->sp_x3) {
                    x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                    tc_emit_push_vslot_code(c, cg->sp_x3, 0, 0, 0, 0);
                    x_add64_ri(c, X_R13, 16);
                } else {
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                }
            } else {
                if (cg->sp_x3)
                    tc_emit_push_vslot_code(c, cg->sp_x3, 0, 0, 0, 0);
                tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cg->base_reg, cg->disp, 0, 0);
            }
            x_jmp(c, cg->slow_gf);

            tb_bind(c, cg->slow_res);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
            if (cg->sp_x3) {
                x_sub64_ri(c, X_R13, 16);
                tc_emit_reload_xmm3_from_r13(c, cg->sp_x3);
            }
            x_jmp(c, cg->cont);
        } else if (cg->kind == 5) {
            tb_bind(c, cg->fb_lbl);
            if (cg->vs0_kind)
                tc_emit_push_vslot_code(c, cg->vs0_kind, cg->vs0_breg, cg->vs0_disp, cg->vs0_imm,
                                        cg->vs0_tag);
            x_load_jsval(c, X_RAX, X_RDX, cg->base_reg, cg->disp);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            x_jmp(c, cg->slow_gf);
        } else if (cg->kind == 6) {
            tb_bind(c, cg->fb_lbl);
            if (cg->vs0_kind)
                tc_emit_push_vslot_code(c, cg->vs0_kind, cg->vs0_breg, cg->vs0_disp, cg->vs0_imm,
                                        cg->vs0_tag);
            if (cg->strict_this) {
                x_load_jsval(c, X_RAX, X_RDX, X_RBX, offsetof(TJitState, this_obj));
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
            }
            x_jmp(c, cg->slow_gf);
        }
        if (cg_rel_lbl >= 0 && cg_lp_idx >= 0) {
            const TJitDfgLoopXmm *dlp_c = &pdfg->loops[cg_lp_idx];
            tb_bind(c, cg_rel_lbl);
            for (uint8_t si = 0; si < dlp_c->nslots; si++) {
                int rb_c = dlp_c->slots[si].is_arg ? X_R15 : X_R14;
                int32_t rd_c = (int32_t)(dlp_c->slots[si].idx * 16u);
                if (dlp_c->slots[si].ktag == TJIT_KTAG_F64)
                    x_movsd_rm(c, dlp_c->slots[si].xmm, rb_c, rd_c);
                else {
                    x_mov32_rm(c, X_R11, rb_c, rd_c);
                    x_movd_xr(c, dlp_c->slots[si].xmm, X_R11);
                }
            }
            x_jmp(c, orig_cg_cont);
        }
    }

    /* Pass 2b: Cold Slow-Path Tail (off the hot L1i loop!) */
    for (uint32_t i = 0; i < ptc->stub_cnt; i++) {
        TJitSlowStub *s = &ptc->stubs[i];
        int32_t orig_resume_lbl = s->resume_lbl;
        int32_t reload_tramp_lbl = -1;
        if (s->xmm_rel_cnt > 0 && s->resume_lbl >= 0) {
            reload_tramp_lbl = tb_new_label(c);
            s->resume_lbl = reload_tramp_lbl;
        }
        tb_bind(c, s->stub_lbl);
        if (thin_mat_lbl >= 0)
            x_call_lbl(c, thin_mat_lbl);
        switch (s->kind) {
        case TJIT_SLOW_INTERRUPT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_interrupt);
            x_test32_rr(c, X_RAX, X_RAX);
#ifdef QJS_DEBUGGER
            {
                int32_t intr_not_ok = tb_new_label(c);
                x_jcc(c, X_CC_NE, intr_not_ok);
                x_jmp(c, s->resume_lbl);
                tb_bind(c, intr_not_ok);
                x_cmp32_ri(c, X_RAX, 2);
                x_jcc(c, X_CC_E, ptc->exit_return_lbl);
                x_jmp(c, ptc->exit_exception_lbl);
            }
#else
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
#endif
            break;
#ifdef QJS_DEBUGGER
        case TJIT_SLOW_DEBUG_NOP: {
            int32_t dnop_not_ok = tb_new_label(c);
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_debug_nop);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, dnop_not_ok);
            x_jmp(c, s->resume_lbl);
            tb_bind(c, dnop_not_ok);
            x_cmp32_ri(c, X_RAX, 2);
            x_jcc(c, X_CC_E, ptc->exit_return_lbl);
            x_jmp(c, ptc->exit_exception_lbl);
            break;
        }
#endif
        case TJIT_SLOW_FREE_LOC:
        case TJIT_SLOW_FREE_ARG:
        case TJIT_SLOW_FREE_TOP: {
            uint8_t *fv_stub = tjit_ensure_free_val_stub(jrt);
            if (fv_stub) {
                x_call_stub_r11(c, jrt, fv_stub);
            } else {
                x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
                x_mov_rr(c, X_RSI, X_RAX);
                x_mov32_rr(c, X_RDX, X_RDX);
                tc_emit_call_helper(c, (void *)tjit_slow_free_val);
            }
            x_jmp(c, s->resume_lbl);
            break;
        }
        case TJIT_SLOW_BINOP:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_binop);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_ADD:
        case TJIT_SLOW_SUB:
        case TJIT_SLOW_MUL: {
            int nkind = (s->kind == TJIT_SLOW_ADD) ? 0 : (s->kind == TJIT_SLOW_SUB ? 1 : 2);
            void *cfn =
                (s->kind == TJIT_SLOW_ADD)
                    ? (void *)tjit_slow_add
                    : (s->kind == TJIT_SLOW_SUB ? (void *)tjit_slow_sub : (void *)tjit_slow_mul);
            uint8_t *bi_st = tjit_ensure_bi_alu_stub(jrt, nkind);
            if (s->arg1 == 1) {
                uint8_t *nb_st = tjit_ensure_num_binop_stub(jrt, nkind);
                if (nb_st) {
                    int32_t c_fall = tb_new_label(c);
                    x_mov32_rm(c, X_RDX, X_R13, -24);
                    x_or32_rm(c, X_RDX, X_R13, -8);
                    x_jcc(c, X_CC_S, c_fall);
                    x_call_stub(c, jrt, nb_st);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_E, orig_resume_lbl);
                    tb_bind(c, c_fall);
                }
            }
            if (bi_st) {
                int32_t bi_oom = tb_new_label(c), bi_miss = tb_new_label(c);
                x_call_stub(c, jrt, bi_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_G, s->resume_lbl);
                x_jcc(c, X_CC_E, bi_miss);
                tb_bind(c, bi_oom);
                tc_emit_set_pc_sp(c, b, s->pc_off);
                if (!is_coro) {
                    int32_t sf_ok = tb_new_label(c);
                    x_cmp64_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
                    x_jcc(c, X_CC_NE, sf_ok);
                    x_mov_rr(c, X_RDI, X_RBX);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
                    x_call_c_reg(c, X_RAX);
                    tb_bind(c, sf_ok);
                }
                x_jmp(c, ptc->exit_exception_lbl);
                tb_bind(c, bi_miss);
            }
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, cfn);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        }
        case TJIT_SLOW_MOD: {
            uint8_t *bi_st = tjit_ensure_bi_alu_stub(jrt, 3);
            if (bi_st) {
                int32_t bi_miss = tb_new_label(c);
                x_call_stub(c, jrt, bi_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_G, s->resume_lbl);
                x_jcc(c, X_CC_E, bi_miss);
                tc_emit_set_pc_sp(c, b, s->pc_off);
                if (!is_coro) {
                    int32_t sf_ok = tb_new_label(c);
                    x_cmp64_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
                    x_jcc(c, X_CC_NE, sf_ok);
                    x_mov_rr(c, X_RDI, X_RBX);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
                    x_call_c_reg(c, X_RAX);
                    tb_bind(c, sf_ok);
                }
                x_jmp(c, ptc->exit_exception_lbl);
                tb_bind(c, bi_miss);
            }
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_mod);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        }
        case TJIT_SLOW_INLINE_TDZ:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_inline_tdz);
            x_jmp(c, ptc->exit_exception_lbl);
            break;
        case TJIT_SLOW_INLINE_GET_FIELD:
        case TJIT_SLOW_INLINE_GET_FIELD2:
        case TJIT_SLOW_INLINE_PUT_FIELD: {
            uint32_t s_idx = (s->arg1 >> 10) & 0x3fu;
            uint32_t w_idx = (s->arg1 >> 8) & 3u;
            uint32_t ip = s->arg1 & 0xffu;
            JSFunctionBytecode *icb = inl_plans[s_idx].ways[w_idx].cb;
            void *ih = (s->kind == TJIT_SLOW_INLINE_PUT_FIELD) ? (void *)tjit_slow_inline_put_field
                       : (s->kind == TJIT_SLOW_INLINE_GET_FIELD2)
                           ? (void *)tjit_slow_inline_get_field2
                           : (void *)tjit_slow_inline_get_field;
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)icb);
            x_mov_ri32(c, X_RDX, (int32_t)ip);
            x_mov_ri32(c, X_RCX, (int32_t)s->arg2);
            tc_emit_call_helper(c, ih);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        }
        case TJIT_SLOW_INLINE_CALL_M1: {
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_inline_call_m1);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        }
        case TJIT_SLOW_INC_DEC_LOC:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_inc_dec_loc);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_ADD_LOC:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_add_loc);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_TO_BOOL_BRANCH: {
            uint8_t *tb_st = tjit_ensure_to_bool_stub(jrt);
            int32_t tb_c_fall = tb_new_label(c);
            if (tb_st) {
                x_call_stub(c, jrt, tb_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_S, tb_c_fall);
                x_jcc(c, s->arg1 ? X_CC_E : X_CC_NE, s->branch_lbl);
                x_jmp(c, orig_resume_lbl);
            }
            tb_bind(c, tb_c_fall);
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_to_bool);
            if (s->xmm_rel_cnt > 0) {
                int32_t not_br_c = tb_new_label(c);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, s->arg1 ? X_CC_NE : X_CC_E, not_br_c);
                /* Reload XMM4..XMM15 on C slow-branch path too! */
                for (uint8_t ri = 0; ri < s->xmm_rel_cnt; ri++) {
                    const TJitSlowXmmReload *xr = &s->xmm_rel[ri];
                    if (xr->kind != 2) {
                        int rb = (xr->kind == 1) ? X_R15 : X_R14;
                        int32_t rd = (int32_t)xr->idx * 16;
                        if (xr->is_f64)
                            x_movsd_rm(c, xr->xmm, rb, rd);
                        else {
                            x_mov32_rm(c, X_R11, rb, rd);
                            x_movd_xr(c, xr->xmm, X_R11);
                        }
                    }
                }
                x_jmp(c, s->branch_lbl);
                tb_bind(c, not_br_c);
                x_jmp(c, s->resume_lbl);
            } else {
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, s->arg1 ? X_CC_E : X_CC_NE, s->branch_lbl);
                x_jmp(c, s->resume_lbl);
            }
            break;
        }
        case TJIT_SLOW_CMP_BRANCH:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_binop);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            /* Result is a JS_TAG_BOOL on sp[-1] */
            x_sub64_ri(c, X_R13, 16);
            x_mov32_rm(c, X_RAX, X_R13, 0);
            if (s->xmm_rel_cnt > 0) {
                int32_t not_br_cb = tb_new_label(c);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, s->arg2 ? X_CC_NE : X_CC_E, not_br_cb);
                for (uint8_t ri = 0; ri < s->xmm_rel_cnt; ri++) {
                    const TJitSlowXmmReload *xr = &s->xmm_rel[ri];
                    if (xr->kind == 2) {
                        x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, var_refs));
                        x_mov_rm(c, X_R11, X_R11, (int32_t)xr->idx * 8);
                        x_mov_rm(c, X_R11, X_R11, offsetof(JSVarRef, pvalue));
                        if (xr->is_f64) {
                            int32_t rf = tb_new_label(c), rd2 = tb_new_label(c);
                            x_cmp32_mi(c, X_R11, 8, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_E, rf);
                            x_cvtsi2sd_rm(c, xr->xmm, X_R11, 0);
                            x_jmp(c, rd2);
                            tb_bind(c, rf);
                            x_movsd_rm(c, xr->xmm, X_R11, 0);
                            tb_bind(c, rd2);
                        } else {
                            x_mov32_rm(c, X_R11, X_R11, 0);
                            x_movd_xr(c, xr->xmm, X_R11);
                        }
                    } else {
                        int rb = (xr->kind == 1) ? X_R15 : X_R14;
                        int32_t rd = (int32_t)xr->idx * 16;
                        if (xr->is_f64)
                            x_movsd_rm(c, xr->xmm, rb, rd);
                        else {
                            x_mov32_rm(c, X_R11, rb, rd);
                            x_movd_xr(c, xr->xmm, X_R11);
                        }
                    }
                }
                x_jmp(c, s->branch_lbl);
                tb_bind(c, not_br_cb);
                x_jmp(c, s->resume_lbl);
            } else {
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, s->arg2 ? X_CC_E : X_CC_NE, s->branch_lbl);
                x_jmp(c, s->resume_lbl);
            }
            break;
        case TJIT_SLOW_GET_FIELD:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_get_field);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_PUT_FIELD:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_put_field);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_GET_EL:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_get_array_el);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_PUT_EL: {
            uint8_t *pe_st = jrt ? tjit_ensure_put_el_tail_stub(jrt) : NULL;
            if (pe_st) {
                int32_t pe_c_fall = tb_new_label(c);
                x_cmp32_mi(c, X_R13, -40, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, pe_c_fall);
                x_mov_rm(c, X_R8, X_R13, -48);
                x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, pe_c_fall);
                x_mov32_rm(c, X_RCX, X_R13, -32);
                x_call_stub(c, jrt, pe_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, s->resume_lbl);
                tb_bind(c, pe_c_fall);
            }
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_put_array_el);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        }
        case TJIT_SLOW_GET_LENGTH:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_get_length);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_CALL:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_call);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_REGEXP:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_regexp);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_OBJECT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_object);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_OBJLIT_ALLOC:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)s->ptr_arg);
            tc_emit_call_helper(c, (void *)tjit_fast_objlit_alloc);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_DEFINE_FIELD:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_define_field);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_ARRAY_FROM:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_array_from);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_GET_VAR:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)s->ptr_arg);
            tc_emit_call_helper(c, (void *)tjit_slow_get_var);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_PUT_VAR:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)s->ptr_arg);
            tc_emit_call_helper(c, (void *)tjit_slow_put_var);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_GET_VAR_REF:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_get_var_ref);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_PUT_VAR_REF:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_put_var_ref);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_LNOT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_lnot);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_CALL_TAIL:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_call_tail);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
            x_jmp(c, ptc->exit_return_lbl);
            break;
        case TJIT_SLOW_CALL_CTOR:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)s->ptr_arg);
            tc_emit_call_helper(c, (void *)tjit_slow_call_ctor);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_GET_EL2:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_get_array_el2);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_POST_INC_DEC:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_post_inc_dec);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_PLUS:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_plus);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_TYPEOF:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_typeof);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_INSTANCEOF:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)s->ptr_arg);
            tc_emit_call_helper(c, (void *)tjit_slow_instanceof);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_IN:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_in);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_LOC_CHECK:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_loc_check);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_SPECIAL_OBJECT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_special_object);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_TO_PROPKEY2:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_to_propkey2);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_PUSH_ATOM_VALUE:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_push_atom_value);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_FCLOSURE:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_fclosure);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_SET_NAME:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_set_name);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_PUSH_THIS:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_push_this);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_TYPEOF_IS:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_typeof_is);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_THROW:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_throw);
            x_jmp(c, ptc->exit_exception_lbl);
            break;
        case TJIT_SLOW_VAR_REF_TDZ:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_var_ref_tdz);
            x_jmp(c, ptc->exit_exception_lbl);
            break;
        case TJIT_SLOW_TO_OBJECT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_to_object);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_TO_PROPKEY:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_to_propkey);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_CHECK_CTOR:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_check_ctor);
            x_jmp(c, ptc->exit_exception_lbl);
            break;
        case TJIT_SLOW_INIT_CTOR:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_init_ctor);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_REST:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_rest);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_GET_SUPER:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_get_super);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_GET_SUPER_VALUE:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_get_super_value);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_CHECK_CTOR_RET:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_check_ctor_ret);
            x_jmp(c, ptc->exit_exception_lbl);
            break;
        case TJIT_SLOW_APPEND:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_append);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_APPLY:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_apply);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_APPLY_ELIDED_REST:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_apply_elided_rest);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_ELIDED_ARGS_GET:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_elided_args_get);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_FOR_OF_START:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_for_of_start);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_FOR_AWAIT_OF_START:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_for_await_of_start);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_ITERATOR_NEXT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_iterator_next);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_ITERATOR_GET_VALUE_DONE:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_iterator_get_value_done);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_ITERATOR_CALL:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_iterator_call);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_FOR_OF_NEXT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_for_of_next);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_ITERATOR_CLOSE:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_iterator_close);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_NIP_CATCH:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_nip_catch);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_DEFINE_ARRAY_EL:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_define_array_el);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_CHECK_OBJECT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_check_object);
            x_jmp(c, ptc->exit_exception_lbl);
            break;
        case TJIT_SLOW_COPY_DATA_PROPS:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_copy_data_props);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_DEFINE_METHOD:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_define_method);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_DEFINE_CLASS:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_define_class);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_CLOSE_LOC:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_close_loc);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_FOR_IN_START:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_for_in_start);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_FOR_IN_NEXT:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_for_in_next);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_DELETE:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_delete);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_THROW_ERROR:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            tc_emit_call_helper(c, (void *)tjit_slow_throw_error);
            x_jmp(c, ptc->exit_exception_lbl);
            break;
        case TJIT_SLOW_PRIVATE_OP:
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            x_mov_ri32(c, X_RDX, (int32_t)s->arg2);
            tc_emit_call_helper(c, (void *)tjit_slow_private_op);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        case TJIT_SLOW_P2B_TAIL:
        case TJIT_SLOW_P2C_TAIL: {
            int is_2c = (s->kind == TJIT_SLOW_P2C_TAIL);
            uint32_t l1 = s->arg1 & 0xffffu;
            int b1 = (s->arg1 & 0x10000u) ? X_R15 : X_R14;
            uint32_t l2 = s->arg2 & 0xffffu;
            int b2 = (s->arg2 & 0x10000u) ? X_R15 : X_R14;
            int is_sub = (s->arg2 & 0x20000u) != 0;
            uint32_t sv_mode = (s->arg2 >> 18) & 3u;
            uint8_t sv_kind = (sv_mode == 3u)   ? TJIT_VS_VAL_XMM3
                              : (sv_mode == 2u) ? TJIT_VS_F64_XMM3
                              : (sv_mode == 1u) ? TJIT_VS_INT_XMM3
                                                : 0;
            int32_t kimm = s->extra_imm;
            uint8_t *ta_get = jrt ? tjit_ensure_ta_get_stub(jrt) : NULL;
            uint8_t *str_st = (!is_2c && jrt) ? tjit_ensure_str_idx_stub(jrt) : NULL;
            uint8_t *sk_st = (!is_2c && jrt) ? tjit_ensure_str_key_stub(jrt) : NULL;
            int32_t c_fb = tb_new_label(c), c_str = str_st ? tb_new_label(c) : c_fb;
            int32_t c_not_int = (!is_2c && sk_st) ? tb_new_label(c) : c_fb;

            x_cmp32_mi(c, b2, (int32_t)(l2 * 16 + 8), JS_TAG_INT);
            x_jcc(c, X_CC_NE, c_not_int);
            x_mov32_rm(c, X_RCX, b2, (int32_t)(l2 * 16));
            if (is_2c) {
                if (is_sub)
                    x_sub32_ri(c, X_RCX, kimm);
                else
                    x_add32_ri(c, X_RCX, kimm);
                x_jcc(c, X_CC_O, c_fb);
            }
            x_cmp32_mi(c, b1, (int32_t)(l1 * 16 + 8), JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, c_str);
            int32_t c_try_dict = tb_new_label(c);
            x_mov_rm(c, X_R8, b1, (int32_t)(l1 * 16));
            x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
            x_cmp32_rr(c, X_RCX, X_R10);
            x_jcc(c, X_CC_AE, c_try_dict);
            if (ta_get) {
                x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)ta_get);
                x_call_reg(c, X_RAX);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NS, orig_resume_lbl); /* pure ASM ta_get preserves XMM3..XMM15! */
            }
            {
                int32_t c_dp_go = tb_new_label(c);
                size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
                uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
                tb_bind(c, c_try_dict);
                x_test32_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_S, c_fb);
                x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
                x_jcc(c, X_CC_NE, c_fb);
                x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
                x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
                x_jcc(c, X_CC_E, c_dp_go);
                x_cmp32_ri(c, X_R9, JS_CLASS_OBJECT);
                x_jcc(c, X_CC_NE, c_fb);
                tb_bind(c, c_dp_go);
                tc_emit_x64_dict_int_slot_probe(c, 0, c_fb);
                x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_jmp(c, orig_resume_lbl);
            }
            if (str_st) {
                int32_t p_rope = tb_new_label(c), p_call_st = tb_new_label(c);
                tb_bind(c, c_str);
                x_cmp32_mi(c, b1, (int32_t)(l1 * 16 + 8), JS_TAG_STRING);
                x_jcc(c, X_CC_NE, p_rope);
                x_mov_rm(c, X_R8, b1, (int32_t)(l1 * 16));
                x_jmp(c, p_call_st);
                tb_bind(c, p_rope);
                x_cmp32_mi(c, b1, (int32_t)(l1 * 16 + 8), JS_TAG_STRING_ROPE);
                x_jcc(c, X_CC_NE, c_fb);
                x_mov_rm(c, X_R9, b1, (int32_t)(l1 * 16));
                x_cmp32_mi(c, X_R9, (int32_t)(offsetof(JSStringRope, right) + 8), JS_TAG_STRING);
                x_jcc(c, X_CC_NE, c_fb);
                x_mov_rm(c, X_R10, X_R9, (int32_t)offsetof(JSStringRope, right));
                x_mov32_rm(c, X_RAX, X_R10, 0);
                x_and32_ri(c, X_RAX, 0x7fffffff);
                x_jcc(c, X_CC_NE, c_fb);
                x_cmp32_mi(c, X_R9, (int32_t)(offsetof(JSStringRope, left) + 8), JS_TAG_STRING);
                x_jcc(c, X_CC_NE, c_fb);
                x_mov_rm(c, X_R8, X_R9, (int32_t)offsetof(JSStringRope, left));
                tb_bind(c, p_call_st);
                x_mov32_rm(c, X_RCX, b2, (int32_t)(l2 * 16));
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)str_st);
                x_call_reg(c, X_RAX);
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(
                    c, X_CC_NE,
                    orig_resume_lbl); /* pure ASM str_st returns RAX:RDX and preserves XMM3..XMM15! */
            }
            int32_t c_pushed_miss = tb_new_label(c), c_pop_ret = tb_new_label(c);
            if (!is_2c && sk_st) {
                /* AD4b: Zero-RC direct register istr_cache hit + pure-ASM str_key_get_stub for fused local_obj[local_key]! */
                int32_t c_sk_call = tb_new_label(c), c_ic_unset = tb_new_label(c);
                TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
                JSString ds_m, ds_v;
                memset(&ds_m, 0, sizeof(ds_m));
                ds_m.atom_type = 3;
                memset(&ds_v, 0, sizeof(ds_v));
                ds_v.atom_type = JS_ATOM_TYPE_STRING;
                uint32_t atm = 0, atv = 0;
                memcpy(&atm, (const uint8_t *)&ds_m + 4, 4);
                memcpy(&atv, (const uint8_t *)&ds_v + 4, 4);
                size_t exo_o = tjit_bf_layout()->obj_exotic_off;
                uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
                const int32_t ht_p1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;

                tb_bind(c, c_not_int);
                x_cmp32_mi(c, b1, (int32_t)(l1 * 16 + 8), JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, c_fb);
                x_mov32_rm(c, X_RDX, b2, (int32_t)(l2 * 16 + 8));
                x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
                if (icache) {
                    int32_t chk_sym_sbi = tb_new_label(c);
                    int32_t c_ic_try_sym = tb_new_label(c), c_ic_key_ok = tb_new_label(c);
                    x_jcc(c, X_CC_NE, c_ic_try_sym);
                    x_mov_rm(c, X_RSI, b2, (int32_t)(l2 * 16));
                    x_mov32_rm(c, X_RAX, X_RSI, 4);
                    x_and32_ri(c, X_RAX, (int32_t)atm);
                    x_cmp32_ri(c, X_RAX, (int32_t)atv);
                    x_jcc(c, X_CC_NE, c_sk_call);
                    x_jmp(c, c_ic_key_ok);
                    tb_bind(c, c_ic_try_sym);
                    x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
                    x_jcc(c, X_CC_NE, chk_sym_sbi);
                    x_mov_rm(c, X_RSI, b2, (int32_t)(l2 * 16));
                    tb_bind(c, c_ic_key_ok);
                    x_mov_rm(c, X_R8, b1, (int32_t)(l1 * 16));
                    x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
                    x_jcc(c, X_CC_NE, c_sk_call);
                    int32_t c_ic_have_ksh = tb_new_label(c);
                    const int32_t c_oproto_off =
                        (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                    x_mov_rr(c, X_R11, X_R10);
                    x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
                    x_jcc(c, X_CC_NE, c_ic_have_ksh);
                    x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, class_proto));
                    x_test64_rr(c, X_RCX, X_RCX);
                    x_jcc(c, X_CC_E, c_ic_have_ksh);
                    x_cmp32_mi(c, X_RCX, c_oproto_off + 8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, c_ic_have_ksh);
                    x_mov_rm(c, X_RCX, X_RCX, c_oproto_off);
                    x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RCX);
                    x_jcc(c, X_CC_NE, c_ic_have_ksh);
                    x_mov_rr(c, X_R11, X_RCX);
                    x_or64_ri(c, X_R11, 1);
                    tb_bind(c, c_ic_have_ksh);
                    x_mov_rr(c, X_RCX, X_R11);
                    x_shr64_ri(c, X_RCX, 5);
                    x_mov_rr(c, X_RDX, X_RSI);
                    x_shr64_ri(c, X_RDX, 4);
                    x_xor32_rr(c, X_RCX, X_RDX);
                    x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
                    x_shl64_ri(c, X_RCX, 5);
                    x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
                    x_add64_rr(c, X_RDI, X_RCX);
                    x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R11);
                    x_jcc(c, X_CC_NE, c_sk_call);
                    x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
                    x_jcc(c, X_CC_NE, c_sk_call);
                    x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitIStrPropEntry, atom));
                    if (jrt->owner_rt)
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->owner_rt);
                    else
                        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
                    x_cmp32_rm(c, X_R9, X_RAX, offsetof(JSRuntime, atom_size));
                    x_jcc(c, X_CC_AE, c_sk_call);
                    x_mov_rm(c, X_RCX, X_RAX, offsetof(JSRuntime, atom_array));
                    x_mov_rm_idx(c, X_RCX, X_RCX, X_R9, 3, 0);
                    x_cmp64_rr(c, X_RCX, X_RSI);
                    x_jcc(c, X_CC_NE, c_sk_call);
                    x_mov32_rm(c, X_RDX, X_RDI, offsetof(TJitIStrPropEntry, slot));
                    x_cmp32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_count));
                    x_jcc(c, X_CC_AE, c_ic_unset);
                    x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
                    x_cmp32_rm(c, X_RCX, X_RDI, offsetof(TJitIStrPropEntry, hash_mask));
                    x_jcc(c, X_CC_NE, c_sk_call);
                    x_add64_rr(c, X_RCX, X_RDX);
                    x_add64_rr(c, X_RCX, X_RDX);
                    x_add64_ri(c, X_RCX, ht_p1);
                    x_shl64_ri(c, X_RCX, 2);
                    x_add64_rr(c, X_RCX, X_R10);
                    x_cmp32_rm(c, X_R9, X_RCX, 4);
                    x_jcc(c, X_CC_NE, c_sk_call);
                    x_test32_mi(c, X_RCX, 0, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
                    x_jcc(c, X_CC_NE, c_fb);
                    x_shl64_ri(c, X_RDX, 4);
                    x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
                    x_add64_rr(c, X_RCX, X_RDX);
                    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
                    x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                    x_jcc(c, X_CC_E, c_fb);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_jmp(
                        c,
                        orig_resume_lbl); /* 0 stack ops, 0 obj/key RC churn, XMM3..XMM15 untouched! */

                    tb_bind(c, c_ic_unset);
                    x_cmp32_ri(c, X_RDX, (int32_t)TJIT_ISTR_SLOT_UNSET);
                    x_jcc(c, X_CC_NE, c_sk_call);
                    x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_mega_epoch));
                    x_test64_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_E, c_sk_call);
                    x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, mega_epoch), X_RAX);
                    x_jcc(c, X_CC_NE, c_sk_call);
                    x_xor32_rr(c, X_RAX, X_RAX);
                    x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
                    x_jmp(c, orig_resume_lbl);

                    tb_bind(c, chk_sym_sbi);
                } else {
                    x_jcc(c, X_CC_E, c_sk_call);
                }
                x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
                x_jcc(c, X_CC_E, c_sk_call);
                x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
                x_jcc(c, X_CC_NE, c_fb);

                tb_bind(c, c_sk_call);
                if (sv_kind)
                    tc_emit_push_vslot_code(c, sv_kind, 0, 0, 0, 0);
                x_load_jsval(c, X_RAX, X_RDX, b1, (int32_t)(l1 * 16));
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_load_jsval(c, X_RAX, X_RDX, b2, (int32_t)(l2 * 16));
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 32);
                x_call_stub(c, jrt, sk_st);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, c_pop_ret);
                tc_emit_set_pc_sp(c, b, s->pc_off);
                x_jmp(c, c_pushed_miss);
            }

            tb_bind(c, c_fb);
            if (sv_kind) {
                /* Spill full 128-bit XMM3 (including VAL_XMM3 refcounted object!) onto [R13] so GC & tjit_Leave see it! */
                tc_emit_push_vslot_code(c, sv_kind, 0, 0, 0, 0);
            }
            x_load_jsval(c, X_RAX, X_RDX, b1, (int32_t)(l1 * 16));
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_load_jsval(c, X_RAX, X_RDX, b2, (int32_t)(l2 * 16));
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
            if (is_2c) {
                x_mov_mi32(c, X_R13, 32, kimm);
                x_mov_mi32(c, X_R13, 40, JS_TAG_INT);
                x_add64_ri(c, X_R13, 48);
                tc_emit_set_pc_sp(c, b, s->pc_off);
                x_mov_ri32(c, X_RSI, is_sub ? OP_sub : OP_add);
                tc_emit_call_helper(c, (void *)tjit_slow_binop);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
                tc_emit_set_pc_sp(c, b, s->pc_off + 1);
            } else {
                x_add64_ri(c, X_R13, 32);
                tc_emit_set_pc_sp(c, b, s->pc_off);
            }
            tb_bind(c, c_pushed_miss);
            tc_emit_call_helper(c, (void *)tjit_slow_get_array_el);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            tb_bind(c, c_pop_ret);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
            if (sv_kind) {
                x_sub64_ri(c, X_R13, 16);
                tc_emit_reload_xmm3_from_r13(c, sv_kind);
            }
            x_mov_rr(c, X_RAX, X_RCX);
            x_mov32_rr(c, X_RDX, X_R8);
            x_jmp(c, s->resume_lbl);
            break;
        }
        case TJIT_SLOW_ADD_LOC_F64: {
            int32_t disp = (int32_t)(s->arg1 * 16);
            int32_t c_slow = tb_new_label(c);
            int32_t a_f = tb_new_label(c), a_d = tb_new_label(c);
            int32_t b_f = tb_new_label(c), b_d = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R14, disp + 8);
            x_mov32_rm(c, X_R8, X_R13, -8);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, a_f);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, c_slow);
            x_cvtsi2sd_rm(c, 1, X_R14, disp);
            x_jmp(c, a_d);
            tb_bind(c, a_f);
            x_movsd_rm(c, 1, X_R14, disp);
            tb_bind(c, a_d);

            x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, b_f);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_NE, c_slow);
            x_cvtsi2sd_rm(c, 2, X_R13, -16);
            x_jmp(c, b_d);
            tb_bind(c, b_f);
            x_movsd_rm(c, 2, X_R13, -16);
            tb_bind(c, b_d);

            x_addsd(c, 1, 2);
            x_movsd_mr(c, X_R14, disp, 1);
            x_mov_mi32(c, X_R14, disp + 8, JS_TAG_FLOAT64);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, orig_resume_lbl); /* pure SSE2 path did NOT call C! */

            tb_bind(c, c_slow);
            tc_emit_set_pc_sp(c, b, s->pc_off);
            x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
            tc_emit_call_helper(c, (void *)tjit_slow_add_loc);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            x_jmp(c, s->resume_lbl);
            break;
        }
        case TJIT_SLOW_SPEC_DEOPT: {
            uint32_t subk = s->arg2 & 7u;
            uint32_t is_f2_d = (s->arg2 >> 3) & 1u;
            uint32_t res_pc = s->arg2 >> 4;
            if (subk == 1u) {
                tc_emit_set_pc_sp(c, b, s->pc_off);
                x_mov_ri32(c, X_RSI, (int32_t)(s->arg1 & 0xffffu));
                x_mov_ri32(c, X_RDX, (int32_t)(s->arg1 >> 16));
                tc_emit_call_helper(c, (void *)tjit_slow_inc_dec_loc);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            } else if (subk == 2u) {
                tc_emit_set_pc_sp(c, b, s->pc_off);
                x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
                tc_emit_call_helper(c, (void *)tjit_slow_add_loc);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            } else if (subk == 3u) {
                tc_emit_set_pc_sp(c, b, s->pc_off);
                tc_emit_call_helper(
                    c, s->arg1 == 2u ? (void *)tjit_slow_mul
                                     : (s->arg1 ? (void *)tjit_slow_sub : (void *)tjit_slow_add));
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            } else if (subk == 4u) {
                tc_emit_set_pc_sp(c, b, s->pc_off);
                x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
                x_mov_ri32(c, X_RDX, (int32_t)is_f2_d);
                tc_emit_call_helper(c, (void *)tjit_slow_get_field);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            } else if (subk == 5u) {
                tc_emit_set_pc_sp(c, b, s->pc_off - 1u);
                tc_emit_call_helper(c, (void *)tjit_slow_push_this);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
                tc_emit_set_pc_sp(c, b, s->pc_off);
                x_mov_ri32(c, X_RSI, (int32_t)s->arg1);
                x_mov_ri32(c, X_RDX, (int32_t)is_f2_d);
                tc_emit_call_helper(c, (void *)tjit_slow_get_field);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, ptc->exit_exception_lbl);
            }
            tc_emit_set_pc_sp(c, b, res_pc);
            x_mov_ri32(c, X_RSI, (int32_t)res_pc);
            tc_emit_call_helper(c, (void *)tjit_spec_deopt_continue);
            x_jmp(c, ptc->exit_return_lbl);
            break;
        }
        }
        if (reload_tramp_lbl >= 0) {
            tb_bind(c, reload_tramp_lbl);
            for (uint8_t ri = 0; ri < s->xmm_rel_cnt; ri++) {
                const TJitSlowXmmReload *xr = &s->xmm_rel[ri];
                if (xr->kind == 2) {
                    x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, var_refs));
                    x_mov_rm(c, X_R11, X_R11, (int32_t)xr->idx * 8);
                    x_mov_rm(c, X_R11, X_R11, offsetof(JSVarRef, pvalue));
                    if (xr->is_f64) {
                        int32_t rf = tb_new_label(c), rd2 = tb_new_label(c);
                        x_cmp32_mi(c, X_R11, 8, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, rf);
                        x_cvtsi2sd_rm(c, xr->xmm, X_R11, 0);
                        x_jmp(c, rd2);
                        tb_bind(c, rf);
                        x_movsd_rm(c, xr->xmm, X_R11, 0);
                        tb_bind(c, rd2);
                    } else {
                        x_mov32_rm(c, X_R11, X_R11, 0);
                        x_movd_xr(c, xr->xmm, X_R11);
                    }
                } else {
                    int rb = (xr->kind == 1) ? X_R15 : X_R14;
                    int32_t rd = (int32_t)xr->idx * 16;
                    if (xr->is_f64) {
                        int32_t rf = tb_new_label(c), rd2 = tb_new_label(c);
                        x_cmp32_mi(c, rb, rd + 8, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, rf);
                        x_cvtsi2sd_rm(c, xr->xmm, rb, rd);
                        x_jmp(c, rd2);
                        tb_bind(c, rf);
                        x_movsd_rm(c, xr->xmm, rb, rd);
                        tb_bind(c, rd2);
                    } else {
                        x_mov32_rm(c, X_R11, rb, rd);
                        x_movd_xr(c, xr->xmm, X_R11);
                    }
                }
            }
            x_jmp(c, orig_resume_lbl);
        }
    }

#undef tc_emit_call_helper
#define tc_emit_call_helper(c, fn_ptr) tc_emit_call_helper_ex((c), (fn_ptr), 0)
    /* Unified exception & return epilogues */
    tb_bind(c, ptc->exit_exception_lbl);
    if (thin_mat_lbl >= 0)
        x_call_lbl(c, thin_mat_lbl);
    x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
    if (max_inl_slots > 0) {
        int32_t no_active_inl = tb_new_label(c);
        x_mov_rm(c, X_R14, X_RBX, offsetof(TJitState, var_buf));
        x_mov_rm(c, X_R15, X_RBX, offsetof(TJitState, arg_buf));
        x_mov32_rm(c, X_RDX, X_RBP, -64);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_E, no_active_inl);
        x_mov_mi32(c, X_RBP, -64, 0);
        x_mov_rr(c, X_RDI, X_R12);
        x_lea(c, X_RSI, X_RBP, -256);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_free_inline_scratch);
        x_call_c_reg(c, X_RAX);
        tb_bind(c, no_active_inl);
    }
    if (has_catch_op) {
        int32_t uncaught_lbl = tb_new_label(c);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_unwind_to_catch);
        x_call_c_reg(c, X_RAX);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, uncaught_lbl);
        x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, sp));
        x_mov_rm(c, X_R14, X_RBX, offsetof(TJitState, var_buf));
        x_mov_rm(c, X_R15, X_RBX, offsetof(TJitState, arg_buf));
        x_jmp_reg(c, X_RAX);
        tb_bind(c, uncaught_lbl);
    }
    x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_EXCEPTION);
    x_jmp(c, ptc->exit_return_lbl);

    /* Drain any residual operand stack slots [stack_buf .. R13) (e.g. QuickJS fused OP_drop + OP_return_undef) */
    tb_bind(c, exit_return_clean_lbl);
    if (thin_mat_lbl >= 0)
        x_call_lbl(c, thin_mat_lbl);
    x_mov_rm(c, X_RCX, X_RBX, offsetof(TJitState, stack_buf));
    x_cmp64_rr(c, X_R13, X_RCX);
    x_jcc(c, X_CC_BE, ptc->exit_return_lbl);
    {
        int32_t dr_loop = tb_new_label(c), dr_next = tb_new_label(c), dr_c = tb_new_label(c);
        tb_bind(c, dr_loop);
        x_sub64_ri(c, X_R13, 16);
        x_mov32_rm(c, X_RDX, X_R13, 8);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NS, dr_next);
        x_mov_rm(c, X_RAX, X_R13, 0);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, dr_c);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        tb_bind(c, dr_next);
        x_cmp64_rr(c, X_R13, X_RCX);
        x_jcc(c, X_CC_A, dr_loop);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_RCX);
        x_jmp(c, ptc->exit_return_lbl);

        tb_bind(c, dr_c);
        x_mov_rr(c, X_RDX, X_R13);
        x_sub64_rr(c, X_RDX, X_RCX);
        x_shr64_ri(c, X_RDX, 4);
        x_add32_ri(c, X_RDX, 1);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_RCX);
        x_mov_rr(c, X_RSI, X_RCX);
        x_mov_rr(c, X_RDI, X_R12);
        tjit_emit_call_free_vals(c, jrt);
    }

    tb_bind(c, ptc->exit_return_lbl);
    if (has_folded_entry) {
        int32_t not_fold = tb_new_label(c);
        x_lea(c, X_RAX, X_RSP, folded_cst_off);
        x_cmp64_rr(c, X_RBX, X_RAX);
        x_jcc(c, X_CC_NE, not_fold);
        x_mov_rr(c, X_RAX, X_RSP);
        x_alu64_ri(c, 6, X_RAX, -1);
        x_cmp64_mr(c, X_RBX, 208, X_RAX);
        if (folded_epilogue_lbl >= 0) {
            x_jcc(c, X_CC_E, folded_epilogue_lbl);
        } else {
            x_jcc(c, X_CC_NE, not_fold);
            x_mov_ri32(c, X_RCX, folded_sub);
            x_jmp_stub(c, jrt, jrt->folded_shared_epilogue_stub);
        }
        tb_bind(c, not_fold);
    }
    x_add64_ri(c, X_RSP, frame_rsp_sub);
    x_pop(c, X_R15);
    x_pop(c, X_R14);
    x_pop(c, X_R13);
    x_pop(c, X_R12);
    x_pop(c, X_RBX);
    x_pop(c, X_RBP);
    x_ret(c);

    /* DFG-Lite v2: If any backedge loop header carries a pre-loop KnownShape or TJIT_KTAG_F64
     * slot (which Tier-0 may hold as JS_TAG_INT), emit an OSR validation/canonicalization shim! */
    *p_osr_hdr_shim_cnt = 0;
    if (!is_coro && has_loop_backedge && elide_rest_loc < 0 && !force_no_spec && pdfg->valid) {
        for (uint32_t h = 0; h < bc_len && (*p_osr_hdr_shim_cnt) < 32u; h++) {
            if (!(ptc->backedge_tgts[h >> 3] & (1u << (h & 7))) || !pdfg->reached[h])
                continue;
            int has_sh_h = 0, has_f64_h = 0;
            if (pdfg->spec_enabled && pdfg->dfg_sh) {
                for (int s2 = 0; s2 < (int)TJIT_DFG_SH_STRIDE; s2++)
                    if (pdfg->dfg_sh[(size_t)h * (size_t)TJIT_DFG_SH_STRIDE + (size_t)s2] > 0u)
                        has_sh_h = 1;
            }
            if (pdfg->ktag) {
                for (int s2 = 0; s2 < (int)TJIT_SC_MAX; s2++) {
                    if (s2 < (int)TJIT_DFG_LOC_MAX ? (s2 >= b->var_count)
                                                   : ((s2 - (int)TJIT_DFG_LOC_MAX) >= b->arg_count))
                        continue;
                    if (pdfg->ktag[(size_t)h * (size_t)TJIT_SC_MAX + (size_t)s2] == TJIT_KTAG_F64)
                        has_f64_h = 1;
                }
            }
            if (!has_sh_h && !has_f64_h)
                continue;
            int32_t sh_lbl = tb_new_label(c), bail_h = tb_new_label(c);
            int32_t real_h = ptc->pc_labels[h];
            for (uint8_t li = 0; li < pdfg->loop_cnt; li++)
                if (pdfg->loops[li].hdr_pc == h)
                    real_h = pdfg->loops[li].orig_hdr_lbl;
            tb_bind(c, sh_lbl);
            x_arch_entry(c);
            if (has_sh_h) {
                for (int s2 = 0; s2 < (int)TJIT_DFG_SH_STRIDE; s2++) {
                    uint8_t sh_id =
                        pdfg->dfg_sh[(size_t)h * (size_t)TJIT_DFG_SH_STRIDE + (size_t)s2];
                    if (!sh_id)
                        continue;
                    int ob_r = (s2 == (int)TJIT_SC_MAX)
                                   ? X_RBX
                                   : (s2 >= (int)TJIT_DFG_LOC_MAX ? X_R15 : X_R14);
                    int32_t ob_d =
                        (s2 == (int)TJIT_SC_MAX)
                            ? (int32_t)offsetof(TJitState, this_obj)
                            : (int32_t)((s2 >= (int)TJIT_DFG_LOC_MAX ? (s2 - (int)TJIT_DFG_LOC_MAX)
                                                                     : s2) *
                                        16);
                    x_cmp32_mi(c, ob_r, ob_d + 8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, bail_h);
                    x_mov_rm(c, X_R8, ob_r, ob_d);
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)pdfg->shapes[sh_id].anchor_site);
                    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
                    x_jcc(c, X_CC_NE, bail_h);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)pdfg->shapes[sh_id].shape);
                    x_cmp64_rr(c, X_R10, X_RCX);
                    x_jcc(c, X_CC_NE, bail_h);
                }
            }
            if (has_f64_h) {
                for (int s2 = 0; s2 < (int)TJIT_SC_MAX; s2++) {
                    if (s2 < (int)TJIT_DFG_LOC_MAX ? (s2 >= b->var_count)
                                                   : ((s2 - (int)TJIT_DFG_LOC_MAX) >= b->arg_count))
                        continue;
                    if (pdfg->ktag[(size_t)h * (size_t)TJIT_SC_MAX + (size_t)s2] != TJIT_KTAG_F64)
                        continue;
                    int ob_r = (s2 >= (int)TJIT_DFG_LOC_MAX) ? X_R15 : X_R14;
                    int32_t ob_d =
                        (int32_t)((s2 >= (int)TJIT_DFG_LOC_MAX ? (s2 - (int)TJIT_DFG_LOC_MAX)
                                                               : s2) *
                                  16);
                    int32_t f64_ok = tb_new_label(c);
                    x_cmp32_mi(c, ob_r, ob_d + 8, JS_TAG_FLOAT64);
                    x_jcc(c, X_CC_E, f64_ok);
                    x_cmp32_mi(c, ob_r, ob_d + 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, bail_h);
                    if (s2 >= (int)TJIT_DFG_LOC_MAX) {
                        x_mov_rm(c, X_R8, X_RBX, offsetof(TJitState, argv));
                        x_cmp64_rr(c, X_R15, X_R8);
                        x_jcc(c, X_CC_E, bail_h);
                    }
                    x_cvtsi2sd_rm(c, 0, ob_r, ob_d);
                    x_movsd_mr(c, ob_r, ob_d, 0);
                    x_mov_mi32(c, ob_r, ob_d + 8, JS_TAG_FLOAT64);
                    tb_bind(c, f64_ok);
                }
            }
            x_jmp(c, real_h);
            tb_bind(c, bail_h);
            tc_emit_bailout(c, b, h, ptc->exit_return_lbl);
            osr_hdr_pcs[(*p_osr_hdr_shim_cnt)] = h;
            osr_hdr_lbls[(*p_osr_hdr_shim_cnt)] = sh_lbl;
            (*p_osr_hdr_shim_cnt)++;
        }
    }
}
