/* QuickJS-Turbo TJIT Submodule: Tier-1/Tier-2 Compilation Pipeline Orchestrator & Tier-Up Admission */

static int tc_emit_pass1_and_lbbv_ranges(TJitCompileCtx *cu)
{
    JSContext *ctx = cu->ctx;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    (void)ctx;
    (void)jrt;
    (void)b;
    cu->emit_range_lo = 0;
    cu->emit_range_hi = bc_len;
    cu->tdz_checked_mask = 0;
    if (cu->dfg.valid && cu->dfg.reached[0]) {
        if (cu->dfg.spec_enabled && b->aot_arg_types != 0u) {
            int32_t arg_deopt_lbl = -1;
            for (uint32_t a = 0; a < 5u && a < (uint32_t)b->arg_count && a < TJIT_DFG_ARG_MAX;
                 a++) {
                uint8_t k0 = cu->dfg.ktag[TJIT_DFG_LOC_MAX + a];
                uint8_t sk0 = cu->dfg.sound_ktag[TJIT_DFG_LOC_MAX + a];
                if ((k0 == TJIT_KTAG_INT || k0 == TJIT_KTAG_F64 || k0 == TJIT_KTAG_BOOL) &&
                    sk0 != k0) {
                    if (arg_deopt_lbl < 0)
                        arg_deopt_lbl = tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, 0, -1, -1, 0, 0);
                    int32_t req_tag = (k0 == TJIT_KTAG_BOOL)
                                          ? JS_TAG_BOOL
                                          : ((k0 == TJIT_KTAG_F64) ? JS_TAG_FLOAT64 : JS_TAG_INT);
                    x_cmp32_mi(c, X_R15, (int32_t)(a * 16u + 8u), req_tag);
                    x_jcc(c, X_CC_NE, arg_deopt_lbl);
                }
            }
        }
        cu->tdz_checked_mask = cu->dfg.tdz[0];
        tc_dfg_apply_on_label(&cu->tc, &cu->dfg.ktag[0], 0u);
    }

emit_range_start:
    /* Pass 1: Hot MainPass (+ LBBV Specialized Block Replay) */
    for (uint32_t pos = cu->emit_range_lo; pos < cu->emit_range_hi;) {
        if (cu->elide_rest_loc >= 0 && pos == cu->elide_rest_start) {
            pos = cu->elide_rest_end;
            continue;
        }
        if (cu->elide_args_loc >= 0 && pos == cu->elide_args_start) {
            pos = cu->elide_args_end;
            continue;
        }
        if (cu->elide_args_loc >= 0) {
            int eop = bc[pos];
            int32_t gl = -1;
            uint32_t gsz = 0;
            if (eop >= OP_get_loc0 && eop <= OP_get_loc3) {
                gl = eop - OP_get_loc0;
                gsz = 1u;
            } else if (eop == OP_get_loc8) {
                gl = bc[pos + 1u];
                gsz = 2u;
            } else if (eop == OP_get_loc) {
                gl = (int32_t)get_u16(bc + pos + 1u);
                gsz = 3u;
            }
            if (gl == cu->elide_args_loc) {
                if (cu->tc.pc_labels[pos] >= 0 || tc_is_boundary(cu->tc.boundaries, pos))
                    cu->tdz_checked_mask = 0;
                if (cu->tc.pc_labels[pos] >= 0) {
                    tc_flush_tos(&cu->tc);
                    tc_sc_on_label(&cu->tc);
                    tb_bind(c, cu->tc.pc_labels[pos]);
                }
                tc_flush_tos(&cu->tc);
                uint32_t p1 = pos + gsz;
                int op1 = bc[p1];
                if (op1 == OP_get_length) {
                    x_mov32_rm(c, X_RAX, X_RBX, offsetof(TJitState, argc));
                    x_movsxd(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                    pos = p1 + 1u;
                    continue;
                }
                int isz1 = tc_opcode_size(op1);
                uint32_t p2 = p1 + (uint32_t)isz1;
                int32_t cont = tb_new_label(c);
                int32_t slow_push = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_ELIDED_ARGS_GET, p2, cont, -1, 0, 0);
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
                        x_cmp32_mi(c, X_RBX, offsetof(TJitState, argc), cidx);
                        x_jcc(c, X_CC_LE, slow_push);
                        x_mov_rm(c, X_RCX, X_RBX, offsetof(TJitState, argv));
                        x_load_jsval(c, X_RAX, X_RDX, X_RCX, cidx * 16);
                        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                        x_jmp(c, cont);
                    }
                    tb_bind(c, slow_push);
                    x_mov_ri32(c, X_RAX, cidx);
                    x_movsxd(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow);
                } else {
                    int breg = is_arg ? X_R15 : X_R14;
                    x_load_jsval(c, X_RAX, X_RDX, breg, (int32_t)(sidx * 16u));
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, slow_push);
                    x_cmp32_rm(c, X_RAX, X_RBX, offsetof(TJitState, argc));
                    x_jcc(c, X_CC_AE, slow_push);
                    x_mov32_rr(c, X_RAX, X_RAX);
                    x_shl64_ri(c, X_RAX, 4);
                    x_mov_rm(c, X_RCX, X_RBX, offsetof(TJitState, argv));
                    x_add64_rr(c, X_RCX, X_RAX);
                    x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, cont);
                    tb_bind(c, slow_push);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow);
                }
                tb_bind(c, cont);
                pos = p2 + 1u;
                continue;
            }
        }
        if (cu->elide_rest_loc >= 0 && pos == cu->elide_rest_apply_start) {
            if (cu->tc.pc_labels[pos] >= 0 || tc_is_boundary(cu->tc.boundaries, pos))
                cu->tdz_checked_mask = 0;
            if (cu->tc.pc_labels[pos] >= 0) {
                tc_flush_tos(&cu->tc);
                tc_sc_on_label(&cu->tc);
                tb_bind(c, cu->tc.pc_labels[pos]);
            }
            tc_flush_tos(&cu->tc);
            tc_sc_on_label(&cu->tc);
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(
                &cu->tc, TJIT_SLOW_APPLY_ELIDED_REST, cu->elide_rest_apply_end - 3u, cont, -1,
                cu->elide_rest_first | ((uint32_t)cu->elide_rest_is_method << 8), 0);
            x_jmp(c, slow);
            tb_bind(c, cont);
            pos = cu->elide_rest_apply_end;
            continue;
        }
        /* DFG-Lite v2 (2d): Unpin XMM8..XMM11 when leaving a pinned loop, and redirect intra-loop backedges! */
        int dfg_enter_lp = -1;
        cu->tc.cur_dfg_lp1 = 0;
        if (!cu->tc.lbbv_active && cu->dfg.valid && cu->dfg.loop_cnt > 0) {
            for (uint8_t li = 0; li < cu->dfg.loop_cnt; li++) {
                if (pos == cu->dfg.loops[li].end_pc) {
                    for (int si = 0; si < TJIT_SC_MAX; si++)
                        if (cu->tc.sc[si].valid && cu->tc.sc[si].pinned == 2)
                            cu->tc.sc[si].pinned = 0;
                }
                if (pos >= cu->dfg.loops[li].hdr_pc && pos < cu->dfg.loops[li].end_pc)
                    cu->tc.cur_dfg_lp1 = (uint8_t)(li + 1u);
                if (pos == cu->dfg.loops[li].hdr_pc)
                    dfg_enter_lp = (int)li;
                if (pos > cu->dfg.loops[li].hdr_pc && pos < cu->dfg.loops[li].end_pc)
                    cu->tc.pc_labels[cu->dfg.loops[li].hdr_pc] = cu->dfg.loops[li].inner_hdr_lbl;
                else
                    cu->tc.pc_labels[cu->dfg.loops[li].hdr_pc] = cu->dfg.loops[li].orig_hdr_lbl;
            }
        }
        if (cu->tc.pc_labels[pos] >= 0 || tc_is_boundary(cu->tc.boundaries, pos))
            cu->tdz_checked_mask = (cu->dfg.valid && !cu->tc.lbbv_active && cu->dfg.reached[pos])
                                       ? cu->dfg.tdz[pos]
                                       : 0;
        if (cu->tc.pc_labels[pos] >= 0) {
            tc_flush_tos(&cu->tc);
            tc_sc_on_label(&cu->tc);
            if (cu->dfg.valid && !cu->tc.lbbv_active && cu->dfg.reached[pos])
                tc_dfg_apply_on_label(&cu->tc, &cu->dfg.ktag[(size_t)pos * (size_t)TJIT_SC_MAX],
                                      cu->dfg.label_xmm_mask[pos]);
            tb_bind(c, cu->tc.pc_labels[pos]);
#ifdef QJS_PROPERTY_IC
            if (!cu->tc.lbbv_active && cu->lbbv_blk_cnt > 0) {
                for (uint32_t lbi = 0; lbi < cu->lbbv_blk_cnt; lbi++) {
                    const TJitLbbvBlk *lb = &cu->lbbv_blks[lbi];
                    if (lb->b_lo == pos) {
                        int32_t v0_lbl = tb_new_label(c);
                        int f_breg = (lb->sid == 12) ? X_RBX : ((lb->sid >= 8) ? X_R15 : X_R14);
                        int32_t f_disp = (lb->sid == 12) ? (int32_t)offsetof(TJitState, this_obj)
                                                         : (int32_t)((lb->sid & 7u) * 16u);
                        int32_t try_str_v = lb->has_str_ver ? tb_new_label(c) : v0_lbl;
                        x_cmp32_mi(c, f_breg, f_disp + 8, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, try_str_v);
                        x_mov_rm(c, X_R8, f_breg, f_disp);
                        if (lb->needs_epoch_exo) {
                            size_t exo_o = tjit_bf_layout()->obj_exotic_off,
                                   pr_o = tjit_bf_layout()->obj_proto_off;
                            uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask,
                                    pr_m = tjit_bf_layout()->obj_proto_mask;
                            x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
                            x_jcc(c, X_CC_NE, v0_lbl);
                            if (lb->has_put_replace) {
                                x_test8_mi(c, X_R8, (int32_t)pr_o, pr_m);
                                x_jcc(c, X_CC_NE, v0_lbl);
                            }
                            x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                            x_mov_rm(c, X_RAX, X_R9, 0);
                            x_mov_ri64(c, X_RCX, ctx->rt->property_ic_epoch);
                            x_cmp64_rr(c, X_RAX, X_RCX);
                            x_jcc(c, X_CC_NE, v0_lbl);
                        }
                        /* Verify anchor IC site still holds shapes (zero shape pinning, 100% GC/ABA safe!) */
                        x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)lb->asite);
                        x_cmp8_mi(c, X_R11, offsetof(JSPropertyICSite, megamorphic), 0);
                        x_jcc(c, X_CC_NE, v0_lbl);
                        x_cmp8_mi(c, X_R11, offsetof(JSPropertyICSite, count), lb->n_sh);
                        x_jcc(c, X_CC_B, v0_lbl);
                        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                        {
                            int32_t try_sec_v = tb_new_label(c);
                            x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
                            x_jcc(c, X_CC_NE, (lb->n_sh >= 2) ? try_sec_v : v0_lbl);
                            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)lb->shapes[0]);
                            x_cmp64_rr(c, X_R10, X_RCX);
                            x_jcc(c, X_CC_E, lb->ver_lbls[0]);
                            if (lb->n_sh >= 2) {
                                tb_bind(c, try_sec_v);
                                x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICSite, secondary));
                                x_test64_rr(c, X_R9, X_R9);
                                x_jcc(c, X_CC_E, v0_lbl);
                                for (uint8_t w = 1; w < lb->n_sh; w++) {
                                    int32_t nx_v = (w + 1 < lb->n_sh) ? tb_new_label(c) : v0_lbl;
                                    int32_t woff = (int32_t)((w - 1u) * sizeof(JSPropertyICWay));
                                    x_cmp64_mr(c, X_R9,
                                               woff + (int32_t)offsetof(JSPropertyICWay, shape),
                                               X_R10);
                                    x_jcc(c, X_CC_NE, nx_v);
                                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)lb->shapes[w]);
                                    x_cmp64_rr(c, X_R10, X_RCX);
                                    x_jcc(c, X_CC_E, lb->ver_lbls[w]);
                                    if (w + 1 < lb->n_sh)
                                        tb_bind(c, nx_v);
                                }
                            }
                        }
                        if (lb->has_str_ver) {
                            x_jmp(c, v0_lbl);
                            tb_bind(c, try_str_v);
                            x_cmp32_mi(c, f_breg, f_disp + 8, JS_TAG_STRING);
                            x_jcc(c, X_CC_NE, v0_lbl);
                            x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                            x_mov_rm(c, X_RAX, X_R9, 0);
                            x_mov_ri64(c, X_RCX, ctx->rt->property_ic_epoch);
                            x_cmp64_rr(c, X_RAX, X_RCX);
                            x_jcc(c, X_CC_E, lb->str_lbl);
                        }
                        tb_bind(c, v0_lbl);
                        break;
                    }
                }
            }
#endif
            /* Normalize sound local INT-boxed exact doubles to FLOAT64 on OSR entry
             * (arg slots are canonicalized by the borrowed-argv-safe OSR shim in cold tail). */
            if (!cu->tc.lbbv_active && cu->dfg.valid && cu->dfg.reached[pos] &&
                (cu->force_no_spec || (cu->tc.backedge_tgts[pos >> 3] & (1u << (pos & 7))))) {
                for (uint32_t s = 0; s < (uint32_t)TJIT_DFG_LOC_MAX && s < (uint32_t)b->var_count;
                     s++) {
                    if (cu->dfg.ktag[(size_t)pos * (size_t)TJIT_SC_MAX + s] == TJIT_KTAG_F64 &&
                        cu->dfg.sound_ktag[(size_t)pos * (size_t)TJIT_SC_MAX + s] ==
                            TJIT_KTAG_F64) {
                        int32_t disp_f = (int32_t)(s * 16u);
                        int32_t f64_osr_ok = tb_new_label(c);
                        x_cmp32_mi(c, X_R14, disp_f + 8, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, f64_osr_ok);
                        x_cvtsi2sd_rm(c, 1, X_R14, disp_f);
                        x_movsd_mr(c, X_R14, disp_f, 1);
                        x_mov_mi32(c, X_R14, disp_f + 8, JS_TAG_FLOAT64);
                        tb_bind(c, f64_osr_ok);
                    }
                }
            }
            /* Unified speculative OSR/preheader tag guard for ALL speculative INT/BOOL/F64 slots
             * (both XMM-pinned and unpinned) outside inner_hdr_lbl so hot backedges pay 0 instrs! */
            if (!cu->tc.lbbv_active && cu->dfg.valid && cu->dfg.spec_enabled &&
                cu->dfg.reached[pos] && (cu->tc.backedge_tgts[pos >> 3] & (1u << (pos & 7)))) {
                int32_t hdr_deopt = -1;
                for (uint32_t s = 0; s < (uint32_t)TJIT_SC_MAX; s++) {
                    if (s < (uint32_t)TJIT_DFG_LOC_MAX
                            ? (s >= (uint32_t)b->var_count)
                            : ((s - (uint32_t)TJIT_DFG_LOC_MAX) >= (uint32_t)b->arg_count))
                        continue;
                    uint8_t kt_s = cu->dfg.ktag[(size_t)pos * (size_t)TJIT_SC_MAX + s];
                    uint8_t skt_s = cu->dfg.sound_ktag[(size_t)pos * (size_t)TJIT_SC_MAX + s];
                    if ((kt_s == TJIT_KTAG_INT || kt_s == TJIT_KTAG_BOOL ||
                         kt_s == TJIT_KTAG_F64) &&
                        skt_s != kt_s) {
                        if (hdr_deopt < 0)
                            hdr_deopt = tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, pos, -1, -1, 0,
                                                    pos << 4);
                        int breg_l = (s >= TJIT_DFG_LOC_MAX) ? X_R15 : X_R14;
                        int32_t disp_l =
                            (int32_t)((s >= TJIT_DFG_LOC_MAX ? (s - TJIT_DFG_LOC_MAX) : s) * 16u);
                        int32_t req_tag =
                            (kt_s == TJIT_KTAG_BOOL)
                                ? JS_TAG_BOOL
                                : ((kt_s == TJIT_KTAG_F64) ? JS_TAG_FLOAT64 : JS_TAG_INT);
                        x_cmp32_mi(c, breg_l, disp_l + 8, req_tag);
                        x_jcc(c, X_CC_NE, hdr_deopt);
                    }
                }
            }
            /* DFG-Lite v2 (2a/2d): XMM4..XMM15 loop-header preload outside inner_hdr_lbl! */
            if (dfg_enter_lp >= 0) {
                const TJitDfgLoopXmm *dlp = &cu->dfg.loops[dfg_enter_lp];
                for (uint8_t si = 0; si < dlp->nslots; si++) {
                    int breg_l = dlp->slots[si].is_arg ? X_R15 : X_R14;
                    int32_t disp_l = (int32_t)(dlp->slots[si].idx * 16u);
                    if (dlp->slots[si].ktag == TJIT_KTAG_F64) {
                        x_movsd_rm(c, dlp->slots[si].xmm, breg_l, disp_l);
                    } else {
                        x_mov32_rm(c, X_RAX, breg_l, disp_l);
                        x_movd_xr(c, dlp->slots[si].xmm, X_RAX);
                    }
                    TJitSlotEntry *se_l =
                        tc_sc_get_or_alloc(&cu->tc, dlp->slots[si].is_arg, dlp->slots[si].idx);
                    if (se_l) {
                        se_l->ktag = dlp->slots[si].ktag;
                        se_l->xmm = (int8_t)dlp->slots[si].xmm;
                        se_l->pinned = 2;
                    }
                }
                tb_bind(c, dlp->inner_hdr_lbl);
            }
            if ((cu->tc.gosub_ret_tgts[pos >> 3] & (1u << (pos & 7))) ||
                (cu->tc.backedge_tgts[pos >> 3] & (1u << (pos & 7))))
                x_arch_entry(c);
        }

        /* Back-edge interrupt poll */
        if (cu->tc.backedge_tgts[pos >> 3] & (1u << (pos & 7))) {
            uint32_t back_end = pos;
            for (uint32_t lp = pos; lp < bc_len;) {
                int lop = bc[lp], lsz = tc_opcode_size(lop);
                if (lsz <= 0 || lp + (uint32_t)lsz > bc_len)
                    break;
                if (tc_branch_target(bc, lp, lop) == (int32_t)pos)
                    back_end = lp + (uint32_t)lsz;
                lp += (uint32_t)lsz;
            }
            int32_t poll_step = 0;
            for (uint32_t lp = pos; lp < back_end && poll_step < 8;) {
                int lop = bc[lp], lsz = tc_opcode_size(lop);
                if (lsz <= 0 || lp + (uint32_t)lsz > bc_len)
                    break;
                if (tc_branch_target(bc, lp, lop) >= 0)
                    poll_step++;
                lp += (uint32_t)lsz;
            }
            if (poll_step < 1)
                poll_step = 1;
            tc_flush_tos(&cu->tc);
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_INTERRUPT, pos, cont, -1, 0, 0);
            x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), poll_step);
            x_jcc(c, X_CC_LE, slow);
            tb_bind(c, cont);
        }

        int op = bc[pos];
        int sz = tc_opcode_size(op);
        uint32_t next_pos = pos + (uint32_t)sz;

        if (tc_try_emit_pass1_peepholes(cu, &pos, op, next_pos))
            continue;
        /* Gatekeeper before main switch: flush vs for opcodes not directly VS-aware */
        if (cu->tc.vs_depth > 0) {
            switch (op) {
            case OP_nop:
            case OP_push_minus1:
            case OP_push_0:
            case OP_push_1:
            case OP_push_2:
            case OP_push_3:
            case OP_push_4:
            case OP_push_5:
            case OP_push_6:
            case OP_push_7:
            case OP_push_i8:
            case OP_push_i16:
            case OP_push_i32:
            case OP_push_bigint_i32:
            case OP_undefined:
            case OP_null:
            case OP_push_false:
            case OP_push_true:
            case OP_push_const8:
            case OP_push_const:
            case OP_push_this:
            case OP_drop:
            case OP_dup:
            case OP_swap:
            case OP_insert3:
            case OP_get_loc0:
            case OP_get_loc1:
            case OP_get_loc2:
            case OP_get_loc3:
            case OP_get_loc8:
            case OP_get_loc:
            case OP_put_loc0:
            case OP_put_loc1:
            case OP_put_loc2:
            case OP_put_loc3:
            case OP_put_loc8:
            case OP_put_loc:
            case OP_set_loc0:
            case OP_set_loc1:
            case OP_set_loc2:
            case OP_set_loc3:
            case OP_set_loc8:
            case OP_set_loc:
            case OP_get_arg0:
            case OP_get_arg1:
            case OP_get_arg2:
            case OP_get_arg3:
            case OP_get_arg:
            case OP_put_arg0:
            case OP_put_arg1:
            case OP_put_arg2:
            case OP_put_arg3:
            case OP_put_arg:
            case OP_set_arg0:
            case OP_set_arg1:
            case OP_set_arg2:
            case OP_set_arg3:
            case OP_set_arg:
            case OP_get_var_ref0:
            case OP_get_var_ref1:
            case OP_get_var_ref2:
            case OP_get_var_ref3:
            case OP_get_var_ref:
            case OP_get_var_ref_check:
            case OP_get_var:
            case OP_get_var_undef:
            case OP_inc_loc:
            case OP_dec_loc:
            case OP_add_loc:
            case OP_add:
            case OP_sub:
            case OP_mul:
            case OP_div:
            case OP_mod:
            case OP_and:
            case OP_xor:
            case OP_or:
            case OP_shl:
            case OP_sar:
            case OP_shr:
            case OP_pow:
            case OP_not:
            case OP_neg:
            case OP_is_undefined:
            case OP_is_null:
            case OP_is_undefined_or_null:
            case OP_typeof_is_undefined:
            case OP_call_method:
            case OP_lnot:
            case OP_if_false8:
            case OP_if_false:
            case OP_if_true8:
            case OP_if_true:
            case OP_get_field:
            case OP_put_field:
            case OP_get_array_el:
            case OP_put_array_el:
            case OP_get_length:
            case OP_get_loc_check:
            case OP_return:
                break;
            default:
                tc_flush_tos(&cu->tc);
                break;
            }
        }
        /* G5-1b XMM Gatekeeper: clear unpinned XMM8..XMM11 before any opcode whose inline path can call C */
        {
            switch (op) {
#ifndef QJS_DEBUGGER
            case OP_nop:
#endif
            case OP_push_minus1:
            case OP_push_0:
            case OP_push_1:
            case OP_push_2:
            case OP_push_3:
            case OP_push_4:
            case OP_push_5:
            case OP_push_6:
            case OP_push_7:
            case OP_push_i8:
            case OP_push_i16:
            case OP_push_i32:
            case OP_push_bigint_i32:
            case OP_undefined:
            case OP_null:
            case OP_push_false:
            case OP_push_true:
            case OP_push_const8:
            case OP_push_const:
            case OP_push_this:
            case OP_push_atom_value:
            case OP_push_empty_string:
            case OP_drop:
            case OP_dup:
            case OP_swap:
            case OP_nip:
            case OP_nip1:
            case OP_dup1:
            case OP_dup2:
            case OP_dup3:
            case OP_insert2:
            case OP_insert3:
            case OP_insert4:
            case OP_perm3:
            case OP_perm4:
            case OP_perm5:
            case OP_rot3l:
            case OP_rot3r:
            case OP_rot4l:
            case OP_rot5l:
            case OP_swap2:
            case OP_get_loc0_loc1:
            case OP_get_loc0:
            case OP_get_loc1:
            case OP_get_loc2:
            case OP_get_loc3:
            case OP_get_loc8:
            case OP_get_loc:
            case OP_get_loc_check:
            case OP_put_loc0:
            case OP_put_loc1:
            case OP_put_loc2:
            case OP_put_loc3:
            case OP_put_loc8:
            case OP_put_loc:
            case OP_put_loc_check:
            case OP_put_loc_check_init:
            case OP_set_loc0:
            case OP_set_loc1:
            case OP_set_loc2:
            case OP_set_loc3:
            case OP_set_loc8:
            case OP_set_loc:
            case OP_set_loc_uninitialized:
            case OP_get_arg0:
            case OP_get_arg1:
            case OP_get_arg2:
            case OP_get_arg3:
            case OP_get_arg:
            case OP_put_arg0:
            case OP_put_arg1:
            case OP_put_arg2:
            case OP_put_arg3:
            case OP_put_arg:
            case OP_set_arg0:
            case OP_set_arg1:
            case OP_set_arg2:
            case OP_set_arg3:
            case OP_set_arg:
            case OP_inc_loc:
            case OP_dec_loc:
            case OP_add_loc:
            case OP_get_var_ref0:
            case OP_get_var_ref1:
            case OP_get_var_ref2:
            case OP_get_var_ref3:
            case OP_get_var_ref:
            case OP_get_var_ref_check:
            case OP_put_var_ref0:
            case OP_put_var_ref1:
            case OP_put_var_ref2:
            case OP_put_var_ref3:
            case OP_put_var_ref:
            case OP_put_var_ref_check:
            case OP_put_var_ref_check_init:
            case OP_set_var_ref0:
            case OP_set_var_ref1:
            case OP_set_var_ref2:
            case OP_set_var_ref3:
            case OP_set_var_ref:
            case OP_get_var:
            case OP_get_var_undef:
            case OP_put_var:
            case OP_put_var_init:
            case OP_add:
            case OP_sub:
            case OP_mul:
            case OP_div:
            case OP_mod:
            case OP_pow:
            case OP_shl:
            case OP_sar:
            case OP_shr:
            case OP_and:
            case OP_xor:
            case OP_or:
            case OP_not:
            case OP_neg:
            case OP_inc:
            case OP_dec:
            case OP_post_inc:
            case OP_post_dec:
            case OP_plus:
            case OP_lnot:
            case OP_is_undefined:
            case OP_is_null:
            case OP_is_undefined_or_null:
            case OP_typeof:
            case OP_typeof_is_undefined:
            case OP_typeof_is_function:
            case OP_lt:
            case OP_lte:
            case OP_gt:
            case OP_gte:
            case OP_eq:
            case OP_neq:
            case OP_strict_eq:
            case OP_strict_neq:
            case OP_goto8:
            case OP_goto16:
            case OP_goto:
            case OP_if_false8:
            case OP_if_false:
            case OP_if_true8:
            case OP_if_true:
            case OP_get_field:
            case OP_get_field2:
            case OP_put_field:
            case OP_get_array_el:
            case OP_get_array_el2:
            case OP_put_array_el:
            case OP_get_length:
            case OP_object:
            case OP_define_field:
            case OP_check_object:
            case OP_to_object:
            case OP_to_propkey:
            case OP_to_propkey2:
            case OP_return:
            case OP_return_undef:
                break;
            default:
                tc_sc_clear_xmm_unpinned(&cu->tc);
                break;
            }
        }
        {
            int core_rc = tc_try_emit_core_opcode(cu, &pos, op, sz, &next_pos);
            if (core_rc == 2)
                continue;
            if (core_rc == 0)
                tc_emit_ic_call_and_misc_opcode(cu, pos, op, sz, &next_pos);
        }
        pos = next_pos;
    }
    if (cu->tc.lbbv_active) {
        const TJitLbbvVer *fin_lv = &cu->lbbv_vers[cu->cur_lbbv_ver];
        tc_flush_tos(&cu->tc);
        cu->tc.pc_labels[fin_lv->b_lo] = cu->lbbv_saved_blo_lbl;
        if (!fin_lv->ends_uncond && fin_lv->b_hi < bc_len && cu->tc.pc_labels[fin_lv->b_hi] >= 0)
            x_jmp(c, cu->tc.pc_labels[fin_lv->b_hi]);
        cu->cur_lbbv_ver++;
        cu->tc.lbbv_active = 0;
        cu->tc.lbbv_shape = NULL;
        cu->tc.lbbv_is_str = 0;
        tc_sc_reset_all(&cu->tc);
    }
    if (cu->cur_lbbv_ver < cu->lbbv_ver_cnt) {
        const TJitLbbvVer *lv = &cu->lbbv_vers[cu->cur_lbbv_ver];
        tb_bind(c, lv->ver_lbl);
        tc_sc_reset_all(&cu->tc);
        if (!lv->is_str && lv->sid < 12) {
            TJitSlotEntry *se_f = tc_sc_get_or_alloc(&cu->tc, lv->sid >= 8 ? 1 : 0, lv->sid & 7u);
            if (se_f) {
                se_f->ktag = TJIT_KTAG_OBJECT;
                se_f->xmm = -1;
            }
        }
        cu->lbbv_saved_blo_lbl = cu->tc.pc_labels[lv->b_lo];
        cu->tc.pc_labels[lv->b_lo] = -1;
        cu->tc.lbbv_active = 1;
        cu->tc.lbbv_sid = lv->sid;
        cu->tc.lbbv_is_str = lv->is_str;
        cu->tc.lbbv_shape = lv->shape;
        if (cu->sw_visited)
            memset(cu->sw_visited, 0, bc_len);
        cu->tc.vs_depth = 0;
        cu->emit_range_lo = lv->b_lo;
        cu->emit_range_hi = lv->b_hi;
        goto emit_range_start;
    }

    if ((cu->is_coro || cu->elide_rest_loc >= 0 || cu->elide_args_loc >= 0) && cu->has_bailout)
        return 0;
    return 1;
}

static int tc_calc_eff_max_stk(const TJitCompileCtx *cu)
{
    const JSFunctionBytecode *b = cu->b;
    int eff_max_stk = (int)b->stack_size;
    for (uint32_t ipi = 0; ipi < cu->inl_plan_cnt; ipi++) {
        const TJitInlineSitePlan *ip = &cu->inl_plans[ipi];
        for (uint8_t wi = 0; wi < ip->way_cnt; wi++) {
            if (ip->ways[wi].cb) {
                int need_s = (int)b->stack_size - (int)ip->argc + (int)ip->ways[wi].cb->stack_size +
                             (cu->tc.inl_call_cnt > 0 ? 4 : 0);
                if (need_s > eff_max_stk)
                    eff_max_stk = need_s;
            }
        }
    }
    return eff_max_stk;
}

static int tc_prove_no_ref_locals(const TJitCompileCtx *cu)
{
    const JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    if (b->var_count == 0)
        return 1;
    if (cu->has_fclosure || cu->has_catch || b->var_count > 64 || cu->elide_rest_loc >= 0 ||
        cu->elide_args_loc >= 0 || cu->tc.has_mapped_args || cu->tc.aliased_loc_mask != 0 ||
        cu->tc.has_high_loc_alias)
        return 0;
    int all_prim_locs = 1;
    int prev_prim_push = 0;
    for (uint32_t p0 = 0; p0 < bc_len && all_prim_locs;) {
        if (tc_is_boundary(cu->tc.boundaries, p0))
            prev_prim_push = 0;
        int op0 = bc[p0];
        int sz0 = tc_opcode_size(op0);
        if (sz0 <= 0 || p0 + (uint32_t)sz0 > bc_len) {
            all_prim_locs = 0;
            break;
        }
        int cur_prim = 0;
        switch (op0) {
        case OP_set_loc_uninitialized:
        case OP_inc_loc:
        case OP_dec_loc:
            break;
        case OP_put_loc0:
        case OP_put_loc1:
        case OP_put_loc2:
        case OP_put_loc3:
        case OP_put_loc8:
        case OP_put_loc:
        case OP_put_loc_check:
        case OP_put_loc_check_init:
            if (!prev_prim_push)
                all_prim_locs = 0;
            break;
        case OP_set_loc0:
        case OP_set_loc1:
        case OP_set_loc2:
        case OP_set_loc3:
        case OP_set_loc8:
        case OP_set_loc:
            if (!prev_prim_push)
                all_prim_locs = 0;
            else
                cur_prim = 1;
            break;
        case OP_add_loc:
        case OP_make_loc_ref:
        case OP_using_dispose:
        case OP_using_dispose_async:
        case OP_for_in_start:
        case OP_for_of_start:
        case OP_for_await_of_start:
        case OP_catch:
#ifdef QJS_DEBUGGER
        case OP_nop:
#endif
            all_prim_locs = 0;
            break;
        case OP_get_loc0:
        case OP_get_loc1:
        case OP_get_loc2:
        case OP_get_loc3:
        case OP_get_loc8:
        case OP_get_loc:
        case OP_get_loc_check:
        case OP_push_minus1:
        case OP_push_0:
        case OP_push_1:
        case OP_push_2:
        case OP_push_3:
        case OP_push_4:
        case OP_push_5:
        case OP_push_6:
        case OP_push_7:
        case OP_push_i8:
        case OP_push_i16:
        case OP_push_i32:
        case OP_push_true:
        case OP_push_false:
        case OP_null:
        case OP_undefined:
        case OP_lnot:
        case OP_shr:
        case OP_is_undefined:
        case OP_is_null:
        case OP_is_undefined_or_null:
        case OP_typeof_is_undefined:
        case OP_typeof_is_function:
        case OP_lt:
        case OP_lte:
        case OP_gt:
        case OP_gte:
        case OP_eq:
        case OP_neq:
        case OP_strict_eq:
        case OP_strict_neq:
        case OP_instanceof:
        case OP_in:
        case OP_private_in:
            cur_prim = 1;
            break;
        case OP_dup:
            cur_prim = prev_prim_push;
            break;
        case OP_push_const8:
        case OP_push_const: {
            uint32_t ci = (op0 == OP_push_const8) ? bc[p0 + 1] : get_u32(bc + p0 + 1);
            if (b->cpool && ci < (uint32_t)b->cpool_count) {
                int tg = JS_VALUE_GET_TAG(b->cpool[ci]);
                if (tg == JS_TAG_INT || tg == JS_TAG_BOOL || tg == JS_TAG_NULL ||
                    tg == JS_TAG_UNDEFINED || tg == JS_TAG_FLOAT64)
                    cur_prim = 1;
            }
            break;
        }
        default:
            break;
        }
        prev_prim_push = cur_prim;
        p0 += (uint32_t)sz0;
    }
    for (uint32_t ipi = 0; all_prim_locs && ipi < cu->inl_plan_cnt; ipi++)
        if (cu->inl_plans[ipi].destr_cnt > 0)
            all_prim_locs = 0;
    return all_prim_locs;
}

/* L1: Emit right-sized per-function zero-stub direct entry (`folded_entry`) & transactional
 * fast inline return epilogue (`folded_epilogue`), sharing 100% of the compiled Pass-1 body. */
static void tc_try_emit_folded_direct_frame(TJitCompileCtx *cu, int eff_max_stk, int no_ref_locs)
{
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    TJitBuf *c = &cu->tc.code;
    if (cu->is_coro || cu->has_bailout || cu->has_special_obj || cu->elide_args_loc >= 0 || !jrt)
        return;
    if (cu->has_fclosure && (cu->has_define_class || b->var_ref_count > 8))
        return;
    if (eff_max_stk > 32 || b->var_count > 64 || b->arg_count > 8)
        return;
    if (!tjit_ensure_direct_call_stub(jrt))
        return;
    uint8_t *ret_tail = tjit_ensure_folded_ret_tail_stub(jrt);
    uint8_t *sh_ep = tjit_ensure_folded_shared_epilogue_stub(jrt);
    if (!ret_tail || !sh_ep || !jrt->dcs_lanes[5])
        return;

    const int need_vrefs = (cu->has_fclosure && b->var_ref_count > 0) ? 1 : 0;
    const int can_fast_ep = 1;
    const int want_inline =
        (cu->tier >= 2) || (cu->max_inl_slots > 0 && cu->bc_len <= 1024u) ||
        (cu->max_inl_slots == 0 && (no_ref_locs || b->var_count <= 8) &&
         (cu->bc_len <= 256u &&
          (cu->has_loop_backedge || (cu->call_ic_cnt <= 4u && jrt->compiled_funcs < 256u))));
    if (!want_inline) {
        if (cu->max_inl_slots > 0)
            return;
        int bkt = tjit_pick_folded_bucket(eff_max_stk, b->arg_count, b->var_count, need_vrefs);
        if (bkt < 0 || !tjit_ensure_folded_prologues(jrt) || !jrt->folded_shared_epilogue_stub)
            return;
        int32_t b_stk = 0, b_pad = 0, b_var = 0, b_cst = 0, b_sub = 0;
        tjit_folded_bucket_layout(bkt, 0, 216, &b_stk, &b_pad, &b_var, &b_cst, &b_sub);
        cu->has_folded_entry = 1;
        cu->folded_bkt = (uint8_t)(bkt + 1);
        cu->folded_cst_off = b_cst;
        cu->folded_sub = b_sub;
        cu->folded_entry_lbl = -1;
        cu->folded_epilogue_lbl = -1;
        return;
    }

    const int32_t stk_slots = (eff_max_stk > 0) ? eff_max_stk : 1;
    const int32_t stk_bytes = stk_slots * 16;
    const int32_t pad_off = stk_bytes;
    const int32_t pad_bytes = (int32_t)b->arg_count * 16;
    const int32_t var_off = pad_off + pad_bytes;
    const int32_t var_bytes = (int32_t)b->var_count * 16;
    const int32_t sf_bytes =
        (int32_t)((sizeof(JSStackFrame) + (need_vrefs ? 64u : 0u) + 15u) & ~(size_t)15u);
    const int32_t cst_off = var_off + var_bytes + sf_bytes;
    const int32_t fold_sub = cst_off + ((cu->max_inl_slots > 0) ? 488 : 216);
    int32_t stk_margin = ((fold_sub + 1024 + 511) & ~511) * TJIT_STACK_MARGIN_SCALE;
    if (stk_margin < 1536 * TJIT_STACK_MARGIN_SCALE)
        stk_margin = 1536 * TJIT_STACK_MARGIN_SCALE;

    cu->has_folded_entry = 1;
    cu->folded_cst_off = cst_off;
    cu->folded_sub = fold_sub;
    cu->folded_entry_lbl = tb_new_label(c);
    cu->folded_epilogue_lbl = tb_new_label(c);

    int32_t stk_ovf_lbl = tb_new_label(c);
    int32_t under_pad_lbl = (b->arg_count > 0) ? tb_new_label(c) : -1;
    int32_t args_ok_lbl = (b->arg_count > 0) ? tb_new_label(c) : -1;

    x_align_code_nop(c, 15u);
    tb_bind(c, cu->folded_entry_lbl);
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

    const int need_xmm0_undef = (b->var_count > 0 || cu->real_uses_this) ? 1 : 0;
    x_sub64_ri(c, X_RSP, fold_sub);
    if (need_xmm0_undef)
        tjit_emit_load_undef_xmm0(c);

    /* Save caller RBX into RDI BEFORE setting RBX = RSP + cst_off! */
    x_mov_rr(c, X_RDI, X_RBX);
    x_lea(c, X_RBX, X_RSP, cst_off);
    x_mov32_mr(c, X_RBX, 160, X_RSI);
    x_mov32_mr(c, X_RBX, 164, X_RDX);
    x_mov_mr(c, X_RBX, 168, X_R14);
    x_mov_mr(c, X_RBX, 176, X_R15);
    x_mov_mr(c, X_RBX, 184, X_RDI); /* caller_st = caller RBX */
    x_mov_mr(c, X_RBX, 192, X_RCX); /* caller_pc */
    if (cu->max_inl_slots > 0) {
        x_mov_mr(c, X_RBX, 200, X_RBP);
        x_mov_mr(c, X_RBX, 480, X_RBP);
        x_lea(c, X_RBP, X_RBX, 480);
        x_mov32_mi32(c, X_RBP, -64, 0);
    }
    x_mov_rr(c, X_RAX, X_RSP);
    x_alu64_ri(c, 6, X_RAX, -1);
    x_mov_mr(c, X_RBX, 208, X_RAX);

    /* Set live callee registers R13 (sp), R14 (var_buf), R15 (arg_buf) directly */
    x_mov_rr(c, X_R13, X_RSP);
    x_lea(c, X_R14, X_RSP, var_off);
    x_mov_rr(c, X_R15, X_R9);

    /* Populate this_obj before clobbering EDX */
    if (!cu->real_uses_this) {
        if (need_xmm0_undef) {
            x_movdqu_mr(c, X_RBX, (int32_t)offsetof(TJitState, this_obj), 0);
        } else {
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, this_obj), 0);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, this_obj) + 8, JS_TAG_UNDEFINED);
        }
    } else {
        int32_t th_u = tb_new_label(c), th_dn = tb_new_label(c);
        x_test32_ri(c, X_RDX, 1);
        x_jcc(c, X_CC_E, th_u);
        x_movdqu_rm(c, 1, X_R9, -32);
        x_movdqu_mr(c, X_RBX, (int32_t)offsetof(TJitState, this_obj), 1);
        x_jmp(c, th_dn);
        tb_bind(c, th_u);
        x_movdqu_mr(c, X_RBX, (int32_t)offsetof(TJitState, this_obj), 0);
        tb_bind(c, th_dn);
    }

    /* Constant-unrolled var_buf initialization (zero runtime b->var_count load!) */
    if (b->var_count > 0 && b->var_count <= 8) {
        for (int k = 0; k < b->var_count; k++)
            x_movdqu_mr(c, X_R14, k * 16, 0);
    } else if (b->var_count > 8) {
        x_mov_rr(c, X_RDI, X_R14);
        x_mov_ri32(c, X_RCX, b->var_count);
        tjit_emit_var_init_movdqu2(c, X_RDI, X_RCX);
    }

    /* Under-application check if b->arg_count > 0 */
    if (b->arg_count > 0) {
        x_cmp32_ri(c, X_RSI, b->arg_count);
        x_jcc(c, X_CC_B, under_pad_lbl);
        tb_bind(c, args_ok_lbl);
    }

    /* Minimal thin TJitState population */
    x_mov_mr(c, X_RBX, offsetof(TJitState, ctx), X_R12);
    x_mov_mr(c, X_RBX, offsetof(TJitState, b), X_R11);
    x_mov_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
    x_mov_mr(c, X_RBX, offsetof(TJitState, var_buf), X_R14);
    x_mov_mr(c, X_RBX, offsetof(TJitState, arg_buf), X_R15);
    x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
    x_mov_mr(c, X_RBX, offsetof(TJitState, stack_buf), X_R13);
    if (b->cpool_count > 0) {
        x_mov_rm(c, X_RAX, X_R11, offsetof(JSFunctionBytecode, cpool));
        x_mov_mr(c, X_RBX, offsetof(TJitState, cpool), X_RAX);
    } else {
        x_mov_mi32(c, X_RBX, offsetof(TJitState, cpool), 0);
    }
    if (b->closure_var_count > 0) {
        x_mov_rm(c, X_RAX, X_R10, offsetof(JSObject, u.func.var_refs));
        x_mov_mr(c, X_RBX, offsetof(TJitState, var_refs), X_RAX);
    } else {
        x_mov_mi32(c, X_RBX, offsetof(TJitState, var_refs), 0);
    }
    x_mov_mr(c, X_RBX, offsetof(TJitState, func_obj), X_R10);
    x_mov_mi32(c, X_RBX, offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
    if (need_xmm0_undef) {
        x_movdqu_mr(c, X_RBX, (int32_t)offsetof(TJitState, new_target), 0);
    } else {
        x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, new_target), 0);
        x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
    }
    x_mov_mr(c, X_RBX, offsetof(TJitState, argv), X_R9);
    x_mov32_mr(c, X_RBX, offsetof(TJitState, argc), X_RSI);
    x_jmp(c, cu->body_start_lbl);

    /* Out-of-line under-application arg pad (zero-dup borrowed when !cu->has_arg_mut) */
    if (b->arg_count > 0) {
        int32_t up_cp = tb_new_label(c), up_pd = tb_new_label(c), up_pl = tb_new_label(c);
        tb_bind(c, under_pad_lbl);
        x_lea(c, X_R15, X_RSP, pad_off);
        if (!cu->has_arg_mut)
            x_mov8_mi(c, X_RBX, 165, 1);
        x_mov_rr(c, X_RDI, X_R15);
        x_test32_rr(c, X_RSI, X_RSI);
        x_jcc(c, X_CC_E, up_pd);
        x_mov_rr(c, X_RCX, X_R9);
        x_mov32_rr(c, X_R8, X_RSI);
        tb_bind(c, up_cp);
        if (!cu->has_arg_mut) {
            x_movdqu_rm(c, 1, X_RCX, 0);
            x_movdqu_mr(c, X_RDI, 0, 1);
        } else {
            x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_RDI, 0, X_RAX, X_RDX);
        }
        x_add64_ri(c, X_RCX, 16);
        x_add64_ri(c, X_RDI, 16);
        x_sub32_ri(c, X_R8, 1);
        x_jcc(c, X_CC_NE, up_cp);
        tb_bind(c, up_pd);
        if (!need_xmm0_undef)
            tjit_emit_load_undef_xmm0(c);
        x_mov_ri32(c, X_R8, b->arg_count);
        x_sub32_rr(c, X_R8, X_RSI);
        tb_bind(c, up_pl);
        x_movdqu_mr(c, X_RDI, 0, 0);
        x_add64_ri(c, X_RDI, 16);
        x_sub32_ri(c, X_R8, 1);
        x_jcc(c, X_CC_NE, up_pl);
        x_jmp(c, args_ok_lbl);
    }

    /* Stack-overflow / debugger fallback before RSP subtraction */
    tb_bind(c, stk_ovf_lbl);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    x_jmp_reg(c, X_RAX);

    /* Dedicated Direct Self-Recursion Entry & Lazy-State Materializer */
    if (cu->has_self_fast_entry && cu->self_fast_entry_lbl >= 0) {
        int32_t self_ovf_lbl = tb_new_label(c);
        x_align_code_nop(c, 15u);
        tb_bind(c, cu->self_fast_entry_lbl);
        x_arch_entry(c);
#ifdef QJS_DEBUGGER
        {
            int32_t s_dok = tb_new_label(c);
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
            x_jcc(c, X_CC_E, s_dok);
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
            x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, eval_top), 0);
            x_jcc(c, X_CC_NE, self_ovf_lbl);
            x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
            x_jcc(c, X_CC_E, s_dok);
            x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
            x_jcc(c, X_CC_NE, self_ovf_lbl);
            tb_bind(c, s_dok);
        }
#endif
        x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
        x_lea(c, X_RDI, X_RSP, -stk_margin);
        x_cmp64_rm(c, X_RDI, X_RAX, offsetof(JSRuntime, stack_limit));
        x_jcc(c, X_CC_B, self_ovf_lbl);
        x_cmp32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
        x_jcc(c, X_CC_LE, self_ovf_lbl);
        x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);

        x_sub64_ri(c, X_RSP, fold_sub);
        x_mov_rr(c, X_RDI, X_RBX);
        x_lea(c, X_RBX, X_RSP, cst_off);
        x_mov_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
        x_mov_mr(c, X_RBX, 168, X_R14);
        x_mov_mr(c, X_RBX, 176, X_R15);
        x_mov_mr(c, X_RBX, 184, X_RDI);
        x_mov_mr(c, X_RBX, 192, X_RCX);

        x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitState, func_obj));
        x_mov_mr(c, X_RBX, offsetof(TJitState, func_obj), X_RAX);
        x_mov_mi32(c, X_RBX, offsetof(TJitState, func_obj) + 8, JS_TAG_OBJECT);
        if (b->closure_var_count > 0) {
            x_mov_rm(c, X_RAX, X_RDI, offsetof(TJitState, var_refs));
            x_mov_mr(c, X_RBX, offsetof(TJitState, var_refs), X_RAX);
        }

        x_mov_rr(c, X_R13, X_RSP);
        if (b->var_count > 0) {
            x_lea(c, X_R14, X_RSP, var_off);
            tjit_emit_load_undef_xmm0(c);
            for (int k = 0; k < b->var_count; k++)
                x_movdqu_mr(c, X_R14, k * 16, 0);
        }
        x_mov_rr(c, X_R15, X_R9);

        if (cu->use_thin_self_st) {
            x_mov_rr(c, X_RAX, X_RSP);
            x_alu64_ri(c, 6, X_RAX, -1);
            x_mov_mr(c, X_RBX, 208, X_RAX);
            x_mov_mi32(c, X_RBX, offsetof(TJitState, ctx), 0);
            x_mov_mr(c, X_RBX, offsetof(TJitState, arg_buf), X_R15);
            x_mov32_mi32(c, X_RBX, 160, (int32_t)(uint16_t)cst_off);
            x_or32_ri(c, X_RDX, TJIT_CALL_MODE_THIN_SELF);
            x_mov32_mr(c, X_RBX, 164, X_RDX);
            if (b->cpool_count > 0) {
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)b);
                x_mov_mr(c, X_RBX, offsetof(TJitState, b), X_RAX);
            }
        } else {
            if (b->var_count == 0)
                x_lea(c, X_R14, X_RSP, var_off);
            x_mov32_mi32(c, X_RBX, 160, (int32_t)b->arg_count);
            x_mov32_mr(c, X_RBX, 164, X_RDX);
            x_mov_rr(c, X_RAX, X_RSP);
            x_alu64_ri(c, 6, X_RAX, -1);
            x_mov_mr(c, X_RBX, 208, X_RAX);
            x_mov_mr(c, X_RBX, offsetof(TJitState, ctx), X_R12);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)b);
            x_mov_mr(c, X_RBX, offsetof(TJitState, b), X_RAX);
            x_mov_mr(c, X_RBX, offsetof(TJitState, var_buf), X_R14);
            x_mov_mr(c, X_RBX, offsetof(TJitState, arg_buf), X_R15);
            x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
            x_mov_mr(c, X_RBX, offsetof(TJitState, stack_buf), X_R13);
            if (b->cpool_count > 0) {
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)b->cpool);
                x_mov_mr(c, X_RBX, offsetof(TJitState, cpool), X_RAX);
            } else {
                x_mov_mi32(c, X_RBX, offsetof(TJitState, cpool), 0);
            }
            if (b->closure_var_count == 0)
                x_mov_mi32(c, X_RBX, offsetof(TJitState, var_refs), 0);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, this_obj), 0);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, this_obj) + 8, JS_TAG_UNDEFINED);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, new_target), 0);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
            x_mov_mr(c, X_RBX, offsetof(TJitState, argv), X_R15);
            x_mov32_mi32(c, X_RBX, offsetof(TJitState, argc), (int32_t)b->arg_count);
            x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), 0);
        }
        x_jmp(c, cu->body_start_lbl);

        tb_bind(c, self_ovf_lbl);
        if (cu->thin_mat_lbl >= 0)
            x_call_lbl(c, cu->thin_mat_lbl);
        x_mov_rm(c, X_R10, X_RBX, offsetof(TJitState, func_obj));
        x_mov_mi32(c, X_R9, -8, JS_TAG_OBJECT);
        x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)b);
        x_mov_rm(c, X_R8, X_R11, offsetof(JSFunctionBytecode, tjit_code));
        x_mov_ri32(c, X_RSI, (int32_t)b->arg_count);
        x_or32_ri(c, X_RDX, 4);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
        x_jmp_reg(c, X_RAX);

        if (cu->thin_mat_lbl >= 0) {
            int32_t tm_done = tb_new_label(c);
            tb_bind(c, cu->thin_mat_lbl);
            x_cmp64_mi32(c, X_RBX, offsetof(TJitState, ctx), 0);
            x_jcc(c, X_CC_NE, tm_done);
            x_push(c, X_RAX);
            x_mov_mr(c, X_RBX, offsetof(TJitState, ctx), X_R12);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)b);
            x_mov_mr(c, X_RBX, offsetof(TJitState, b), X_RAX);
            if (b->var_count > 0) {
                x_mov_mr(c, X_RBX, offsetof(TJitState, var_buf), X_R14);
            } else {
                x_lea(c, X_RAX, X_RBX, -cst_off + var_off);
                x_mov_mr(c, X_RBX, offsetof(TJitState, var_buf), X_RAX);
                x_mov_mr(c, X_RBX, 168, X_R14);
            }
            x_mov_mr(c, X_RBX, offsetof(TJitState, arg_buf), X_R15);
            x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
            x_lea(c, X_RAX, X_RBX, -cst_off);
            x_mov_mr(c, X_RBX, offsetof(TJitState, stack_buf), X_RAX);
            x_alu64_ri(c, 6, X_RAX, -1);
            x_mov_mr(c, X_RBX, 208, X_RAX);
            if (b->cpool_count > 0) {
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)b->cpool);
                x_mov_mr(c, X_RBX, offsetof(TJitState, cpool), X_RAX);
            } else {
                x_mov_mi32(c, X_RBX, offsetof(TJitState, cpool), 0);
            }
            if (b->closure_var_count == 0)
                x_mov_mi32(c, X_RBX, offsetof(TJitState, var_refs), 0);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, this_obj), 0);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, this_obj) + 8, JS_TAG_UNDEFINED);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, new_target), 0);
            x_mov_mi32(c, X_RBX, (int32_t)offsetof(TJitState, new_target) + 8, JS_TAG_UNDEFINED);
            x_mov_mr(c, X_RBX, offsetof(TJitState, argv), X_R15);
            x_mov32_mi32(c, X_RBX, offsetof(TJitState, argc), (int32_t)b->arg_count);
            x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), 0);
            x_mov32_mi32(c, X_RBX, 160, (int32_t)b->arg_count);
            x_movzx8_rm(c, X_RAX, X_RBX, 164);
            x_and32_ri(c, X_RAX, ~TJIT_CALL_MODE_THIN_SELF);
            x_mov32_mr(c, X_RBX, 164, X_RAX);
            x_pop(c, X_RAX);
            tb_bind(c, tm_done);
            x_ret(c);
        }

        if (cu->self_tco_lbl >= 0) {
            int32_t tco_call_fb = tb_new_label(c);
            int32_t tco_irq_lbl = tb_new_label(c);
            tb_bind(c, cu->self_tco_lbl);
#ifdef QJS_DEBUGGER
            x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_cmp64_mi32(c, X_RAX, offsetof(JSRuntime, debugger), 0);
            x_jcc(c, X_CC_NE, tco_call_fb);
#endif
            x_lea(c, X_RAX, X_RSP, cst_off);
            x_cmp64_rr(c, X_RBX, X_RAX);
            x_jcc(c, X_CC_NE, tco_call_fb);
            x_mov_rr(c, X_RAX, X_RSP);
            x_alu64_ri(c, 6, X_RAX, -1);
            x_cmp64_rm(c, X_RAX, X_RBX, 208);
            x_jcc(c, X_CC_NE, tco_call_fb);
            x_cmp64_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
            x_jcc(c, X_CC_NE, tco_call_fb);
            if (cu->use_thin_self_st) {
                int32_t tco_mode_ok = tb_new_label(c);
                x_test32_mi(c, X_RBX, 164, TJIT_CALL_MODE_THIN_SELF);
                x_jcc(c, X_CC_NE, tco_mode_ok);
                x_cmp64_mi32(c, X_RBX, offsetof(TJitState, ctx), 0);
                x_jcc(c, X_CC_E, tco_call_fb);
                x_cmp32_mi(c, X_RBX, 160, (int32_t)b->arg_count);
                x_jcc(c, X_CC_NE, tco_call_fb);
                x_movzx8_rm(c, X_RAX, X_RBX, 164);
                x_and32_ri(c, X_RAX, ~2);
                x_cmp32_ri(c, X_RAX, 4);
                x_jcc(c, X_CC_NE, tco_call_fb);
                tb_bind(c, tco_mode_ok);
            } else {
                x_cmp32_mi(c, X_RBX, 160, (int32_t)b->arg_count);
                x_jcc(c, X_CC_NE, tco_call_fb);
                x_movzx8_rm(c, X_RAX, X_RBX, 164);
                x_and32_ri(c, X_RAX, ~2);
                x_cmp32_ri(c, X_RAX, 4);
                x_jcc(c, X_CC_NE, tco_call_fb);
            }
            if (b->arg_count > 0) {
                x_mov32_rm(c, X_RAX, X_R15, 8);
                x_or32_rm(c, X_RAX, X_R9, 8);
                for (int k = 1; k < b->arg_count; k++) {
                    x_or32_rm(c, X_RAX, X_R15, k * 16 + 8);
                    x_or32_rm(c, X_RAX, X_R9, k * 16 + 8);
                }
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_S, tco_call_fb);
            }
            x_cmp32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
            x_jcc(c, X_CC_LE, tco_irq_lbl);
            x_sub32_mi(c, X_R12, offsetof(JSContext, interrupt_counter), 1);
            for (int k = 0; k < b->arg_count; k++) {
                x_movdqu_rm(c, 0, X_R9, k * 16);
                x_movdqu_mr(c, X_R15, k * 16, 0);
            }
            x_mov_rr(c, X_R13, X_RSP);
            x_jmp(c, cu->body_start_lbl);

            tb_bind(c, tco_irq_lbl);
            for (int k = 0; k < b->arg_count; k++) {
                x_movdqu_rm(c, 0, X_R9, k * 16);
                x_movdqu_mr(c, X_R15, k * 16, 0);
            }
            x_mov_rr(c, X_R13, X_RSP);
            x_mov_rr(c, X_RDI, X_RBX);
            x_mov_rr(c, X_RSI, X_R12);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_tco_poll_interrupts);
            x_call_c_reg(c, X_RAX);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
            x_jmp(c, cu->body_start_lbl);

            tb_bind(c, tco_call_fb);
            x_call_lbl(c, cu->self_fast_entry_lbl);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_NE, cu->tc.exit_exception_lbl);
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
            x_jmp(c, cu->fast_ret_dispatch_lbl);
        }
    }

    /* Direct Register-Return Fast Epilogue Dispatch (skips st->result/sp/exit_kind/clean-drain round-trip!) */
    if (can_fast_ep && cu->fast_ret_dispatch_lbl >= 0) {
        int32_t fr_not_fold = tb_new_label(c);
        int32_t fr_spill_ep = tb_new_label(c);
        int32_t fr_commit_r9 = tb_new_label(c);
        tb_bind(c, cu->fast_ret_dispatch_lbl);
        cu->fast_ret_dispatch_lbl = -1;
        x_lea(c, X_RCX, X_RSP, cst_off);
        x_cmp64_rr(c, X_RBX, X_RCX);
        x_jcc(c, X_CC_NE, fr_not_fold);
        x_mov_rr(c, X_RCX, X_RSP);
        x_alu64_ri(c, 6, X_RCX, -1);
        x_cmp64_rm(c, X_RCX, X_RBX, 208);
        x_jcc(c, X_CC_NE, fr_not_fold);
        x_cmp64_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
        x_jcc(c, X_CC_NE, fr_spill_ep);
        if (!no_ref_locs && b->var_count > 0) {
            if (b->var_count <= 8) {
                x_mov32_rm(c, X_RCX, X_R14, 8);
                for (int k = 1; k < b->var_count; k++)
                    x_or32_rm(c, X_RCX, X_R14, k * 16 + 8);
                x_test32_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_S, fr_spill_ep);
            } else {
                x_jmp(c, fr_spill_ep);
            }
        }
        x_movzx8_rm(c, X_RCX, X_RBX, 164);
        if (cu->has_self_fast_entry && cu->use_thin_self_st) {
            int32_t fr_not_thin = tb_new_label(c);
            int32_t fr_thin_ok = tb_new_label(c);
            x_cmp32_ri(c, X_RCX, TJIT_CALL_MODE_THIN_SELF | 6);
            x_jcc(c, X_CC_E, fr_thin_ok);
            x_cmp32_ri(c, X_RCX, TJIT_CALL_MODE_THIN_SELF | 4);
            x_jcc(c, X_CC_NE, fr_not_thin);
            if (b->arg_count > 0) {
                x_mov32_rm(c, X_RSI, X_R15, 8);
                for (int k = 1; k < b->arg_count; k++)
                    x_or32_rm(c, X_RSI, X_R15, k * 16 + 8);
                x_test32_rr(c, X_RSI, X_RSI);
                x_jcc(c, X_CC_S, fr_spill_ep);
            }
            tb_bind(c, fr_thin_ok);
            x_store_jsval(c, X_R15, -16, X_RAX, X_RDX);
            x_mov_rr(c, X_R13, X_R15);
            x_mov_mi32(c, X_RBX, 208, 0);
            if (b->var_count > 0)
                x_mov_rm(c, X_R14, X_RBX, 168);
            x_mov_rm(c, X_R15, X_RBX, 176);
            x_mov_rm(c, X_RBX, X_RBX, 184);
            x_add64_ri(c, X_RSP, fold_sub);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_ret(c);
            tb_bind(c, fr_not_thin);
        }
        if (!cu->has_arg_mut) {
            x_cmp32_ri(c, X_RCX, 6);
            x_jcc(c, X_CC_E, fr_commit_r9);
        }
        if (cu->has_self_fast_entry && !cu->use_thin_self_st) {
            int32_t fr_not_s4 = tb_new_label(c);
            x_cmp32_ri(c, X_RCX, 4);
            x_jcc(c, X_CC_NE, fr_not_s4);
            if (b->arg_count > 0) {
                x_mov32_rm(c, X_RSI, X_R15, 8);
                for (int k = 1; k < b->arg_count; k++)
                    x_or32_rm(c, X_RSI, X_R15, k * 16 + 8);
                x_test32_rr(c, X_RSI, X_RSI);
                x_jcc(c, X_CC_S, fr_spill_ep);
            }
            x_jmp(c, fr_commit_r9);
            tb_bind(c, fr_not_s4);
        }
        x_jmp(c, fr_spill_ep);

        tb_bind(c, fr_commit_r9);
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
        x_store_jsval(c, X_R9, -16, X_RAX, X_RDX);
        x_mov_rr(c, X_R13, X_R9);
        x_mov_mi32(c, X_RBX, 208, 0);
        if (cu->max_inl_slots > 0)
            x_mov_rm(c, X_RBP, X_RBX, 200);
        x_mov_rm(c, X_R14, X_RBX, 168);
        x_mov_rm(c, X_R15, X_RBX, 176);
        x_mov_rm(c, X_RBX, X_RBX, 184);
        x_add64_ri(c, X_RSP, fold_sub);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, fr_spill_ep);
        if (cu->thin_mat_lbl >= 0)
            x_call_lbl(c, cu->thin_mat_lbl);
        x_store_jsval(c, X_RBX, offsetof(TJitState, result), X_RAX, X_RDX);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
        x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jmp(c, cu->folded_epilogue_lbl);

        tb_bind(c, fr_not_fold);
        x_store_jsval(c, X_RBX, offsetof(TJitState, result), X_RAX, X_RDX);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
        x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jmp(c, cu->tc.exit_return_lbl);
    }

    /* M3 & S1/S4: Fast Inline Folded Epilogue routing RC == 1 / overflow directly to folded_shared_epilogue_stub */
    tb_bind(c, cu->folded_epilogue_lbl);
    if (!can_fast_ep) {
        if (cu->max_inl_slots > 0)
            x_mov_rm(c, X_RBP, X_RBX, 200);
        x_mov_ri32(c, X_RCX, fold_sub);
        x_jmp_stub(c, jrt, sh_ep);
    } else {
        uint8_t *rec_st = (cu->tier >= 2) ? tjit_ensure_recycle_rc1_obj_stub(jrt) : NULL;
        if (rec_st && !tjit_ptr_in_arena_res(jrt, rec_st))
            rec_st = NULL;

        int32_t go_tail = tb_new_label(c);
        int32_t arg_done = tb_new_label(c);
        int32_t th_done = tb_new_label(c);
        int32_t fn_done = tb_new_label(c);
        int32_t commit_nom = tb_new_label(c);
        int32_t commit_m = tb_new_label(c);
        int32_t ret_done = tb_new_label(c);
        int32_t loc_rc1 = (!no_ref_locs && b->var_count > 0 && rec_st) ? tb_new_label(c) : -1;
        int32_t loc_nx = (!no_ref_locs && b->var_count > 0) ? tb_new_label(c) : -1;
        int32_t arg_rc1 = rec_st ? tb_new_label(c) : -1;
        int32_t arg_nx = tb_new_label(c);
        int32_t th_rc1 = rec_st ? tb_new_label(c) : -1;
        int32_t fn_rc1 = rec_st ? tb_new_label(c) : -1;

        x_cmp32_mi(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jcc(c, X_CC_NE, go_tail);
        if (need_vrefs) {
            int32_t sf_ok = tb_new_label(c);
            x_mov_rm(c, X_RDI, X_RBX, offsetof(TJitState, sf));
            x_test64_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_E, sf_ok);
            x_mov_rm(c, X_RDI, X_RDI, offsetof(JSStackFrame, var_refs));
            x_test64_rr(c, X_RDI, X_RDI);
            x_jcc(c, X_CC_E, sf_ok);
            for (int k = 0; k < b->var_ref_count; k++) {
                x_cmp64_mi32(c, X_RDI, k * 8, 0);
                x_jcc(c, X_CC_NE, go_tail);
            }
            tb_bind(c, sf_ok);
        }

        if (b->arg_count > 0 && cu->has_arg_mut) {
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
            x_cmp64_rr(c, X_R15, X_R9);
            x_jcc(c, X_CC_NE, go_tail);
        }

        if (!no_ref_locs && b->var_count > 0) {
            int32_t loc_done = tb_new_label(c);
            int32_t loc_lp = tb_new_label(c);
            int32_t loc_one = tb_new_label(c);
            if (b->var_count <= 8) {
                x_mov32_rm(c, X_RAX, X_R14, 8);
                for (int k = 1; k < b->var_count; k++)
                    x_or32_rm(c, X_RAX, X_R14, k * 16 + 8);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NS, loc_done);
            }
            x_mov_rr(c, X_RSI, X_R14);
            x_mov_ri32(c, X_RDX, b->var_count);
            tb_bind(c, loc_lp);
            if (b->var_count >= 2) {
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
            }
            tb_bind(c, loc_one);
            x_mov32_rm(c, X_RCX, X_RSI, 8);
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_NS, loc_nx);
            x_mov_rm(c, X_RAX, X_RSI, 0);
            {
                const TJitBitfieldLayout *bf_ep = tjit_bf_layout();
                int32_t do_sub = tb_new_label(c);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
                x_jcc(c, X_CC_L, loc_rc1 >= 0 ? loc_rc1 : go_tail);
                x_jcc(c, X_CC_G, do_sub);
                x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, do_sub);
                x_test8_mi(c, X_RAX, (int32_t)bf_ep->obj_tflags1_off, bf_ep->obj_tflags1_mask);
                x_jcc(c, X_CC_NE, go_tail);
                tb_bind(c, do_sub);
            }
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_mov_mi32(c, X_RSI, 8, 0);
            tb_bind(c, loc_nx);
            x_add64_ri(c, X_RSI, 16);
            x_sub32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_NE, loc_lp);
            tb_bind(c, loc_done);
        }

        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
        x_movzx8_rm(c, X_RDX, X_RBX, 164);
        x_cmp32_ri(c, X_RDX, 6);
        x_jcc(c, X_CC_E, commit_nom);
        x_cmp32_ri(c, X_RDX, 15);
        x_jcc(c, X_CC_E, commit_m);

        x_test32_ri(c, X_RDX, 2);
        x_jcc(c, X_CC_NE, arg_done);
        {
            int32_t arg_lp = tb_new_label(c);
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
            x_jcc(c, X_CC_LE, arg_rc1 >= 0 ? arg_rc1 : go_tail);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_mov_mi32(c, X_RSI, 8, 0);
            tb_bind(c, arg_nx);
            x_add64_ri(c, X_RSI, 16);
            x_sub32_ri(c, X_RDX, 1);
            x_jcc(c, X_CC_NE, arg_lp);
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
        }
        tb_bind(c, arg_done);
        x_movzx8_rm(c, X_RDX, X_RBX, 164);

        x_test32_ri(c, X_RDX, 1);
        x_jcc(c, X_CC_E, th_done);
        x_test32_ri(c, X_RDX, 8);
        x_jcc(c, X_CC_NE, th_done);
        x_mov32_rm(c, X_RCX, X_R9, -24);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_NS, th_done);
        x_mov_rm(c, X_RAX, X_R9, -32);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, th_rc1 >= 0 ? th_rc1 : go_tail);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_mov_mi32(c, X_R9, -24, 0);
        tb_bind(c, th_done);

        x_test32_ri(c, X_RDX, 4);
        x_jcc(c, X_CC_NE, fn_done);
        x_mov32_rm(c, X_RCX, X_R9, -8);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_NS, fn_done);
        x_mov_rm(c, X_RAX, X_R9, -16);
        x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, fn_rc1 >= 0 ? fn_rc1 : go_tail);
        x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
        x_mov_mi32(c, X_R9, -8, 0);
        tb_bind(c, fn_done);

        x_test32_ri(c, X_RDX, 1);
        x_jcc(c, X_CC_NE, commit_m);

        tb_bind(c, commit_nom);
        x_load_jsval(c, X_RAX, X_RCX, X_RBX, offsetof(TJitState, result));
        x_store_jsval(c, X_R9, -16, X_RAX, X_RCX);
        x_mov_rr(c, X_R13, X_R9);
        x_jmp(c, ret_done);

        tb_bind(c, commit_m);
        x_load_jsval(c, X_RAX, X_RCX, X_RBX, offsetof(TJitState, result));
        x_store_jsval(c, X_R9, -32, X_RAX, X_RCX);
        x_lea(c, X_R13, X_R9, -16);

        tb_bind(c, ret_done);
        {
            int32_t sf_u_dn = tb_new_label(c);
            x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, sf));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, sf_u_dn);
            x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSStackFrame, prev_frame));
            x_mov_mr(c, X_RDI, offsetof(JSRuntime, current_stack_frame), X_RAX);
            tb_bind(c, sf_u_dn);
        }
        x_mov_mi32(c, X_RBX, 208, 0);
        if (cu->max_inl_slots > 0)
            x_mov_rm(c, X_RBP, X_RBX, 200);
        x_mov_rm(c, X_R14, X_RBX, 168);
        x_mov_rm(c, X_R15, X_RBX, 176);
        x_mov_rm(c, X_RBX, X_RBX, 184);
        x_add64_ri(c, X_RSP, fold_sub);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        if (loc_rc1 >= 0) {
            tb_bind(c, loc_rc1);
            x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, go_tail);
            x_mov_rr(c, X_RDI, X_R12);
            x_call_stub(c, jrt, rec_st);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, go_tail);
            x_mov_mi32(c, X_RSI, 8, 0);
            x_jmp(c, loc_nx);
        }
        if (arg_rc1 >= 0) {
            tb_bind(c, arg_rc1);
            x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, go_tail);
            x_mov_rr(c, X_RDI, X_R12);
            x_call_stub(c, jrt, rec_st);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, go_tail);
            x_mov_mi32(c, X_RSI, 8, 0);
            x_jmp(c, arg_nx);
        }
        if (th_rc1 >= 0) {
            tb_bind(c, th_rc1);
            x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, go_tail);
            x_mov_rr(c, X_RDI, X_R12);
            x_call_stub(c, jrt, rec_st);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, go_tail);
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
            x_mov_mi32(c, X_R9, -24, 0);
            x_movzx8_rm(c, X_RDX, X_RBX, 164);
            x_jmp(c, th_done);
        }
        if (fn_rc1 >= 0) {
            tb_bind(c, fn_rc1);
            x_cmp32_ri(c, X_RCX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, go_tail);
            x_mov_rr(c, X_RDI, X_R12);
            x_call_stub(c, jrt, rec_st);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, go_tail);
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, argv));
            x_mov_mi32(c, X_R9, -8, 0);
            x_movzx8_rm(c, X_RDX, X_RBX, 164);
            x_jmp(c, fn_done);
        }

        tb_bind(c, go_tail);
        if (cu->max_inl_slots > 0)
            x_mov_rm(c, X_RBP, X_RBX, 200);
        x_mov_ri32(c, X_RCX, fold_sub);
        x_jmp_stub(c, jrt, sh_ep);
    }
}

static int tc_finalize_and_publish_code(TJitCompileCtx *cu)
{
    JSContext *ctx = cu->ctx;
    JSRuntime *rt = cu->rt;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    const int pre_eff_stk = tc_calc_eff_max_stk(cu);
    const int pre_no_ref = tc_prove_no_ref_locals(cu);
    tc_try_emit_folded_direct_frame(cu, pre_eff_stk, pre_no_ref);
    if (cu->fast_ret_dispatch_lbl >= 0) {
        tb_bind(c, cu->fast_ret_dispatch_lbl);
        if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] >= 0)
            x_call_lbl(c, cu->thin_mat_lbl);
        x_store_jsval(c, X_RBX, offsetof(TJitState, result), X_RAX, X_RDX);
        x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
        x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_RETURN);
        x_jmp(c, cu->exit_return_clean_lbl);
        cu->fast_ret_dispatch_lbl = -1;
    }
    int32_t osr_hdr_lbls[32];
    uint32_t osr_hdr_pcs[32];
    uint32_t osr_hdr_shim_cnt = 0;
    tc_emit_cold_slow_tail(&cu->tc, c, jrt, b, bc_len, cu->is_coro, cu->elide_rest_loc,
                           cu->max_inl_slots, cu->has_catch_op, cu->exit_return_clean_lbl,
                           cu->frame_rsp_sub, cu->has_folded_entry, cu->folded_cst_off,
                           cu->folded_sub, cu->folded_epilogue_lbl, cu->thin_mat_lbl,
                           cu->has_loop_backedge, cu->force_no_spec, &cu->dfg, cu->inl_plans,
                           osr_hdr_pcs, osr_hdr_lbls, &osr_hdr_shim_cnt);
    int32_t osr_tramp_lbl = -1;
    if (!cu->is_coro && (cu->has_loop_backedge || cu->force_no_spec) && cu->elide_rest_loc < 0 &&
        cu->elide_args_loc < 0) {
        osr_tramp_lbl = tb_new_label(c);
        tb_bind(c, osr_tramp_lbl);
        x_arch_entry(c);
        x_push(c, X_RBP);
        x_mov_rr(c, X_RBP, X_RSP);
        x_push(c, X_RBX);
        x_push(c, X_R12);
        x_push(c, X_R13);
        x_push(c, X_R14);
        x_push(c, X_R15);
        x_sub64_ri(c, X_RSP, cu->frame_rsp_sub);
        if (cu->max_inl_slots > 0)
            x_mov_mi32(c, X_RBP, -64, 0);
        x_mov_rr(c, X_RBX, X_RDI);
        x_mov_rm(c, X_R12, X_RBX, offsetof(TJitState, ctx));
        x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, sp));
        x_mov_rm(c, X_R14, X_RBX, offsetof(TJitState, var_buf));
        x_mov_rm(c, X_R15, X_RBX, offsetof(TJitState, arg_buf));
        x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, pc));
        x_jmp_reg(c, X_RAX);
    }

    if (!tb_link(c))
        return 0;

    uint16_t uninit_pic_cnt = 0;
    uint16_t poly_pic_init_cnt = 0;
#ifdef QJS_PROPERTY_IC
    const int allow_t2 = (b->func_kind == JS_FUNC_NORMAL || b->func_kind == JS_FUNC_GENERATOR);
    const uint32_t max_t2_bc = cu->is_coro ? 12288u : 6144u;
    if (cu->tier == 1 && allow_t2 && bc_len <= max_t2_bc && ctx->rt->property_ic_mode == 1 &&
        b->property_ic != JS_IC_DISABLED) {
        if (js_property_ic_is_ptr(b->property_ic)) {
            const JSPropertyIC *pic_end = b->property_ic;
            for (uint32_t mi = 0; mi < pic_end->site_count; mi++) {
                const JSPropertyICSite *ms = &pic_end->sites[mi];
                if (!ms->megamorphic) {
                    if (ms->count == 0 && uninit_pic_cnt < 0xffffu)
                        uninit_pic_cnt++;
                    else if (ms->count >= 2 && ms->count <= 15 && poly_pic_init_cnt < 0xffffu)
                        poly_pic_init_cnt++;
                }
            }
        } else {
            uninit_pic_cnt = 1;
        }
        if (!cu->has_loop_backedge && bc_len > ((cu->call_ic_cnt >= 4u) ? 2560u : 1536u))
            uninit_pic_cnt = 0;
        if (cu->has_loop_backedge && bc_len > 4096)
            uninit_pic_cnt = 0;
        if (!cu->has_loop_backedge && uninit_pic_cnt < 2u && bc_len > 16u)
            uninit_pic_cnt = 0;
    }
#endif
    const uint32_t loop_dfg_cap = 4608u;
    const uint32_t loop_poly_cap = 4608u;
    int track_poly_growth =
        (cu->tier == 1 && allow_t2 && cu->has_loop_backedge && bc_len <= loop_poly_cap &&
         ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED);
    int pure_mono_leaf_640 = (bc_len <= 640u && cu->call_ic_cnt <= 1u && cu->ctor_ic_cnt == 0 &&
                              uninit_pic_cnt <= 1u && poly_pic_init_cnt == 0);
    int dfg_t2_cand =
        (cu->tier == 1 && allow_t2 && !cu->is_coro &&
         (bc_len <= 576u || pure_mono_leaf_640 ||
          (cu->has_loop_backedge && cu->dfg.has_loop_arith && bc_len <= loop_dfg_cap)) &&
         cu->dfg.valid && cu->dfg.has_t2_cand);
    int dfg_loop_arith = (dfg_t2_cand && cu->dfg.has_loop_arith);
    int base_t2_cand =
        (cu->call_ic_cnt > 0 || cu->ctor_ic_cnt > 0 || uninit_pic_cnt > 0 || track_poly_growth);
    uint32_t init_t2_cd = 0u;
    if (cu->tier == 1 && allow_t2 && bc_len <= max_t2_bc && (base_t2_cand || dfg_t2_cand)) {
        if (!base_t2_cand) {
            init_t2_cd = (bc_len > 320u) ? (cu->has_loop_backedge ? 64u : 128u)
                                         : (cu->has_loop_backedge ? 48u : 64u);
        } else {
            init_t2_cd =
                (cu->is_coro && bc_len <= 96u)
                    ? 220u
                    : (cu->is_coro ? 24u
                                   : (cu->has_loop_backedge
                                          ? 6u
                                          : ((uninit_pic_cnt >= 2u || cu->ctor_ic_cnt > 0)
                                                 ? 20u
                                                 : (uninit_pic_cnt > 0
                                                        ? 128u
                                                        : (cu->call_ic_cnt > 0 ? 96u : 48u)))));
        }
        if (cu->self_call_site_cnt > 0u && !cu->is_coro && init_t2_cd > 8u)
            init_t2_cd = 8u;
        if (!jrt->threshold_custom && jrt->compiled_funcs >= 160u && !cu->has_loop_backedge &&
            cu->self_call_site_cnt == 0u && init_t2_cd < 128u)
            init_t2_cd = 128u;
    }
    uint8_t *rx = tjit_arena_publish_buf_ex(jrt, c, init_t2_cd > 0);
    if (!rx)
        return 0;

    cu->jc->entry = rx;
    cu->jc->tier = (uint8_t)cu->tier;
    cu->jc->call_ic_cnt = cu->call_ic_cnt;
    cu->jc->uninit_pic_cnt = uninit_pic_cnt;
    cu->jc->poly_pic_init_cnt = poly_pic_init_cnt;
    if (cu->tier >= 2 && cu->ctor_ic_cnt == 0 && cu->prev_jc && cu->prev_jc->ctor_ic_cnt > 0) {
        cu->jc->ctor_ic_cnt = cu->prev_jc->ctor_ic_cnt;
        cu->jc->ctor_ic_base = cu->prev_jc->ctor_ic_base;
    } else {
        cu->jc->ctor_ic_cnt = cu->ctor_ic_cnt;
        cu->jc->ctor_ic_base = cu->ctor_ic_base;
    }
    cu->jc->call_ic_base = cu->call_ic_base;
    cu->jc->tier2_countdown = init_t2_cd;
    cu->jc->next_retired = NULL;
    cu->jc->code_size = c->len;
    cu->jc->bytecode_len = bc_len;
    cu->jc->flags = (cu->has_loop_backedge ? TJIT_FLAG_HAS_LOOP : 0) |
                    (cu->has_fclosure ? TJIT_FLAG_HAS_FCLOSURE : 0) |
                    (!cu->has_arg_mut ? TJIT_FLAG_NO_PUT_ARG : 0) |
                    (cu->force_no_spec ? TJIT_FLAG_NO_SPEC : 0) |
                    (dfg_t2_cand ? TJIT_FLAG_DFG_T2_CAND : 0) |
                    (dfg_loop_arith ? TJIT_FLAG_DFG_LOOP_ARITH : 0);
    cu->jc->bailout_streak = 0;
    cu->jc->disabled = 0;
    cu->jc->obj_site_cnt = (uint16_t)cu->obj_plan_cnt;
    cu->jc->resume_cnt = 0;
    cu->jc->resume_tab = NULL;
    cu->jc->last_resume_pc_off = UINT32_MAX;
    cu->jc->last_resume_code_off = 0;
    cu->jc->owner_bc = (void *)b;
    cu->jc->folded_entry_off =
        (cu->has_folded_entry && cu->folded_entry_lbl >= 0 && c->labels[cu->folded_entry_lbl] > 0)
            ? (uint32_t)c->labels[cu->folded_entry_lbl]
            : 0u;
    cu->jc->body_entry_off = (cu->body_start_lbl >= 0 && c->labels[cu->body_start_lbl] > 0 &&
                              c->labels[cu->body_start_lbl] <= 65535)
                                 ? (uint16_t)c->labels[cu->body_start_lbl]
                                 : 0u;
    cu->jc->folded_bkt = (cu->jc->body_entry_off > 0u) ? cu->folded_bkt : 0u;
    cu->jc->osr_entry_off = (osr_tramp_lbl >= 0 && c->labels[osr_tramp_lbl] >= 0)
                                ? (uint32_t)c->labels[osr_tramp_lbl]
                                : 0u;
    cu->jc->coro_fn_shape = NULL;
    cu->jc->coro_inst_proto = NULL;
    cu->jc->coro_inst_shape = NULL;
    cu->jc->coro_proto_slot = 0;
    if (cu->is_coro && cu->resume_cnt > 0 && cu->resume_cnt <= 65535u) {
        TJitResumeEntry *rtab = (TJitResumeEntry *)malloc(cu->resume_cnt * sizeof(TJitResumeEntry));
        if (!rtab) {
            return 0;
        }
        for (uint32_t ri = 0; ri < cu->resume_cnt; ri++) {
            rtab[ri].pc_off = cu->resume_pcs[ri];
            rtab[ri].code_off = (uint32_t)c->labels[cu->resume_lbls[ri]];
        }
        for (uint32_t ri = 1; ri < cu->resume_cnt; ri++) {
            TJitResumeEntry key = rtab[ri];
            uint32_t rj = ri;
            while (rj > 0 && rtab[rj - 1].pc_off > key.pc_off) {
                rtab[rj] = rtab[rj - 1];
                rj--;
            }
            rtab[rj] = key;
        }
        uint32_t ucnt = 0;
        for (uint32_t ri = 0; ri < cu->resume_cnt; ri++) {
            if (ucnt == 0 || rtab[ri].pc_off != rtab[ucnt - 1].pc_off)
                rtab[ucnt++] = rtab[ri];
        }
        cu->jc->resume_cnt = (uint16_t)ucnt;
        cu->jc->resume_tab = rtab;
    } else if (!cu->is_coro && cu->jc->osr_entry_off > 0) {
        uint32_t osr_cnt = 0;
        for (int pass_o = 0; pass_o < 2; pass_o++) {
            TJitResumeEntry *rtab = NULL;
            if (pass_o == 1) {
                if (osr_cnt == 0 || osr_cnt > 65535u)
                    break;
                rtab = (TJitResumeEntry *)malloc(osr_cnt * sizeof(TJitResumeEntry));
                if (!rtab)
                    break;
            }
            uint32_t wi = 0;
            for (uint32_t h = 0; h < bc_len; h++) {
                if (cu->force_no_spec ? (cu->tc.pc_labels[h] >= 0)
                                      : ((cu->tc.backedge_tgts[h >> 3] & (1u << (h & 7))) != 0)) {
                    int32_t tlbl = cu->tc.pc_labels[h];
                    for (uint8_t li = 0; li < cu->dfg.loop_cnt; li++)
                        if (cu->dfg.loops[li].hdr_pc == h) {
                            tlbl = cu->dfg.loops[li].orig_hdr_lbl;
                            break;
                        }
                    int has_osr_shim = 0;
                    for (uint32_t oi = 0; oi < osr_hdr_shim_cnt; oi++)
                        if (osr_hdr_pcs[oi] == h) {
                            tlbl = osr_hdr_lbls[oi];
                            has_osr_shim = 1;
                            break;
                        }
                    if (!has_osr_shim && osr_hdr_shim_cnt >= 32u && !cu->force_no_spec &&
                        cu->dfg.valid && cu->dfg.reached[h]) {
                        int need_shim = 0;
                        if (cu->dfg.spec_enabled && cu->dfg.dfg_sh) {
                            for (int s2 = 0; s2 < (int)TJIT_DFG_SH_STRIDE; s2++)
                                if (cu->dfg.dfg_sh[(size_t)h * (size_t)TJIT_DFG_SH_STRIDE +
                                                   (size_t)s2] > 0u)
                                    need_shim = 1;
                        }
                        if (cu->dfg.ktag) {
                            for (int s2 = 0; s2 < (int)TJIT_SC_MAX; s2++) {
                                if (s2 < (int)TJIT_DFG_LOC_MAX
                                        ? (s2 >= b->var_count)
                                        : ((s2 - (int)TJIT_DFG_LOC_MAX) >= b->arg_count))
                                    continue;
                                if (cu->dfg.ktag[(size_t)h * (size_t)TJIT_SC_MAX + (size_t)s2] ==
                                    TJIT_KTAG_F64)
                                    need_shim = 1;
                            }
                        }
                        if (need_shim)
                            continue;
                    }
                    if (tlbl >= 0 && (uint32_t)tlbl < c->label_cnt && c->labels[tlbl] >= 0) {
                        if (rtab) {
                            rtab[wi].pc_off = h;
                            rtab[wi].code_off = (uint32_t)c->labels[tlbl];
                        }
                        wi++;
                    }
                }
            }
            if (pass_o == 0) {
                osr_cnt = wi;
            } else {
                cu->jc->resume_cnt = (uint16_t)wi;
                cu->jc->resume_tab = rtab;
            }
        }
    }
    cu->jc->obj_sites = cu->obj_sites;
    if (cu->tc.inl_call_cnt > 0) {
        TJitInlineCallSite *ic_copy =
            (TJitInlineCallSite *)malloc(cu->tc.inl_call_cnt * sizeof(TJitInlineCallSite));
        if (ic_copy) {
            memcpy(ic_copy, cu->tc.inl_calls, cu->tc.inl_call_cnt * sizeof(TJitInlineCallSite));
            cu->jc->inl_calls = ic_copy;
            cu->jc->inl_call_cnt = cu->tc.inl_call_cnt;
            cu->jc->inl_epoch = jrt->bc_free_epoch;
        }
    }
    if (jrt->perf_map_fp) {
        char fn_buf[128], file_buf[128];
        fn_buf[0] = '\0';
        file_buf[0] = '\0';
        if (b->func_name != JS_ATOM_NULL)
            (void)JS_AtomGetStrRT(rt, fn_buf, (int)sizeof(fn_buf), b->func_name);
        if (b->filename != JS_ATOM_NULL)
            (void)JS_AtomGetStrRT(rt, file_buf, (int)sizeof(file_buf), b->filename);
        fprintf((FILE *)jrt->perf_map_fp, "%llx %x tjit_T%d:%s@%s:%d\n",
                (unsigned long long)(uintptr_t)rx, c->len, cu->tier,
                fn_buf[0] ? fn_buf : "<anonymous>", file_buf[0] ? file_buf : "<eval>", b->line_num);
        fflush((FILE *)jrt->perf_map_fp);
    }
    if (!tjit_ensure_direct_call_stub(jrt) || !tjit_ensure_proto_call_stub(jrt))
        return 0;
#if defined(_WIN32) && defined(__x86_64__)
    if (!tjit_ensure_abi_enter_tramp(jrt))
        return 0;
#endif
    cu->jc->prev_code = NULL;
    cu->jc->next_code = NULL;
    if (cu->obj_sites || cu->is_coro) {
        cu->jc->next_code = jrt->code_list;
        if (jrt->code_list)
            jrt->code_list->prev_code = cu->jc;
        jrt->code_list = cu->jc;
    }
    if (cu->uses_this)
        cu->jc->flags |= TJIT_FLAG_USES_THIS;
    if (cu->is_coro && !cu->has_catch) {
        int has_complex_close = 0;
        for (uint32_t cp0 = 0; cp0 < bc_len;) {
            int cop = bc[cp0];
            int csz = tc_opcode_size(cop);
            if (csz <= 0 || cp0 + (uint32_t)csz > bc_len) {
                has_complex_close = 1;
                break;
            }
            if (cop == OP_yield_star || cop == OP_async_yield_star || cop == OP_using_dispose ||
                cop == OP_using_dispose_async) {
                has_complex_close = 1;
                break;
            }
            cp0 += (uint32_t)csz;
        }
        if (!has_complex_close)
            cu->jc->flags |= TJIT_FLAG_CORO_SIMPLE_CLOSE;
    }
    cu->jc->dcs_lane_idx = 5;
    cu->jc->pcs_lane_idx = 3;
    if (!cu->is_coro && !cu->has_bailout && b->var_count <= 256 && b->stack_size <= 128 &&
        b->arg_count <= 16 && b->var_ref_count <= 32) {
        cu->jc->flags |= TJIT_FLAG_FAST_CALL;
        if (pre_no_ref)
            cu->jc->flags |= TJIT_FLAG_NO_REF_LOCALS;
        if (cu->has_special_obj) {
            cu->jc->flags |= TJIT_FLAG_NEEDS_FULL_STATE;
        } else if (cu->elide_args_loc < 0) {
            const int eff_max_stk = pre_eff_stk;
            int tiny_stk_ok = (eff_max_stk <= 8);
            int compact_stk_ok = (eff_max_stk <= 20 && !(b->stack_size <= 12 && eff_max_stk > 12));
            if (!cu->has_js_call && !cu->has_fclosure && !b->need_home_object && !cu->has_catch &&
                b->var_count <= 8 && b->arg_count <= 8 && b->stack_size <= 20) {
                cu->jc->flags |= TJIT_FLAG_LEAF_SIMPLE | TJIT_FLAG_LEAF_PURE;
                if (!cu->uses_this && cu->inl_plan_cnt == 0 && b->stack_size <= 8 &&
                    b->var_count <= 4)
                    cu->jc->flags |= TJIT_FLAG_TINY_LEAF;
            }
            if (!cu->has_fclosure || (!cu->has_define_class && b->var_ref_count <= 8)) {
                if (cu->has_fclosure)
                    cu->jc->flags |= TJIT_FLAG_LAZY_VREFS;
                if (tiny_stk_ok && b->var_count <= 4 && b->arg_count <= 8) {
                    cu->jc->flags |= TJIT_FLAG_TINY_CALL | TJIT_FLAG_COMPACT_CALL;
                    int use_nr_lane = ((cu->jc->flags & TJIT_FLAG_NO_REF_LOCALS) != 0);
                    cu->jc->dcs_lane_idx =
                        (uint8_t)(use_nr_lane ? (cu->uses_this ? 7 : 6) : (cu->uses_this ? 1 : 0));
                    cu->jc->pcs_lane_idx = (uint8_t)(b->var_count == 0 ? 5 : (use_nr_lane ? 4 : 0));
                } else if (compact_stk_ok && b->var_count <= 16 && b->arg_count <= 8) {
                    cu->jc->flags |= TJIT_FLAG_COMPACT_CALL;
                    cu->jc->dcs_lane_idx = 2;
                    cu->jc->pcs_lane_idx = 1;
                } else if (b->stack_size <= 32 && b->var_count <= 64) {
                    cu->jc->dcs_lane_idx = 3;
                    cu->jc->pcs_lane_idx = 2;
                } else if (cu->has_fclosure) {
                    cu->jc->flags &= ~TJIT_FLAG_LAZY_VREFS;
                }
            } else if (b->var_ref_count <= 8 && b->stack_size <= 20 && b->var_count <= 64) {
                cu->jc->dcs_lane_idx = 4;
            }
            if (!cu->has_arg_mut && !cu->has_op_rest && cu->elide_rest_loc < 0 &&
                !cu->tc.has_mapped_args && cu->tc.aliased_arg_mask == 0 &&
                !cu->tc.has_high_arg_alias) {
                cu->jc->flags |= TJIT_FLAG_BORROW_ARGS;
                if (cu->jc->pcs_lane_idx != 3)
                    cu->jc->flags |= TJIT_FLAG_BORROW_PCS;
                if (cu->jc->dcs_lane_idx != 5 || cu->jc->folded_entry_off > 0u ||
                    cu->jc->folded_bkt > 0u)
                    cu->jc->flags |= TJIT_FLAG_BORROW_DCS;
            }
        }
    }
    tjit_sync_code_call_entries(jrt, cu->jc);
    (void)cu->can_be_leaf_pure;
    jrt->compiled_funcs++;

    return 1;
}

static TJitCode *tjit_compile_function_ex(JSContext *ctx, JSFunctionBytecode *b,
                                          JSVarRef **live_var_refs)
{
    if (b->aot_flags & QBC_AOT_FLAG_TIER2_DIRECT) {
        TJitCode *t2 = tjit_compile_function_tiered(ctx, b, live_var_refs, 2, NULL);
        if (t2)
            return t2;
    }
    return tjit_compile_function_tiered(ctx, b, live_var_refs, 1, NULL);
}

static TJitCode *tjit_compile_function_tiered(JSContext *ctx, JSFunctionBytecode *b,
                                              JSVarRef **live_var_refs, int tier,
                                              const TJitCode *prev_jc)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt || !jrt->enabled)
        return NULL;
    if (unlikely(!tjit_materialize_lazy_noexcept(ctx, b)))
        return NULL;
    if (b->byte_code_len <= 0 || b->byte_code_len > 65536)
        return NULL;
    if (!tjit_ensure_direct_call_stub(jrt) || !tjit_ensure_proto_call_stub(jrt))
        return NULL;
#if defined(_WIN32) && defined(__x86_64__)
    if (!tjit_ensure_abi_enter_tramp(jrt))
        return NULL;
#endif
    const int force_no_spec =
        (tier == 3) || (prev_jc != NULL && (prev_jc->flags & TJIT_FLAG_NO_SPEC) != 0);
    if (tier == 3)
        tier = 2;

    uint32_t bc_len = (uint32_t)b->byte_code_len;
    const uint8_t *bc = b->byte_code_buf;
    if (tier == 1 && !jrt->threshold_custom && bc_len > 16384u && b->func_kind == JS_FUNC_NORMAL &&
        b->tjit_hotness < 64u) {
        int has_back_br = 0;
        for (uint32_t p0 = 0; p0 < bc_len;) {
            int lop = bc[p0];
            int lsz = tc_opcode_size(lop);
            if (lsz <= 0 || p0 + (uint32_t)lsz > bc_len)
                break;
            int32_t ltgt = tc_branch_target(bc, p0, lop);
            if (ltgt >= 0 && (uint32_t)ltgt < p0) {
                has_back_br = 1;
                break;
            }
            p0 += (uint32_t)lsz;
        }
        if (!has_back_br)
            return NULL;
    }

    TJitCompileCtx cu;
    memset(&cu, 0, sizeof(cu));
    cu.ctx = ctx;
    cu.rt = rt;
    cu.jrt = jrt;
    cu.b = b;
    cu.live_var_refs = live_var_refs;
    cu.prev_jc = prev_jc;
    cu.bc = bc;
    cu.bc_len = bc_len;
    cu.tier = tier;
    cu.force_no_spec = force_no_spec;
    cu.is_coro = (b->func_kind != JS_FUNC_NORMAL);
    cu.elide_rest_loc = -1;
    cu.elide_rest_kind = -1;
    cu.elide_args_loc = -1;
    cu.lbbv_saved_blo_lbl = -1;
    tb_init(&cu.tc.code);
    cu.tc.b = b;
    cu.tc.pc_labels = (int32_t *)malloc(bc_len * sizeof(int32_t));
    cu.tc.boundaries = (uint8_t *)calloc((bc_len + 7) / 8 + 1, 1);
    cu.tc.backedge_tgts = (uint8_t *)calloc((bc_len + 7) / 8 + 1, 1);
    cu.tc.gosub_ret_tgts = (uint8_t *)calloc((bc_len + 7) / 8 + 1, 1);
    cu.loop_body_pcs = (uint8_t *)calloc((bc_len + 7) / 8 + 1, 1);
    if (!cu.tc.pc_labels || !cu.tc.boundaries || !cu.tc.backedge_tgts || !cu.tc.gosub_ret_tgts ||
        !cu.loop_body_pcs) {
        tc_compile_ctx_cleanup(&cu, 1);
        return NULL;
    }
    for (uint32_t i = 0; i < bc_len; i++)
        cu.tc.pc_labels[i] = -1;

    tjit_begin_compile_pic_deps(jrt, b);
    if (!tc_pass0_scan_and_prescan_inlines(&cu)) {
        tjit_end_compile_pic_deps(jrt);
        tc_compile_ctx_cleanup(&cu, 1);
        return NULL;
    }
    tc_pass0_analyze_and_plan_blocks(&cu);
    tc_emit_function_prologue(&cu);
    if (!tc_emit_pass1_and_lbbv_ranges(&cu) || !tc_finalize_and_publish_code(&cu)) {
        tjit_end_compile_pic_deps(jrt);
        tc_compile_ctx_cleanup(&cu, 1);
        return NULL;
    }
    TJitCode *jc = cu.jc;
    tjit_finalize_compile_pic_deps(jrt, jc);
    tc_compile_ctx_cleanup(&cu, 0);
    return jc;
}
