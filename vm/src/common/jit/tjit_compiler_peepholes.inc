/* QuickJS-Turbo TJIT Submodule: Pass-1 Multi-Opcode Super-Instructions, Switch Jump Tables & Compare-Branch Fusion */

static inline int tc_try_emit_ic_and_switch_peepholes(TJitCompileCtx *cu, uint32_t *p_pos, int op,
                                                      uint32_t next_pos)
{
    JSContext *ctx = cu->ctx;
    JSRuntime *rt = cu->rt;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    uint32_t pos = *p_pos;
    (void)ctx;
    (void)rt;
    (void)jrt;
    (void)b;
    (void)bc;
    (void)bc_len;
    (void)c;
    (void)op;
    (void)next_pos;
    /* Peephole Pattern 0b: OP_push_this + OP_get_field (0 stack push + 0 RC RMW on this!) */
#ifdef QJS_PROPERTY_IC
    if (op == OP_push_this)
        cu->uses_this = 1;
    if (op == OP_call0 || op == OP_call1 || op == OP_call2 || op == OP_call3 || op == OP_call ||
        op == OP_call_method || op == OP_tail_call || op == OP_tail_call_method ||
        op == OP_call_constructor || op == OP_eval || op == OP_apply)
        cu->has_js_call = 1;
    /* G6-2b: O(1) RIP-Relative Dense Switch Jump Table + Outlier Tail (flushes VS so `switch (x)` hits 100%)! */
    if (op == OP_dup && cu->sw_visited && !cu->sw_visited[pos] &&
        next_pos + 2 < cu->emit_range_hi) {
        int32_t sw_vals[512];
        uint32_t sw_match_pcs[512];
        uint32_t sw_arm_pcs[512];
        uint32_t sw_n = 0;
        uint32_t cur_sw = pos;
        int sw_abort = 0;
        while (cur_sw + 3 < cu->emit_range_hi && sw_n < 512u && bc[cur_sw] == OP_dup) {
            uint32_t np_i = cur_sw + 1;
            if (tc_is_boundary(cu->tc.boundaries, np_i))
                break;
            int iop = bc[np_i];
            int is_iimm = 0;
            int32_t kimm = 0;
            uint32_t isz = 0;
            if (iop >= OP_push_minus1 && iop <= OP_push_7) {
                is_iimm = 1;
                kimm = iop - OP_push_0;
                isz = 1;
            } else if (iop == OP_push_i8) {
                is_iimm = 1;
                kimm = (int8_t)bc[np_i + 1];
                isz = 2;
            } else if (iop == OP_push_i16) {
                is_iimm = 1;
                kimm = (int16_t)get_u16(bc + np_i + 1);
                isz = 3;
            } else if (iop == OP_push_i32) {
                is_iimm = 1;
                kimm = (int32_t)get_u32(bc + np_i + 1);
                isz = 5;
            }
            if (!is_iimm)
                break;
            uint32_t peq = np_i + isz;
            uint32_t pif = peq + 1;
            if (pif >= cu->emit_range_hi || tc_is_boundary(cu->tc.boundaries, peq) ||
                bc[peq] != OP_strict_eq || tc_is_boundary(cu->tc.boundaries, pif))
                break;
            int ifop = bc[pif];
            if (ifop != OP_if_false8 && ifop != OP_if_false && ifop != OP_if_true8 &&
                ifop != OP_if_true)
                break;
            int32_t btgt = tc_branch_target(bc, pif, ifop);
            uint32_t after_if = pif + (uint32_t)tc_opcode_size(ifop);
            if (btgt < (int32_t)cu->emit_range_lo || (uint32_t)btgt > cu->emit_range_hi ||
                after_if > cu->emit_range_hi) {
                sw_abort = 1;
                break;
            }
            int is_if_true = (ifop == OP_if_true8 || ifop == OP_if_true);
            uint32_t match_pc = is_if_true ? (uint32_t)btgt : after_if;
            uint32_t next_test = is_if_true ? after_if : (uint32_t)btgt;
            if (match_pc >= cu->emit_range_hi || next_test <= pif ||
                next_test > cu->emit_range_hi) {
                sw_abort = 1;
                break;
            }
            sw_arm_pcs[sw_n] = cur_sw;
            sw_vals[sw_n] = kimm;
            sw_match_pcs[sw_n] = match_pc;
            sw_n++;
            cur_sw = next_test;
            if (cur_sw == cu->emit_range_hi) {
                sw_abort = 1;
                break;
            }
        }
        if (!sw_abort && sw_n >= 3u && cur_sw < cu->emit_range_hi) {
            for (uint32_t si = 0; si < sw_n; si++)
                cu->sw_visited[sw_arm_pcs[si]] = 1;
            tc_flush_tos(&cu->tc);
            if (cu->tc.pc_labels[cur_sw] < 0)
                cu->tc.pc_labels[cur_sw] = tb_new_label(c);
            cu->tc.boundaries[cur_sw >> 3] |= (uint8_t)(1u << (cur_sw & 7));
            for (uint32_t si = 0; si < sw_n; si++) {
                uint32_t mp = sw_match_pcs[si];
                if (cu->tc.pc_labels[mp] < 0)
                    cu->tc.pc_labels[mp] = tb_new_label(c);
                cu->tc.boundaries[mp >> 3] |= (uint8_t)(1u << (mp & 7));
            }
            int32_t def_lbl = cu->tc.pc_labels[cur_sw];
            int32_t not_i32 = tb_new_label(c), have_i32 = tb_new_label(c),
                    after_sw_hdr = tb_new_label(c);

            /* Extract Int32 value of discriminant [R13-16] into EAX (handling exact-integer Float64 too!) */
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, not_i32);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_jmp(c, have_i32);

            tb_bind(c, not_i32);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, def_lbl);
            x_movsd_rm(c, 1, X_R13, -16);
            x_cvttsd2si(c, X_RAX, 1);
            x_cvtsi2sd(c, 2, X_RAX);
            x_ucomisd(c, 1, 2);
            x_jcc(c, TJIT_CC_FP_NAN, def_lbl);
            x_jcc(c, X_CC_NE, def_lbl);

            tb_bind(c, have_i32);
            /* Find best 256-wide dense window [best_lo .. best_hi] among sw_vals! */
            int32_t best_lo = sw_vals[0], best_hi = sw_vals[0];
            uint32_t best_cnt = 0;
            for (uint32_t a = 0; a < sw_n; a++) {
                int32_t cand_lo = sw_vals[a], cand_hi = cand_lo;
                uint32_t cnt_in = 0;
                for (uint32_t b2 = 0; b2 < sw_n; b2++) {
                    int64_t diff = (int64_t)sw_vals[b2] - (int64_t)cand_lo;
                    int64_t max_w = (sw_n >= 12u) ? 1023 : 255;
                    if (diff >= 0 && diff <= max_w) {
                        cnt_in++;
                        if (sw_vals[b2] > cand_hi)
                            cand_hi = sw_vals[b2];
                    }
                }
                if (cnt_in > best_cnt) {
                    best_cnt = cnt_in;
                    best_lo = cand_lo;
                    best_hi = cand_hi;
                }
            }
            if (best_cnt >= 4u && (sw_n - best_cnt) <= 48u) {
                uint32_t span = (uint32_t)((int64_t)best_hi - (int64_t)best_lo);
                int has_out = (best_cnt < sw_n);
                int32_t out_lbl = has_out ? tb_new_label(c) : def_lbl;
                int32_t jtab_lbl = tb_new_label(c);
                int32_t slot_lbls[1024];
                uint8_t slot_set[1024];
                memset(slot_set, 0, sizeof(slot_set));
                for (uint32_t s = 0; s <= span; s++)
                    slot_lbls[s] = def_lbl;
                for (uint32_t si = 0; si < sw_n; si++) {
                    int64_t d = (int64_t)sw_vals[si] - (int64_t)best_lo;
                    if (d >= 0 && d <= (int64_t)span && !slot_set[d]) {
                        slot_set[d] = 1;
                        slot_lbls[d] = cu->tc.pc_labels[sw_match_pcs[si]];
                    }
                }
                x_mov32_rr(c, X_RCX, X_RAX);
                if (best_lo != 0)
                    x_sub32_ri(c, X_RCX, best_lo);
                x_cmp32_ri(c, X_RCX, (int32_t)span);
                x_jcc(c, X_CC_A, out_lbl);
                x_lea_rip_label(c, X_R9, jtab_lbl);
                x_mov32_rr(c, X_RCX, X_RCX);
                x_shl64_ri(c, X_RCX, 2);
                x_add64_rr(c, X_R9, X_RCX);
                x_movsxd32_rm(c, X_RAX, X_R9, 0);
                x_add64_rr(c, X_RAX, X_R9);
                x_add64_ri(c, X_RAX, 4);
                x_jmp_reg(c, X_RAX);

                if (has_out) {
                    tb_bind(c, out_lbl);
                    for (uint32_t si = 0; si < sw_n; si++) {
                        int64_t d = (int64_t)sw_vals[si] - (int64_t)best_lo;
                        if (d < 0 || d > (int64_t)span) {
                            /* Keep first duplicate only */
                            int dup_prev = 0;
                            for (uint32_t p0 = 0; p0 < si; p0++)
                                if (sw_vals[p0] == sw_vals[si])
                                    dup_prev = 1;
                            if (!dup_prev) {
                                x_cmp32_ri(c, X_RAX, sw_vals[si]);
                                x_jcc(c, X_CC_E, cu->tc.pc_labels[sw_match_pcs[si]]);
                            }
                        }
                    }
                    x_jmp(c, def_lbl);
                }
                tb_bind(c, jtab_lbl);
                for (uint32_t s = 0; s <= span; s++)
                    x_emit_jtbl_rel32(c, slot_lbls[s]);
                tb_bind(c, after_sw_hdr);
            } else {
                for (uint32_t si = 0; si < sw_n; si++) {
                    int dup_prev = 0;
                    for (uint32_t p0 = 0; p0 < si; p0++)
                        if (sw_vals[p0] == sw_vals[si])
                            dup_prev = 1;
                    if (!dup_prev) {
                        x_cmp32_ri(c, X_RAX, sw_vals[si]);
                        x_jcc(c, X_CC_E, cu->tc.pc_labels[sw_match_pcs[si]]);
                    }
                }
                x_jmp(c, def_lbl);
                tb_bind(c, after_sw_hdr);
            }
            pos = next_pos;
            {
                *p_pos = pos;
                return 1;
            }
        }
    }
    /* G6-2c: O(1) Open-Addressed Atom-String Switch Hash Jump Table (`switch (node.type)` in prettier/Babylon/acorn)! */
    if (op == OP_dup && cu->sw_visited && !cu->sw_visited[pos] &&
        next_pos + 6 < cu->emit_range_hi && bc[next_pos] == OP_push_atom_value) {
        uint32_t s_atoms[256];
        uint64_t s_ptrs[256];
        uint32_t s_hashes[256];
        uint32_t s_match_pcs[256];
        uint32_t s_arm_pcs[256];
        uint32_t sn = 0;
        uint32_t cur_s = pos;
        int s_abort = 0;
        JSRuntime *srt = ctx->rt;
        while (cur_s + 7 < cu->emit_range_hi && sn < 256u && bc[cur_s] == OP_dup) {
            uint32_t np_s = cur_s + 1;
            if (tc_is_boundary(cu->tc.boundaries, np_s) || bc[np_s] != OP_push_atom_value)
                break;
            uint32_t satom = get_u32(bc + np_s + 1);
            if (__JS_AtomIsTaggedInt((JSAtom)satom) || satom >= srt->atom_size)
                break;
            JSString *astr = srt->atom_array[satom];
            if (!astr || astr->atom_type != JS_ATOM_TYPE_STRING)
                break;
            uint32_t peq = np_s + 5;
            uint32_t pif = peq + 1;
            if (pif >= cu->emit_range_hi || tc_is_boundary(cu->tc.boundaries, peq) ||
                bc[peq] != OP_strict_eq || tc_is_boundary(cu->tc.boundaries, pif))
                break;
            int ifop = bc[pif];
            if (ifop != OP_if_false8 && ifop != OP_if_false && ifop != OP_if_true8 &&
                ifop != OP_if_true)
                break;
            int32_t btgt = tc_branch_target(bc, pif, ifop);
            uint32_t after_if = pif + (uint32_t)tc_opcode_size(ifop);
            if (btgt < (int32_t)cu->emit_range_lo || (uint32_t)btgt > cu->emit_range_hi ||
                after_if > cu->emit_range_hi) {
                s_abort = 1;
                break;
            }
            int is_if_true = (ifop == OP_if_true8 || ifop == OP_if_true);
            uint32_t match_pc = is_if_true ? (uint32_t)btgt : after_if;
            uint32_t next_test = is_if_true ? after_if : (uint32_t)btgt;
            if (match_pc >= cu->emit_range_hi || next_test <= pif ||
                next_test > cu->emit_range_hi) {
                s_abort = 1;
                break;
            }
            s_arm_pcs[sn] = cur_s;
            s_atoms[sn] = satom;
            s_ptrs[sn] = (uint64_t)(uintptr_t)astr;
            s_hashes[sn] = astr->hash;
            s_match_pcs[sn] = match_pc;
            sn++;
            cur_s = next_test;
            if (cur_s == cu->emit_range_hi) {
                s_abort = 1;
                break;
            }
        }
        if (!s_abort && sn >= 4u && cur_s < cu->emit_range_hi) {
            for (uint32_t si = 0; si < sn; si++)
                cu->sw_visited[s_arm_pcs[si]] = 1;
            tc_flush_tos(&cu->tc);
            if (cu->tc.pc_labels[cur_s] < 0)
                cu->tc.pc_labels[cur_s] = tb_new_label(c);
            cu->tc.boundaries[cur_s >> 3] |= (uint8_t)(1u << (cur_s & 7));
            for (uint32_t si = 0; si < sn; si++) {
                uint32_t mp = s_match_pcs[si];
                if (cu->tc.pc_labels[mp] < 0)
                    cu->tc.pc_labels[mp] = tb_new_label(c);
                cu->tc.boundaries[mp >> 3] |= (uint8_t)(1u << (mp & 7));
            }
            uint32_t h_cap = 8u;
            while (h_cap < sn * 2u)
                h_cap <<= 1;
            uint32_t h_mask = h_cap - 1u;
            uint64_t h_ptrs[512];
            int32_t h_lbls[512];
            memset(h_ptrs, 0, h_cap * sizeof(uint64_t));
            for (uint32_t i = 0; i < h_cap; i++)
                h_lbls[i] = -1;
            for (uint32_t si = 0; si < sn; si++) {
                uint32_t idx = s_hashes[si] & h_mask;
                while (h_ptrs[idx] != 0) {
                    if (h_ptrs[idx] == s_ptrs[si])
                        break;
                    idx = (idx + 1u) & h_mask;
                }
                if (h_ptrs[idx] == 0) {
                    h_ptrs[idx] = s_ptrs[si];
                    h_lbls[idx] = cu->tc.pc_labels[s_match_pcs[si]];
                }
            }
            int32_t def_lbl = cu->tc.pc_labels[cur_s];
            int32_t chk_rope_lbl = tb_new_label(c), non_atom_lbl = tb_new_label(c);
            int32_t probe_lbl = tb_new_label(c), hit_lbl = tb_new_label(c),
                    htab_lbl = tb_new_label(c);

            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
            x_jcc(c, X_CC_NE, chk_rope_lbl);
            x_mov_rm(c, X_R8, X_R13, -16);
            x_mov32_rm(c, X_RAX, X_R8, 4);
            x_test32_ri(c, X_RAX, 0xc0000000u);
            x_jcc(c, X_CC_E, non_atom_lbl);

            x_and32_ri(c, X_RAX, (int32_t)h_mask);
            x_lea_rip_label(c, X_R9, htab_lbl);
            tb_bind(c, probe_lbl);
            x_mov32_rr(c, X_RCX, X_RAX);
            x_shl64_ri(c, X_RCX, 4);
            x_add64_rr(c, X_RCX, X_R9);
            x_mov_rm(c, X_R10, X_RCX, 0);
            x_test64_rr(c, X_R10, X_R10);
            x_jcc(c, X_CC_E, def_lbl);
            x_cmp64_rr(c, X_R10, X_R8);
            x_jcc(c, X_CC_E, hit_lbl);
            x_add32_ri(c, X_RAX, 1);
            x_and32_ri(c, X_RAX, (int32_t)h_mask);
            x_jmp(c, probe_lbl);

            tb_bind(c, hit_lbl);
            x_movsxd32_rm(c, X_RAX, X_RCX, 8);
            x_add64_rr(c, X_RAX, X_RCX);
            x_add64_ri(c, X_RAX, 12);
            x_jmp_reg(c, X_RAX);

            tb_bind(c, chk_rope_lbl);
            x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
            x_jcc(c, X_CC_NE, def_lbl);

            tb_bind(c, non_atom_lbl);
            x_mov_rr(c, X_RDI, X_R12);
            x_mov_rr(c, X_RSI, X_R13);
            x_lea_rip_label(c, X_RDX, htab_lbl);
            x_mov_ri32(c, X_RCX, (int32_t)h_mask);
            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_switch_str_slow);
            x_call_c_reg(c, X_RAX);
            tc_sc_emit_reload_live_xmm(c, &cu->tc);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, def_lbl);
            x_jmp_reg(c, X_RAX);

            x_align_code_nop(c, 7u);
            tb_bind(c, htab_lbl);
            for (uint32_t i = 0; i < h_cap; i++) {
                uint64_t p64 = h_ptrs[i];
                tb_emit_bytes(c, &p64, 8);
                x_emit_jtbl_rel32(c, h_lbls[i]);
                x_emit_jtbl_pad32(c);
            }
            pos = next_pos;
            {
                *p_pos = pos;
                return 1;
            }
        }
    }

    /* G6-1b (Generalized TS2-2j): (this | any_slot).<field>++ / -- / ++<slot>.<field> / --<slot>.<field> in-place Int32 peephole!
         * Note: QuickJS compiles `this` into a local slot `loc[this_var_idx]`, so `++this.pos` is `OP_get_loc + OP_get_field2`! */
    int inc_is_this = (op == OP_push_this);
    int inc_sbase = 0;
    uint32_t inc_sloc = 0, inc_ssz = 0;
    int inc_recv_ok = inc_is_this || tc_decode_get_slot(bc, pos, &inc_sbase, &inc_sloc, &inc_ssz);
    if (inc_recv_ok && next_pos + 7 <= bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos) &&
        bc[next_pos] == OP_get_field2 && ctx->rt->property_ic_mode == 1 &&
        b->property_ic != JS_IC_DISABLED) {
        uint32_t gf_atom = get_u32(bc + next_pos + 1);
        uint32_t p_u = next_pos + 5;
        if (p_u < bc_len && !tc_is_boundary(cu->tc.boundaries, p_u)) {
            int uop = bc[p_u];
            int inc_delta = 0, is_post = 0;
            uint32_t p_pf = 0, after_inc = 0;
            int keep_val = 0;
            if (uop == OP_inc || uop == OP_dec) {
                inc_delta = (uop == OP_inc) ? 1 : -1;
                if (p_u + 1 < bc_len && !tc_is_boundary(cu->tc.boundaries, p_u + 1)) {
                    if (bc[p_u + 1] == OP_put_field && p_u + 6 < bc_len) {
                        p_pf = p_u + 1;
                        after_inc = p_pf + 5;
                        keep_val = 0;
                    } else if (bc[p_u + 1] == OP_insert2 && p_u + 7 < bc_len &&
                               !tc_is_boundary(cu->tc.boundaries, p_u + 2) &&
                               bc[p_u + 2] == OP_put_field) {
                        p_pf = p_u + 2;
                        after_inc = p_pf + 5;
                        keep_val = 1;
                        is_post = 0;
                    }
                }
            } else if ((uop == OP_post_inc || uop == OP_post_dec) && p_u + 7 < bc_len &&
                       !tc_is_boundary(cu->tc.boundaries, p_u + 1) && bc[p_u + 1] == OP_perm3 &&
                       !tc_is_boundary(cu->tc.boundaries, p_u + 2) && bc[p_u + 2] == OP_put_field) {
                inc_delta = (uop == OP_post_inc) ? 1 : -1;
                is_post = 1;
                p_pf = p_u + 2;
                if (p_pf + 6 < bc_len && !tc_is_boundary(cu->tc.boundaries, p_pf + 5) &&
                    bc[p_pf + 5] == OP_drop) {
                    after_inc = p_pf + 6;
                    keep_val = 0;
                } else if (p_pf + 5 < bc_len) {
                    after_inc = p_pf + 5;
                    keep_val = 1;
                }
            }
            if (inc_delta != 0 && p_pf != 0 && get_u32(bc + p_pf + 1) == gf_atom) {
                JSPropertyICSite *site_pf = NULL;
                if (cu->ic_slab && (p_pf >> 2) < cu->ic_slab->map_count)
                    site_pf = cu->ic_slab->map[p_pf >> 2];
                if (!site_pf) {
                    site_pf = tc_compile_ic_site(ctx, b, bc + p_pf);
                    if (js_property_ic_is_ptr(b->property_ic))
                        cu->ic_slab = b->property_ic;
                }
                if (site_pf && ((uintptr_t)site_pf & 1u) == 0 && !site_pf->megamorphic) {
                    tc_flush_tos(&cu->tc);
                    if (cu->tc.pc_labels[after_inc] < 0)
                        cu->tc.pc_labels[after_inc] = tb_new_label(c);
                    cu->tc.boundaries[after_inc >> 3] |= (uint8_t)(1u << (after_inc & 7));
                    int32_t inc_miss = tb_new_label(c);
                    if (inc_is_this) {
                        x_cmp32_mi(c, X_RBX, offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, inc_miss);
                        x_mov_rm(c, X_R8, X_RBX, offsetof(TJitState, this_obj));
                    } else {
                        x_cmp32_mi(c, inc_sbase, (int32_t)(inc_sloc * 16 + 8), JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, inc_miss);
                        x_mov_rm(c, X_R8, inc_sbase, (int32_t)(inc_sloc * 16));
                    }
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site_pf);
                    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
                    x_jcc(c, X_CC_NE, inc_miss);
                    x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_REPLACE);
                    x_jcc(c, X_CC_NE, inc_miss);
                    x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, primary.slot));
                    x_shl64_ri(c, X_RCX, 4);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, inc_miss);
                    x_mov32_rm(c, X_RAX, X_R9, 0);
                    x_mov32_rr(c, X_RCX, X_RAX);
                    if (inc_delta > 0)
                        x_add32_ri(c, X_RCX, 1);
                    else
                        x_sub32_ri(c, X_RCX, 1);
                    x_jcc(c, X_CC_O, inc_miss);
                    x_mov32_mr(c, X_R9, 0, X_RCX);
                    if (keep_val) {
                        x_mov32_mr(c, X_R13, 0, is_post ? X_RAX : X_RCX);
                        x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                        x_add64_ri(c, X_R13, 16);
                    }
                    x_jmp(c, cu->tc.pc_labels[after_inc]);
                    tb_bind(c, inc_miss);
                }
            }
        }
    }
    /* TS2-2k + FP-2d: (this | slot | get_loc_check).<dst> = (<slot> | this.<src> | <imm>) zero-RC zero-stack peephole */
    int pf_t_is_this = (op == OP_push_this);
    int pf_tbase = 0;
    uint32_t pf_tloc = 0, pf_tsz = 0;
    (void)pf_tsz;
    int pf_t_ok = pf_t_is_this;
    if (!pf_t_ok) {
        if (tc_decode_get_slot(bc, pos, &pf_tbase, &pf_tloc, &pf_tsz) &&
            tc_can_borrow_slot(&cu->tc, pf_tbase == X_R15, pf_tloc)) {
            pf_t_ok = 1;
        } else if (op == OP_get_loc_check && b->is_derived_class_constructor) {
            pf_tbase = X_R14;
            pf_tloc = get_u16(bc + pos + 1);
            pf_tsz = 3;
            pf_t_ok = 1;
        }
    }
    if (pf_t_ok && cu->tc.vs_depth == 0 && next_pos + 5 < cu->emit_range_hi &&
        !tc_is_boundary(cu->tc.boundaries, next_pos) && ctx->rt->property_ic_mode == 1 &&
        b->property_ic != JS_IC_DISABLED) {
        int rhs_kind = 0; /* 1 = slot, 3 = const i32/bool/null/undef */
        int rbase = 0;
        uint32_t rloc = 0, rsz = 0;
        int32_t rimm_v = 0, rimm_t = 0;
        uint32_t p_pf = 0;
        int rop = bc[next_pos];
        if (tc_decode_get_slot(bc, next_pos, &rbase, &rloc, &rsz)) {
            p_pf = next_pos + rsz;
            if (p_pf + 5 <= cu->emit_range_hi && !tc_is_boundary(cu->tc.boundaries, p_pf) &&
                bc[p_pf] == OP_put_field)
                rhs_kind = 1;
        } else if ((rop >= OP_push_minus1 && rop <= OP_push_7) || rop == OP_push_i8 ||
                   rop == OP_push_i16 || rop == OP_push_i32 || rop == OP_push_false ||
                   rop == OP_push_true || rop == OP_null || rop == OP_undefined) {
            uint32_t csz = (uint32_t)tc_opcode_size(rop);
            p_pf = next_pos + csz;
            if (p_pf + 5 <= cu->emit_range_hi && !tc_is_boundary(cu->tc.boundaries, p_pf) &&
                bc[p_pf] == OP_put_field) {
                rhs_kind = 3;
                if (rop >= OP_push_minus1 && rop <= OP_push_7) {
                    rimm_v = rop - OP_push_0;
                    rimm_t = JS_TAG_INT;
                } else if (rop == OP_push_i8) {
                    rimm_v = (int8_t)bc[next_pos + 1];
                    rimm_t = JS_TAG_INT;
                } else if (rop == OP_push_i16) {
                    rimm_v = (int16_t)get_u16(bc + next_pos + 1);
                    rimm_t = JS_TAG_INT;
                } else if (rop == OP_push_i32) {
                    rimm_v = (int32_t)get_u32(bc + next_pos + 1);
                    rimm_t = JS_TAG_INT;
                } else if (rop == OP_push_false) {
                    rimm_v = 0;
                    rimm_t = JS_TAG_BOOL;
                } else if (rop == OP_push_true) {
                    rimm_v = 1;
                    rimm_t = JS_TAG_BOOL;
                } else if (rop == OP_null) {
                    rimm_v = 0;
                    rimm_t = JS_TAG_NULL;
                } else {
                    rimm_v = 0;
                    rimm_t = JS_TAG_UNDEFINED;
                }
            }
        }
        if (rhs_kind != 0) {
            JSPropertyICSite *site_pf = NULL;
            if (cu->ic_slab && (p_pf >> 2) < cu->ic_slab->map_count)
                site_pf = cu->ic_slab->map[p_pf >> 2];
            if (!site_pf) {
                site_pf = tc_compile_ic_site(ctx, b, bc + p_pf);
                if (js_property_ic_is_ptr(b->property_ic))
                    cu->ic_slab = b->property_ic;
            }
            if (site_pf && ((uintptr_t)site_pf & 1u) == 0 &&
                (!site_pf->megamorphic || b->byte_code_len <= 512)) {
                tc_flush_tos(&cu->tc);
                uint32_t after_pf = p_pf + 5;
                uint32_t pf_atom = get_u32(bc + p_pf + 1);
                if (cu->tc.pc_labels[after_pf] < 0)
                    cu->tc.pc_labels[after_pf] = tb_new_label(c);
                cu->tc.boundaries[after_pf >> 3] |= (uint8_t)(1u << (after_pf & 7));
                int32_t pf_miss = tb_new_label(c);
                int32_t old_ok = tb_new_label(c);
                uint8_t *pt_this_st =
                    jrt ? (site_pf->megamorphic ? tjit_ensure_mega_this_put_stub(jrt)
                                                : tjit_ensure_put_this_trans_stub(jrt))
                        : NULL;
                int32_t pf_try_tr = pt_this_st ? tb_new_label(c) : pf_miss;
                if (pf_t_is_this) {
                    x_cmp32_mi(c, X_RBX, offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, pf_miss);
                    x_mov_rm(c, X_R8, X_RBX, offsetof(TJitState, this_obj));
                } else {
                    x_cmp32_mi(c, pf_tbase, (int32_t)(pf_tloc * 16 + 8), JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, pf_miss);
                    x_mov_rm(c, X_R8, pf_tbase, (int32_t)(pf_tloc * 16));
                }
                x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                if (site_pf->megamorphic && pt_this_st) {
                    x_jmp(c, pf_try_tr);
                }
                int pf_nsec = (!site_pf->megamorphic && site_pf->count >= 2 &&
                               site_pf->count <= 8 && site_pf->secondary != NULL)
                                  ? (int)(site_pf->count - 1)
                                  : 0;
                int32_t pf_sec_lbl = pf_nsec > 0 ? tb_new_label(c) : pf_miss;
                int32_t pf_slot_ok = pf_nsec > 0 ? tb_new_label(c) : -1;
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site_pf);
                x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
                x_jcc(c, X_CC_NE, pf_sec_lbl);
                x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_REPLACE);
                x_jcc(c, X_CC_NE, pf_try_tr);
                x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, primary.slot));
                if (pf_nsec > 0) {
                    x_jmp(c, pf_slot_ok);
                    tb_bind(c, pf_sec_lbl);
                    x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICSite, secondary));
                    x_test64_rr(c, X_R9, X_R9);
                    x_jcc(c, X_CC_E, pf_miss);
                    for (int wi = 0; wi < pf_nsec; wi++) {
                        int32_t nx_w = (wi + 1 < pf_nsec) ? tb_new_label(c) : pf_miss;
                        int32_t woff = (int32_t)(wi * sizeof(JSPropertyICWay));
                        x_cmp8_mi(c, X_R11, offsetof(JSPropertyICSite, count), (uint8_t)(wi + 1));
                        x_jcc(c, X_CC_BE, pf_miss);
                        x_cmp64_mr(c, X_R9, woff + (int32_t)offsetof(JSPropertyICWay, shape),
                                   X_R10);
                        x_jcc(c, X_CC_NE, nx_w);
                        x_cmp32_mi(c, X_R9, woff + (int32_t)offsetof(JSPropertyICWay, kind),
                                   JS_IC_REPLACE);
                        x_jcc(c, X_CC_NE, pf_miss);
                        x_mov32_rm(c, X_RCX, X_R9, woff + (int32_t)offsetof(JSPropertyICWay, slot));
                        x_jmp(c, pf_slot_ok);
                        if (wi + 1 < pf_nsec)
                            tb_bind(c, nx_w);
                    }
                    tb_bind(c, pf_slot_ok);
                }
                x_shl64_ri(c, X_RCX, 4);
                x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                x_add64_rr(c, X_R9, X_RCX);
                x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NS, old_ok);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, pf_miss);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                tb_bind(c, old_ok);
                if (rhs_kind == 1) {
                    x_load_jsval(c, X_RCX, X_RDI, rbase, (int32_t)(rloc * 16));
                    x_dup_if_ref(c, X_RCX, X_RDI, TJIT_RC_OFF);
                    x_store_jsval(c, X_R9, 0, X_RCX, X_RDI);
                } else {
                    x_mov_mi32(c, X_R9, 0, rimm_v);
                    x_mov_mi32(c, X_R9, 4, rimm_v < 0 ? -1 : 0);
                    x_mov_mi32(c, X_R9, 8, rimm_t);
                }
                x_jmp(c, cu->tc.pc_labels[after_pf]);
                if (pt_this_st) {
                    tb_bind(c, pf_try_tr);
                    if (rhs_kind == 1) {
                        x_load_jsval(c, X_RSI, X_RDI, rbase, (int32_t)(rloc * 16));
                    } else {
                        if (rimm_v == 0)
                            x_xor32_rr(c, X_RSI, X_RSI);
                        else
                            x_mov_ri32(c, X_RSI, rimm_v);
                        x_mov_ri32(c, X_RDI, rimm_t);
                    }
                    x_mov_ri32(c, X_RCX, (int32_t)pf_atom);
                    x_call_stub(c, jrt, pt_this_st);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_E, cu->tc.pc_labels[after_pf]);
                }
                tb_bind(c, pf_miss);
            }
        }
    }
    /* OP_get_var_ref[0..3]/OP_get_var_ref + OP_get_length zero-RC string length peephole */
    if (((op >= OP_get_var_ref0 && op <= OP_get_var_ref3) || op == OP_get_var_ref) &&
        next_pos + 1u < cu->emit_range_hi && !tc_is_boundary(cu->tc.boundaries, next_pos) &&
        bc[next_pos] == OP_get_length && ctx->rt->property_ic_mode == 1) {
        uint32_t vidx =
            (op == OP_get_var_ref) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_get_var_ref0);
        uint32_t after_gl = next_pos + 1u;
        int32_t vlen_miss = tb_new_label(c);
        tc_flush_tos(&cu->tc);
        if (cu->tc.pc_labels[after_gl] < 0)
            cu->tc.pc_labels[after_gl] = tb_new_label(c);
        cu->tc.boundaries[after_gl >> 3] |= (uint8_t)(1u << (after_gl & 7u));
        x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
        x_mov_rm(c, X_R9, X_R9, (int32_t)(vidx * 8u));
        x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_lea(c, X_RCX, X_RDX, 7); /* JS_TAG_STRING(-7) / JS_TAG_STRING_ROPE(-6) */
        x_cmp32_ri(c, X_RCX, 1);
        x_jcc(c, X_CC_A, vlen_miss);
        x_mov32_rm(c, X_RAX, X_RAX, 0);
        x_and32_ri(c, X_RAX, 0x7fffffff);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
        x_add64_ri(c, X_R13, 16);
        x_jmp(c, cu->tc.pc_labels[after_gl]);
        tb_bind(c, vlen_miss);
    }
    /* TS2-2i: OP_get_var_ref[0..3] + OP_get_field[2] (+ OP_get_field[2]) zero-RC borrowed peephole */
    if (((op >= OP_get_var_ref0 && op <= OP_get_var_ref3) || op == OP_get_var_ref) &&
        next_pos < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos) &&
        (bc[next_pos] == OP_get_field || bc[next_pos] == OP_get_field2) &&
        ctx->rt->property_ic_mode == 1) {
        uint32_t vidx =
            (op == OP_get_var_ref) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_get_var_ref0);
        int is_f2 = (bc[next_pos] == OP_get_field2);
        uint32_t atom = get_u32(bc + next_pos + 1);
        JSPropertyICSite *site = NULL;
        if (b->property_ic != JS_IC_DISABLED) {
            if (cu->ic_slab && (next_pos >> 2) < cu->ic_slab->map_count)
                site = cu->ic_slab->map[next_pos >> 2];
            if (!site) {
                site = tc_compile_ic_site(ctx, b, bc + next_pos);
                if (js_property_ic_is_ptr(b->property_ic))
                    cu->ic_slab = b->property_ic;
            }
        }
        int has_homo_mega = (tjit_ic_is_site_ptr(site) && site->megamorphic &&
                             (tjit_ic_has_homo_mega(site, JS_IC_OWN) > 0 ||
                              (cu->tier == 1 && tjit_ic_get_homo_hint(site) != 0xFFFFu)));
        int use_mega_direct =
            (b->property_ic == JS_IC_DISABLED) ||
            (site && ((uintptr_t)site & 1u) == 0 && site->megamorphic && !has_homo_mega);
        uint8_t *mg_stub = (use_mega_direct && jrt) ? tjit_ensure_mega_get_stub(jrt) : NULL;
        uint8_t *pm_stub = (!use_mega_direct && site && ((uintptr_t)site & 1u) == 0 && jrt)
                               ? tjit_ensure_ic_poly_mega_get_stub(jrt)
                               : NULL;
        if ((use_mega_direct && mg_stub) || (site && ((uintptr_t)site & 1u) == 0 && pm_stub)) {
            tc_flush_tos(&cu->tc);
            if (use_mega_direct || has_homo_mega || tc_pic_site_has_getter(site))
                tc_sc_clear_xmm_unpinned(&cu->tc);
            int32_t cont = tb_new_label(c);
            int32_t fb_lbl = tb_new_label(c);
            int32_t finish_v = tb_new_label(c);
            int32_t slow_gf = tc_add_slow(&cu->tc, TJIT_SLOW_GET_FIELD, next_pos, cont, -1, atom,
                                          (uint32_t)is_f2);
            TJitStrProtoInfo vr_sp;
            memset(&vr_sp, 0, sizeof(vr_sp));
            int vr_str_len = (!is_f2 && atom == JS_ATOM_length);
            if (!vr_str_len && (is_f2 || !(cu->tier >= 2 && site && ((uintptr_t)site & 1u) == 0 &&
                                           site->count >= 1 && !site->megamorphic)))
                tc_classify_str_proto(ctx, atom, &vr_sp);
            int32_t vr_try_str = (vr_str_len || vr_sp.mode) ? tb_new_label(c) : fb_lbl;
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, var_refs));
            x_mov_rm(c, X_R9, X_R9, (int32_t)(vidx * 8));
            x_mov_rm(c, X_R9, X_R9, offsetof(JSVarRef, pvalue));
            x_cmp32_mi(c, X_R9, 8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, vr_try_str);
            x_mov_rm(c, X_R8, X_R9, 0);
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            if (use_mega_direct) {
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, mg_stub);
                x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                x_jcc(c, X_CC_E, fb_lbl);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
            } else {
                tc_emit_pic_get_fast(c, &cu->tc, ctx, jrt, site, atom, bc + next_pos + 5,
                                     is_f2 | (cu->tier >= 2 ? 2 : (bc_len <= 512u ? 16 : 0)),
                                     finish_v, fb_lbl, cu->tc.exit_exception_lbl, pm_stub);
            }
            tb_bind(c, finish_v);
            if (is_f2) {
                x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_mov_mr(c, X_R13, 0, X_R8);
                x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
                x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 32);
            } else {
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
            }
            if (vr_str_len || vr_sp.mode) {
                x_jmp(c, cont);
                tb_bind(c, vr_try_str);
                x_mov32_rm(c, X_RCX, X_R9, 8);
                x_lea(c, X_RAX, X_RCX, 7);
                x_cmp32_ri(c, X_RAX, 1);
                x_jcc(c, X_CC_A, fb_lbl);
                if (vr_str_len) {
                    x_mov_rm(c, X_R8, X_R9, 0);
                    x_mov32_rm(c, X_RAX, X_R8, 0);
                    x_and32_ri(c, X_RAX, 0x7fffffff);
                    x_mov_mr(c, X_R13, 0, X_RAX);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                    x_add64_ri(c, X_R13, 16);
                } else {
                    x_mov_rm(c, X_R8, X_R9, 0);
                    tc_emit_str_proto_guard_load(c, &vr_sp, atom, fb_lbl);
                    if (is_f2) {
                        x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_store_jsval(c, X_R13, 0, X_R8, X_RCX);
                        x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 32);
                    } else {
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                    }
                }
            }
            {
                struct TJitColdGf cg;
                memset(&cg, 0, sizeof(cg));
                cg.kind = 1;
                cg.vidx = vidx;
                cg.fb_lbl = fb_lbl;
                cg.slow_gf = slow_gf;
                cg.cont = cont;
                tc_add_cold_gf(&cu->tc, cg);
            }
            tb_bind(c, cont);
            pos = next_pos + 5;
            {
                *p_pos = pos;
                return 1;
            }
        }
    }
    if (op == OP_push_this && next_pos < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos) &&
        (bc[next_pos] == OP_get_field || bc[next_pos] == OP_get_field2) &&
        ctx->rt->property_ic_mode == 1) {
        uint32_t atom = get_u32(bc + next_pos + 1);
        int is_f2 = (bc[next_pos] == OP_get_field2);
        JSPropertyICSite *site = NULL;
        if (b->property_ic != JS_IC_DISABLED) {
            if (cu->ic_slab && (next_pos >> 2) < cu->ic_slab->map_count)
                site = cu->ic_slab->map[next_pos >> 2];
            if (!site) {
                site = tc_compile_ic_site(ctx, b, bc + next_pos);
                if (js_property_ic_is_ptr(b->property_ic))
                    cu->ic_slab = b->property_ic;
            }
        }
        int has_homo_mega = (tjit_ic_is_site_ptr(site) && site->megamorphic &&
                             (tjit_ic_has_homo_mega(site, JS_IC_OWN) > 0 ||
                              (cu->tier == 1 && tjit_ic_get_homo_hint(site) != 0xFFFFu)));
        int use_mega_direct =
            (b->property_ic == JS_IC_DISABLED) ||
            (site && ((uintptr_t)site & 1u) == 0 && site->megamorphic && !has_homo_mega);
        uint8_t *mg_stub = (use_mega_direct && jrt) ? tjit_ensure_mega_get_stub(jrt) : NULL;
        uint8_t *pm_stub = (!use_mega_direct && site && ((uintptr_t)site & 1u) == 0 && jrt)
                               ? tjit_ensure_ic_poly_mega_get_stub(jrt)
                               : NULL;
        if (cu->tc.lbbv_active && cu->tc.lbbv_sid == 12) {
            if (cu->tc.lbbv_is_str && !is_f2 && tc_lbbv_str_can_fold(ctx, atom)) {
                if (atom == JS_ATOM_length) {
                    tc_vs_prepare_push_rax(&cu->tc);
                    x_mov_rm(c, X_R8, X_RBX, offsetof(TJitState, this_obj));
                    x_mov32_rm(c, X_RAX, X_R8, 0);
                    x_and32_ri(c, X_RAX, 0x7fffffff);
                    tc_vs_push_reg(&cu->tc, TJIT_VS_INT_RAX);
                } else {
                    tc_vs_push_imm(&cu->tc, 0, JS_TAG_UNDEFINED);
                }
                pos = next_pos + 5;
                {
                    *p_pos = pos;
                    return 1;
                }
            } else if (!cu->tc.lbbv_is_str && cu->tc.lbbv_shape) {
                uint32_t lslot = 0;
                JSObject *lholder = NULL;
                int lrk = tc_lbbv_resolve_shape_get(cu->tc.lbbv_shape, atom, &lslot, &lholder);
                if (lrk != TJIT_LBBV_NONE) {
                    tc_emit_known_gf_load(&cu->tc, X_RBX, offsetof(TJitState, this_obj), lrk, lslot,
                                          lholder, is_f2);
                    pos = next_pos + 5;
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
            }
        }
        if (!cu->tc.lbbv_active && cu->dfg.valid && cu->dfg.elide_gf_slot[next_pos] > 0) {
            tc_emit_known_gf_load(&cu->tc, X_RBX, offsetof(TJitState, this_obj), TJIT_LBBV_OWN,
                                  (uint32_t)(cu->dfg.elide_gf_slot[next_pos] - 1u), NULL, is_f2);
            pos = next_pos + 5;
            {
                *p_pos = pos;
                return 1;
            }
        }
        if (!cu->tc.lbbv_active && cu->dfg.valid && cu->dfg.anchor_gf_sh[next_pos] > 0 && site &&
            ((uintptr_t)site & 1u) == 0) {
            /* DFG-Lite v2 (2c): KnownShape Anchor on `this` -> tight 1-shape guard + deopt on polymorphism! */
            uint8_t ash = cu->dfg.anchor_gf_sh[next_pos];
            JSShape *exp_sh = cu->dfg.shapes[ash].shape;
            int32_t kdisp = (int32_t)(site->primary.slot * 16u);
            if (is_f2)
                tc_flush_tos(&cu->tc);
            else
                tc_vs_prepare_push_rax(&cu->tc);
            int32_t a_miss = tb_new_label(c);
            uint32_t subk = b->is_strict_mode ? 4u : 5u;
            int32_t a_deopt = tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, next_pos, -1, -1, atom,
                                          ((next_pos + 5u) << 4) | (is_f2 ? 8u : 0u) | subk);
            if (!(cu->dfg.this_obj_known[pos])) {
                x_cmp32_mi(c, X_RBX, offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, a_miss);
            }
            x_mov_rm(c, X_R8, X_RBX, offsetof(TJitState, this_obj));
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
            x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
            x_jcc(c, X_CC_NE, a_miss);
            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)exp_sh);
            x_cmp64_rr(c, X_R10, X_RCX);
            x_jcc(c, X_CC_NE, a_miss);
            x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
            x_load_jsval(c, X_RAX, X_RDX, X_R9, kdisp);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            if (is_f2) {
                x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_mov_mr(c, X_R13, 0, X_R8);
                x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
                x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 32);
            } else {
                tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
            }
            {
                struct TJitColdGf cg;
                memset(&cg, 0, sizeof(cg));
                cg.kind = 6;
                cg.strict_this = (uint8_t)b->is_strict_mode;
                cg.vs0_kind = (!is_f2 && cu->tc.vs_depth == 2) ? cu->tc.vs[0].kind : 0;
                cg.vs0_breg = cu->tc.vs[0].base_reg;
                cg.vs0_disp = cu->tc.vs[0].disp;
                cg.vs0_imm = cu->tc.vs[0].imm;
                cg.vs0_tag = cu->tc.vs[0].tag;
                cg.fb_lbl = a_miss;
                cg.slow_gf = a_deopt;
                tc_add_cold_gf(&cu->tc, cg);
            }
            pos = next_pos + 5;
            {
                *p_pos = pos;
                return 1;
            }
        }
        if ((use_mega_direct && mg_stub) || (site && ((uintptr_t)site & 1u) == 0 && pm_stub)) {
            if (is_f2)
                tc_flush_tos(&cu->tc);
            else
                tc_vs_prepare_push_rax(&cu->tc);
            uint8_t sp_x3 = (!is_f2 && cu->tc.vs_depth == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind))
                                ? cu->tc.vs[0].kind
                                : 0;
            if (use_mega_direct || has_homo_mega || tc_pic_site_has_getter(site))
                tc_sc_clear_xmm_unpinned(&cu->tc);
            int32_t cont = tb_new_label(c);
            int32_t slow_res = is_f2 ? cont : tb_new_label(c);
            int32_t fb_lbl = tb_new_label(c), fb_spilled = tb_new_label(c);
            int32_t finish_v = tb_new_label(c);
            int32_t slow_gf = tc_add_slow(&cu->tc, TJIT_SLOW_GET_FIELD, next_pos, slow_res, -1,
                                          atom, (uint32_t)is_f2);
            int32_t slow_pt = b->is_strict_mode ? -1
                                                : tc_add_slow(&cu->tc, TJIT_SLOW_PUSH_THIS, pos,
                                                              slow_gf, -1, 0, 0);
            TJitStrProtoInfo p0b_sp;
            memset(&p0b_sp, 0, sizeof(p0b_sp));
            if (b->is_strict_mode &&
                (is_f2 || !(cu->tier >= 2 && site && ((uintptr_t)site & 1u) == 0 &&
                            site->count >= 1 && !site->megamorphic))) {
                tc_classify_str_proto(ctx, atom, &p0b_sp);
            }
            int32_t p0b_try_str = p0b_sp.mode ? tb_new_label(c) : fb_lbl;

            x_cmp32_mi(c, X_RBX, offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, p0b_try_str);
            x_mov_rm(c, X_R8, X_RBX, offsetof(TJitState, this_obj));
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            if (use_mega_direct) {
                if (sp_x3)
                    tc_emit_push_vslot_code(c, sp_x3, 0, 0, 0, 0);
                x_mov_ri32(c, X_RCX, (int32_t)atom);
                x_call_stub(c, jrt, mg_stub);
                x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                x_jcc(c, X_CC_E, sp_x3 ? fb_spilled : fb_lbl);
                if (sp_x3) {
                    x_sub64_ri(c, X_R13, 16);
                    tc_emit_reload_xmm3_from_r13(c, sp_x3);
                }
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
            } else {
                tc_emit_pic_get_fast_ex(c, &cu->tc, ctx, jrt, site, atom, bc + next_pos + 5,
                                        is_f2 | (cu->tier >= 2 ? 2 : (bc_len <= 512u ? 16 : 0)),
                                        finish_v, fb_lbl, cu->tc.exit_exception_lbl, pm_stub, sp_x3,
                                        fb_spilled);
            }

            tb_bind(c, finish_v);
            if (is_f2) {
                x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
                x_mov_mr(c, X_R13, 0, X_R8);
                x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
                x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 32);
            }
            if (p0b_sp.mode) {
                x_jmp(c, cont);
                tb_bind(c, p0b_try_str);
                x_mov32_rm(c, X_RCX, X_RBX, offsetof(TJitState, this_obj) + 8);
                x_lea(c, X_RAX, X_RCX, 7);
                x_cmp32_ri(c, X_RAX, 1);
                x_jcc(c, X_CC_A, fb_lbl);
                tc_emit_str_proto_guard_load(c, &p0b_sp, atom, fb_lbl);
                if (is_f2) {
                    x_mov_rm(c, X_R8, X_RBX, offsetof(TJitState, this_obj));
                    x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_store_jsval(c, X_R13, 0, X_R8, X_RCX);
                    x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 32);
                }
            }
            {
                struct TJitColdGf cg;
                memset(&cg, 0, sizeof(cg));
                cg.kind = 2;
                cg.is_f2 = (uint8_t)is_f2;
                cg.sp_x3 = sp_x3;
                cg.strict_this = (uint8_t)b->is_strict_mode;
                cg.fb_lbl = fb_lbl;
                cg.fb_spilled = fb_spilled;
                cg.slow_res = slow_res;
                cg.slow_gf = slow_gf;
                cg.slow_pt = slow_pt;
                cg.cont = cont;
                tc_add_cold_gf(&cu->tc, cg);
            }
            tb_bind(c, cont);
            if (!is_f2)
                tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
            pos = next_pos + 5;
            {
                *p_pos = pos;
                return 1;
            }
        }
    }
#endif
    return 0;
}

static inline int tc_try_emit_slot_super_peepholes(TJitCompileCtx *cu, uint32_t *p_pos, int op,
                                                   uint32_t next_pos)
{
    JSContext *ctx = cu->ctx;
    JSRuntime *rt = cu->rt;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    uint32_t pos = *p_pos;
    (void)ctx;
    (void)rt;
    (void)jrt;
    (void)b;
    (void)bc;
    (void)bc_len;
    (void)c;
    (void)op;
    (void)next_pos;
    /* Peephole Super-Instructions (0-stack-traffic hot-loop ops for locals & args, Int32 + Float64!) */
    {
        int base1 = 0;
        uint32_t loc1 = 0, sz1 = 0;
        if (tc_decode_get_slot(bc, pos, &base1, &loc1, &sz1) && next_pos < bc_len &&
            !tc_is_boundary(cu->tc.boundaries, next_pos)) {
            int base2 = 0;
            uint32_t loc2 = 0, sz2 = 0;
            int32_t imm2 = 0;
            int nop = bc[next_pos];

            /* Pattern 0: get_slot X + get_field A (0 stack push + 0 redundant RC inc/dec!) */
#ifdef QJS_PROPERTY_IC
            /* P1c: Zero-stack, zero-DCS `<slot>.pop()` & `<slot>.push(<slot_or_imm>)` + AK1 `<slot>.slice().map/forEach` peepholes */
            if (nop == OP_get_field2 && next_pos + 5 < bc_len) {
                uint32_t cca_atom = get_u32(bc + next_pos + 1);
                uint32_t p_after_gf2 = next_pos + 5;
                if (!cu->tc.lbbv_active && !tc_is_boundary(cu->tc.boundaries, p_after_gf2)) {
                    if (p_after_gf2 + 3 <= bc_len && bc[p_after_gf2] == OP_call_method &&
                        get_u16(bc + p_after_gf2 + 1) == 0) {
                        int is_inlined_cm = 0;
                        for (uint32_t ii = 0; ii < cu->inl_plan_cnt; ii++)
                            if (cu->inl_plans[ii].call_pos == p_after_gf2) {
                                is_inlined_cm = 1;
                                break;
                            }
                        uint32_t after_cm = p_after_gf2 + 3;
                        uint8_t *pop_st =
                            (!is_inlined_cm && after_cm < cu->emit_range_hi &&
                             (!cu->dfg.valid || cu->dfg.label_xmm_mask[after_cm] == 0))
                                ? tc_try_prepare_arr_pop_push_stub(ctx, jrt, cca_atom, 0)
                                : NULL;
                        if (pop_st) {
                            tc_flush_tos(&cu->tc);
                            tc_sc_clear_xmm_unpinned(&cu->tc);
                            if (cu->tc.pc_labels[after_cm] < 0)
                                cu->tc.pc_labels[after_cm] = tb_new_label(c);
                            cu->tc.boundaries[after_cm >> 3] |= (uint8_t)(1u << (after_cm & 7));
                            int32_t pop_miss = tb_new_label(c);
                            x_cmp32_mi(c, base1, (int32_t)(loc1 * 16 + 8), JS_TAG_OBJECT);
                            x_jcc(c, X_CC_NE, pop_miss);
                            x_mov_rm(c, X_R8, base1, (int32_t)(loc1 * 16));
                            x_call_stub(c, jrt, pop_st);
                            x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                            x_jcc(c, X_CC_E, pop_miss);
                            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                            x_add64_ri(c, X_R13, 16);
                            x_jmp(c, cu->tc.pc_labels[after_cm]);
                            tb_bind(c, pop_miss);
                        }
                    } else {
                        int abase = 0;
                        uint32_t aloc = 0, asz = 0;
                        int arg_mode = 0; /* 1 = slot, 2 = imm */
                        int32_t aimm = 0, atag = JS_TAG_INT;
                        uint8_t aop0 = bc[p_after_gf2];
                        if (tc_decode_get_slot(bc, p_after_gf2, &abase, &aloc, &asz)) {
                            arg_mode = 1;
                        } else if (aop0 >= OP_push_minus1 && aop0 <= OP_push_7) {
                            arg_mode = 2;
                            asz = 1;
                            aimm = (int32_t)aop0 - (int32_t)OP_push_0;
                        } else if (aop0 == OP_push_i8 && p_after_gf2 + 2 <= bc_len) {
                            arg_mode = 2;
                            asz = 2;
                            aimm = (int8_t)bc[p_after_gf2 + 1];
                        } else if (aop0 == OP_push_i16 && p_after_gf2 + 3 <= bc_len) {
                            arg_mode = 2;
                            asz = 3;
                            aimm = (int16_t)get_u16(bc + p_after_gf2 + 1);
                        } else if (aop0 == OP_push_i32 && p_after_gf2 + 5 <= bc_len) {
                            arg_mode = 2;
                            asz = 5;
                            aimm = (int32_t)get_u32(bc + p_after_gf2 + 1);
                        } else if (aop0 == OP_push_true || aop0 == OP_push_false) {
                            arg_mode = 2;
                            asz = 1;
                            aimm = (aop0 == OP_push_true) ? 1 : 0;
                            atag = JS_TAG_BOOL;
                        } else if (aop0 == OP_null || aop0 == OP_undefined) {
                            arg_mode = 2;
                            asz = 1;
                            aimm = 0;
                            atag = (aop0 == OP_null) ? JS_TAG_NULL : JS_TAG_UNDEFINED;
                        }
                        uint32_t p_cm = p_after_gf2 + asz;
                        if (arg_mode != 0 && p_cm + 3 < bc_len &&
                            !tc_is_boundary(cu->tc.boundaries, p_cm) &&
                            bc[p_cm] == OP_call_method && get_u16(bc + p_cm + 1) == 1) {
                            int is_inlined_cm = 0;
                            for (uint32_t ii = 0; ii < cu->inl_plan_cnt; ii++)
                                if (cu->inl_plans[ii].call_pos == p_cm) {
                                    is_inlined_cm = 1;
                                    break;
                                }
                            uint32_t after_cm = p_cm + 3;
                            int fuse_drop =
                                (after_cm + 1 < cu->emit_range_hi && bc[after_cm] == OP_drop &&
                                 cu->tc.pc_labels[after_cm] < 0 &&
                                 !tc_is_boundary(cu->tc.boundaries, after_cm));
                            uint32_t join_pc = fuse_drop ? (after_cm + 1) : after_cm;
                            uint8_t *push_st =
                                (!is_inlined_cm && join_pc < cu->emit_range_hi &&
                                 (!cu->dfg.valid || cu->dfg.label_xmm_mask[join_pc] == 0))
                                    ? tc_try_prepare_arr_pop_push_stub(ctx, jrt, cca_atom, 1)
                                    : NULL;
                            if (push_st) {
                                tc_flush_tos(&cu->tc);
                                tc_sc_clear_xmm_unpinned(&cu->tc);
                                if (cu->tc.pc_labels[join_pc] < 0)
                                    cu->tc.pc_labels[join_pc] = tb_new_label(c);
                                cu->tc.boundaries[join_pc >> 3] |= (uint8_t)(1u << (join_pc & 7));
                                int32_t push_miss = tb_new_label(c);
                                x_cmp32_mi(c, base1, (int32_t)(loc1 * 16 + 8), JS_TAG_OBJECT);
                                x_jcc(c, X_CC_NE, push_miss);
                                x_mov_rm(c, X_R8, base1, (int32_t)(loc1 * 16));
                                if (arg_mode == 1) {
                                    x_load_jsval(c, X_RAX, X_RDX, abase, (int32_t)(aloc * 16));
                                    x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                                    x_jcc(c, X_CC_E, push_miss);
                                } else {
                                    x_mov_ri32(c, X_RAX, aimm);
                                    x_mov_ri32(c, X_RDX, atag);
                                }
                                x_call_stub(c, jrt, push_st);
                                x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                                x_jcc(c, X_CC_E, push_miss);
                                if (!fuse_drop) {
                                    x_mov32_mr(c, X_R13, 0, X_RAX);
                                    x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                                    x_add64_ri(c, X_R13, 16);
                                }
                                x_jmp(c, cu->tc.pc_labels[join_pc]);
                                tb_bind(c, push_miss);
                            }
                        }
                    }
                }
            }
            if (nop == OP_get_field || nop == OP_get_field2) {
                int is_f2 = (nop == OP_get_field2);
                uint32_t atom = get_u32(bc + next_pos + 1);
                JSPropertyICSite *site = NULL;
                if (ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED) {
                    if (cu->ic_slab && (next_pos >> 2) < cu->ic_slab->map_count)
                        site = cu->ic_slab->map[next_pos >> 2];
                    if (!site) {
                        site = tc_compile_ic_site(ctx, b, bc + next_pos);
                        if (js_property_ic_is_ptr(b->property_ic))
                            cu->ic_slab = b->property_ic;
                    }
                }
                int has_homo_mega = (tjit_ic_is_site_ptr(site) && site->megamorphic &&
                                     (tjit_ic_has_homo_mega(site, JS_IC_OWN) > 0 ||
                                      (cu->tier == 1 && tjit_ic_get_homo_hint(site) != 0xFFFFu)));
                int use_mega_direct =
                    (ctx->rt->property_ic_mode == 1 && b->property_ic == JS_IC_DISABLED) ||
                    (site && ((uintptr_t)site & 1u) == 0 && site->megamorphic && !has_homo_mega);
                uint8_t *mg_stub = (use_mega_direct && jrt) ? tjit_ensure_mega_get_stub(jrt) : NULL;
                uint8_t *pm_stub = (!use_mega_direct && site && ((uintptr_t)site & 1u) == 0 && jrt)
                                       ? tjit_ensure_ic_poly_mega_get_stub(jrt)
                                       : NULL;
                if (cu->tc.lbbv_active &&
                    ((base1 == X_R15) ? (8u + loc1) : loc1) == cu->tc.lbbv_sid) {
                    if (cu->tc.lbbv_is_str && !is_f2 && tc_lbbv_str_can_fold(ctx, atom)) {
                        if (atom == JS_ATOM_length) {
                            tc_vs_prepare_push_rax(&cu->tc);
                            x_mov_rm(c, X_R8, base1, (int32_t)(loc1 * 16));
                            x_mov32_rm(c, X_RAX, X_R8, 0);
                            x_and32_ri(c, X_RAX, 0x7fffffff);
                            tc_vs_push_reg(&cu->tc, TJIT_VS_INT_RAX);
                        } else {
                            tc_vs_push_imm(&cu->tc, 0, JS_TAG_UNDEFINED);
                        }
                        pos = next_pos + 5;
                        {
                            *p_pos = pos;
                            return 1;
                        }
                    } else if (!cu->tc.lbbv_is_str && cu->tc.lbbv_shape) {
                        uint32_t lslot = 0;
                        JSObject *lholder = NULL;
                        int lrk =
                            tc_lbbv_resolve_shape_get(cu->tc.lbbv_shape, atom, &lslot, &lholder);
                        if (lrk != TJIT_LBBV_NONE) {
                            tc_emit_known_gf_load(&cu->tc, base1, (int32_t)(loc1 * 16), lrk, lslot,
                                                  lholder, is_f2);
                            pos = next_pos + 5;
                            {
                                *p_pos = pos;
                                return 1;
                            }
                        }
                    }
                }
                if (!cu->tc.lbbv_active && cu->dfg.valid && cu->dfg.elide_gf_slot[next_pos] > 0) {
                    tc_emit_known_gf_load(&cu->tc, base1, (int32_t)(loc1 * 16), TJIT_LBBV_OWN,
                                          (uint32_t)(cu->dfg.elide_gf_slot[next_pos] - 1u), NULL,
                                          is_f2);
                    pos = next_pos + 5;
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
                if (!cu->tc.lbbv_active && cu->dfg.valid && cu->dfg.anchor_gf_sh[next_pos] > 0 &&
                    site && ((uintptr_t)site & 1u) == 0) {
                    /* DFG-Lite v2 (2c): KnownShape Anchor on slot -> tight 1-shape guard + deopt on polymorphism! */
                    uint8_t ash = cu->dfg.anchor_gf_sh[next_pos];
                    JSShape *exp_sh = cu->dfg.shapes[ash].shape;
                    int32_t kdisp = (int32_t)(site->primary.slot * 16u);
                    TJitSlotEntry *se_obj = tc_sc_get_or_alloc(&cu->tc, base1 == X_R15, loc1);
                    int already_obj = (se_obj && se_obj->ktag == TJIT_KTAG_OBJECT);
                    if (is_f2)
                        tc_flush_tos(&cu->tc);
                    else
                        tc_vs_prepare_push_rax(&cu->tc);
                    int32_t a_miss = tb_new_label(c);
                    int32_t a_deopt =
                        tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, next_pos, -1, -1, atom,
                                    ((next_pos + 5u) << 4) | (is_f2 ? 8u : 0u) | 4u);
                    if (!already_obj) {
                        x_cmp32_mi(c, base1, (int32_t)(loc1 * 16 + 8), JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, a_miss);
                    }
                    x_mov_rm(c, X_R8, base1, (int32_t)(loc1 * 16));
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
                    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
                    x_jcc(c, X_CC_NE, a_miss);
                    x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)exp_sh);
                    x_cmp64_rr(c, X_R10, X_RCX);
                    x_jcc(c, X_CC_NE, a_miss);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
                    x_load_jsval(c, X_RAX, X_RDX, X_R9, kdisp);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    if (se_obj && !se_obj->pinned) {
                        se_obj->ktag = TJIT_KTAG_OBJECT;
                        se_obj->xmm = -1;
                    }
                    if (is_f2) {
                        x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_mov_mr(c, X_R13, 0, X_R8);
                        x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
                        x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 32);
                    } else {
                        tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
                    }
                    {
                        struct TJitColdGf cg;
                        memset(&cg, 0, sizeof(cg));
                        cg.kind = 5;
                        cg.base_reg = (uint8_t)base1;
                        cg.disp = (int32_t)(loc1 * 16);
                        cg.vs0_kind = (!is_f2 && cu->tc.vs_depth == 2) ? cu->tc.vs[0].kind : 0;
                        cg.vs0_breg = cu->tc.vs[0].base_reg;
                        cg.vs0_disp = cu->tc.vs[0].disp;
                        cg.vs0_imm = cu->tc.vs[0].imm;
                        cg.vs0_tag = cu->tc.vs[0].tag;
                        cg.fb_lbl = a_miss;
                        cg.slow_gf = a_deopt;
                        tc_add_cold_gf(&cu->tc, cg);
                    }
                    pos = next_pos + 5;
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
                if ((use_mega_direct && mg_stub) ||
                    (site && ((uintptr_t)site & 1u) == 0 && pm_stub)) {
                    if (is_f2)
                        tc_flush_tos(&cu->tc);
                    else
                        tc_vs_prepare_push_rax(&cu->tc);
                    uint8_t sp_x3 =
                        (!is_f2 && cu->tc.vs_depth == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind))
                            ? cu->tc.vs[0].kind
                            : 0;
                    if (use_mega_direct || has_homo_mega || tc_pic_site_has_getter(site))
                        tc_sc_clear_xmm_unpinned(&cu->tc);
                    int32_t cont = tb_new_label(c);
                    int32_t slow_res = is_f2 ? cont : tb_new_label(c);
                    int32_t fb_lbl = tb_new_label(c), fb_spilled = tb_new_label(c);
                    int32_t finish_v = tb_new_label(c);
                    int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_GET_FIELD, next_pos, slow_res, -1,
                                               atom, (uint32_t)is_f2);
                    TJitStrProtoInfo p1_sp;
                    memset(&p1_sp, 0, sizeof(p1_sp));
                    if (is_f2 || !(cu->tier >= 2 && site && ((uintptr_t)site & 1u) == 0 &&
                                   site->count >= 1 && !site->megamorphic)) {
                        tc_classify_str_proto(ctx, atom, &p1_sp);
                    }
                    int32_t p1_try_str = p1_sp.mode ? tb_new_label(c) : fb_lbl;

                    {
                        TJitSlotEntry *se_p0 = tc_sc_find(&cu->tc, base1 == X_R15, loc1);
                        if (!(se_p0 && se_p0->ktag == TJIT_KTAG_OBJECT)) {
                            x_cmp32_mi(c, base1, (int32_t)(loc1 * 16 + 8), JS_TAG_OBJECT);
                            x_jcc(c, X_CC_NE, p1_try_str);
                        }
                    }
                    x_mov_rm(c, X_R8, base1, (int32_t)(loc1 * 16));
                    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
                    if (use_mega_direct) {
                        if (sp_x3)
                            tc_emit_push_vslot_code(c, sp_x3, 0, 0, 0, 0);
                        x_mov_ri32(c, X_RCX, (int32_t)atom);
                        x_call_stub(c, jrt, mg_stub);
                        x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
                        x_jcc(c, X_CC_E, sp_x3 ? fb_spilled : fb_lbl);
                        if (sp_x3) {
                            x_sub64_ri(c, X_R13, 16);
                            tc_emit_reload_xmm3_from_r13(c, sp_x3);
                        }
                        tc_sc_emit_reload_live_xmm(c, &cu->tc);
                    } else {
                        tc_emit_pic_get_fast_ex(
                            c, &cu->tc, ctx, jrt, site, atom, bc + next_pos + 5,
                            is_f2 | (cu->tier >= 2 ? 2 : (bc_len <= 512u ? 16 : 0)), finish_v,
                            fb_lbl, cu->tc.exit_exception_lbl, pm_stub, sp_x3, fb_spilled);
                    }

                    tb_bind(c, finish_v);
                    if (is_f2) {
                        x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
                        x_mov_mr(c, X_R13, 0, X_R8);
                        x_mov_mi32(c, X_R13, 8, JS_TAG_OBJECT);
                        x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 32);
                    }
                    if (p1_sp.mode) {
                        x_jmp(c, cont);
                        tb_bind(c, p1_try_str);
                        x_mov32_rm(c, X_RCX, base1, (int32_t)(loc1 * 16 + 8));
                        x_lea(c, X_RAX, X_RCX, 7);
                        x_cmp32_ri(c, X_RAX, 1);
                        x_jcc(c, X_CC_A, fb_lbl);
                        tc_emit_str_proto_guard_load(c, &p1_sp, atom, fb_lbl);
                        if (is_f2) {
                            x_mov_rm(c, X_R8, base1, (int32_t)(loc1 * 16));
                            x_add32_mi(c, X_R8, TJIT_RC_OFF, 1);
                            x_store_jsval(c, X_R13, 0, X_R8, X_RCX);
                            x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                            x_add64_ri(c, X_R13, 32);
                        }
                    }
                    {
                        struct TJitColdGf cg;
                        memset(&cg, 0, sizeof(cg));
                        cg.kind = 3;
                        cg.is_f2 = (uint8_t)is_f2;
                        cg.sp_x3 = sp_x3;
                        cg.base_reg = (uint8_t)base1;
                        cg.disp = (int32_t)(loc1 * 16);
                        cg.fb_lbl = fb_lbl;
                        cg.fb_spilled = fb_spilled;
                        cg.slow_res = slow_res;
                        cg.slow_gf = slow;
                        cg.cont = cont;
                        tc_add_cold_gf(&cu->tc, cg);
                    }
                    tb_bind(c, cont);
                    if (!is_f2)
                        tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
                    pos = next_pos + 5;
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
            }
#endif

            /* G5-1b Super-Fusion: Prefix ++slot/--slot (`get_slot X + (inc|dec) + set_slot X`) &
                 * Postfix slot++/slot-- (`get_slot X + (post_inc|post_dec) + put_slot X`) -> zero [R13] stack! */
            if ((nop == OP_inc || nop == OP_dec || nop == OP_post_inc || nop == OP_post_dec) &&
                next_pos + 1 < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos + 1)) {
                int is_post = (nop == OP_post_inc || nop == OP_post_dec);
                int is_inc = (nop == OP_inc || nop == OP_post_inc);
                int sbase = 0;
                uint32_t sloc = 0, ssz = 0;
                int matched_st = is_post
                                     ? tc_decode_put_slot(bc, next_pos + 1, &sbase, &sloc, &ssz)
                                     : tc_decode_set_slot(bc, next_pos + 1, &sbase, &sloc, &ssz);
                if (matched_st && sbase == base1 && sloc == loc1 &&
                    tc_can_borrow_slot(&cu->tc, base1 == X_R15, loc1)) {
                    uint32_t after_inc = next_pos + 1 + ssz;
                    int is_a1 = (base1 == X_R15);
                    int32_t disp1 = (int32_t)(loc1 * 16);
                    /* If any VS slot borrowed the SAME slot (e.g. x + (++x)), unborrow to [R13], then prepare RAX push! */
                    tc_vs_unborrow_slot(&cu->tc, (uint8_t)base1, disp1);
                    tc_vs_prepare_push_rax(&cu->tc);
                    uint8_t sv_d = (uint8_t)cu->tc.vs_depth;
                    uint8_t sv_k = sv_d ? cu->tc.vs[0].kind : 0;
                    uint8_t sv_br = sv_d ? cu->tc.vs[0].base_reg : 0;
                    int32_t sv_dp = sv_d ? cu->tc.vs[0].disp : 0;
                    int32_t sv_im = sv_d ? cu->tc.vs[0].imm : 0;
                    int32_t sv_tg = sv_d ? cu->tc.vs[0].tag : 0;
                    int sv_in_x3 = (sv_d == 1 && tc_vs_uses_xmm3(sv_k));
                    TJitSlotEntry *se1 = tc_sc_get_or_alloc(&cu->tc, is_a1, loc1);
                    int32_t p_cont = tb_new_label(c), p_fb = tb_new_label(c),
                            p_sres = tb_new_label(c);
                    int32_t p_slow =
                        tc_add_slow(&cu->tc, is_post ? TJIT_SLOW_POST_INC_DEC : TJIT_SLOW_BINOP,
                                    next_pos, p_sres, -1, (uint32_t)nop, 0);
                    if (se1 && se1->ktag == TJIT_KTAG_INT) {
                        if (se1->xmm >= 4)
                            x_movd_rx(c, X_RAX, se1->xmm);
                        else
                            x_mov32_rm(c, X_RAX, base1, disp1);
                    } else {
                        x_cmp32_mi(c, base1, disp1 + 8, JS_TAG_INT);
                        x_jcc(c, X_CC_NE, p_fb);
                        x_mov32_rm(c, X_RAX, base1, disp1);
                    }
                    if (is_post) {
                        x_mov32_rr(c, X_RCX, X_RAX);
                        if (is_inc)
                            x_add32_ri(c, X_RCX, 1);
                        else
                            x_sub32_ri(c, X_RCX, 1);
                        x_jcc(c, X_CC_O, p_fb);
                        x_mov32_mr(c, base1, disp1, X_RCX);
                        if (se1) {
                            se1->ktag = TJIT_KTAG_INT;
                            int xr = tc_sc_assign_xmm(&cu->tc, se1);
                            if (xr >= 4)
                                x_movd_xr(c, xr, X_RCX);
                        }
                    } else {
                        if (is_inc)
                            x_add32_ri(c, X_RAX, 1);
                        else
                            x_sub32_ri(c, X_RAX, 1);
                        x_jcc(c, X_CC_O, p_fb);
                        x_mov32_mr(c, base1, disp1, X_RAX);
                        if (se1) {
                            se1->ktag = TJIT_KTAG_INT;
                            int xr = tc_sc_assign_xmm(&cu->tc, se1);
                            if (xr >= 4)
                                x_movd_xr(c, xr, X_RAX);
                        }
                    }
                    {
                        uint8_t g5_sp_mode = cu->dfg.valid ? cu->dfg.spec_int_pc[pos] : 0u;
                        if (!g5_sp_mode) {
                            x_movsxd(c, X_RAX, X_RAX);
                            x_xor32_rr(c, X_RDX, X_RDX);
                        }
                        x_jmp(c, p_cont);

                        tb_bind(c, p_fb);
                        if (sv_in_x3)
                            tc_emit_push_vslot_code(c, sv_k, 0, 0, 0, 0);
                        x_load_jsval(c, X_RAX, X_RDX, base1, disp1);
                        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                        x_jmp(c, p_slow);

                        tb_bind(c, p_sres);
                        {
                            int32_t fr_done = tb_new_label(c);
                            int32_t sl_fr = tc_add_slow(
                                &cu->tc, is_a1 ? TJIT_SLOW_FREE_ARG : TJIT_SLOW_FREE_LOC,
                                next_pos + 1, fr_done, -1, loc1, 0);
                            if (is_post) {
                                x_sub64_ri(c, X_R13, 16);
                                x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
                            } else {
                                x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
                                x_dup_if_ref(c, X_RCX, X_R8, TJIT_RC_OFF);
                            }
                            x_load_jsval(c, X_RAX, X_RDX, base1, disp1);
                            x_store_jsval(c, base1, disp1, X_RCX, X_R8);
                            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, sl_fr);
                            tb_bind(c, fr_done);
                            if (g5_sp_mode == 1u) {
                                int32_t g5_deopt =
                                    tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, after_inc, -1, -1, 0,
                                                after_inc << 4);
                                if (sv_d == 1 && !sv_in_x3) {
                                    x_sub64_ri(c, X_R13, 16);
                                    x_load_jsval(c, X_R9, X_R10, X_R13, 0);
                                    tc_emit_push_vslot_code(c, sv_k, sv_br, sv_dp, sv_im, sv_tg);
                                    x_store_jsval(c, X_R13, 0, X_R9, X_R10);
                                    x_add64_ri(c, X_R13, 16);
                                }
                                x_jmp(c, g5_deopt);
                            }
                            x_sub64_ri(c, X_R13, 16);
                            x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                            if (sv_in_x3) {
                                x_sub64_ri(c, X_R13, 16);
                                tc_emit_reload_xmm3_from_r13(c, sv_k);
                            }
                        }
                        tb_bind(c, p_cont);
                        if (se1 && !se1->pinned && !g5_sp_mode) {
                            se1->valid = 0;
                            se1->xmm = -1;
                        }
                        tc_vs_push_reg(&cu->tc, g5_sp_mode ? TJIT_VS_INT_RAX : TJIT_VS_VAL_REG);
                    }
                    pos = after_inc;
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
            }

            /* Pattern 1: get_slot X + put_loc Y (direct move, 0 stack traffic + XMM/Known-Tag propagation!) */
            if (tc_decode_put_loc(bc, next_pos, &loc2, &sz2)) {
                if (cu->tc.vs_depth > 0)
                    tc_flush_tos(&cu->tc);
                if (base1 == X_R14 && loc1 == loc2) {
                    pos = next_pos + sz2;
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
                TJitSlotEntry *se_src = tc_sc_find(&cu->tc, base1 == X_R15, loc1);
                TJitSlotEntry *se_dst = tc_sc_get_or_alloc(&cu->tc, 0, loc2);
                int dst_nonref = (se_dst && tc_sc_ktag_is_nonref(se_dst->ktag));
                if (se_src && (se_src->ktag == TJIT_KTAG_INT || se_src->ktag == TJIT_KTAG_F64) &&
                    (!se_dst || !se_dst->pinned || se_dst->ktag == se_src->ktag)) {
                    int32_t cont = tb_new_label(c);
                    int32_t slow = dst_nonref ? -1
                                              : tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, next_pos,
                                                            cont, -1, loc2, 0);
                    if (!dst_nonref)
                        x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(loc2 * 16));
                    if (se_src->ktag == TJIT_KTAG_INT) {
                        if (se_src->xmm >= 4)
                            x_movd_rx(c, X_RCX, se_src->xmm);
                        else
                            x_mov32_rm(c, X_RCX, base1, (int32_t)(loc1 * 16));
                        x_mov32_mr(c, X_R14, (int32_t)(loc2 * 16), X_RCX);
                        if (!se_dst || se_dst->ktag != TJIT_KTAG_INT)
                            x_mov_mi32(c, X_R14, (int32_t)(loc2 * 16 + 8), JS_TAG_INT);
                        if (se_dst) {
                            se_dst->ktag = TJIT_KTAG_INT;
                            int xr = tc_sc_assign_xmm(&cu->tc, se_dst);
                            if (xr >= 4) {
                                if (se_src->xmm >= 4)
                                    x_movapd_xx(c, xr, se_src->xmm);
                                else
                                    x_movd_xr(c, xr, X_RCX);
                            }
                        }
                    } else {
                        int xr_s = se_src->xmm;
                        if (xr_s >= 4) {
                            x_movsd_mr(c, X_R14, (int32_t)(loc2 * 16), xr_s);
                        } else {
                            x_mov_rm(c, X_RCX, base1, (int32_t)(loc1 * 16));
                            x_mov_mr(c, X_R14, (int32_t)(loc2 * 16), X_RCX);
                        }
                        if (!se_dst || se_dst->ktag != TJIT_KTAG_F64)
                            x_mov_mi32(c, X_R14, (int32_t)(loc2 * 16 + 8), JS_TAG_FLOAT64);
                        if (se_dst) {
                            se_dst->ktag = TJIT_KTAG_F64;
                            int xr = tc_sc_assign_xmm(&cu->tc, se_dst);
                            if (xr >= 4) {
                                if (xr_s >= 4)
                                    x_movapd_xx(c, xr, xr_s);
                                else
                                    x_movq_xr(c, xr, X_RCX);
                            }
                        }
                    }
                    if (!dst_nonref)
                        x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                    tb_bind(c, cont);
                    pos = next_pos + sz2;
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
                int32_t cont = tb_new_label(c);
                int32_t slow = dst_nonref ? -1
                                          : tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, next_pos, cont,
                                                        -1, loc2, 0);
                x_load_jsval(c, X_RCX, X_R8, base1, (int32_t)(loc1 * 16));
                x_dup_if_ref(c, X_RCX, X_R8, TJIT_RC_OFF);
                if (!dst_nonref)
                    x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(loc2 * 16));
                x_store_jsval(c, X_R14, (int32_t)(loc2 * 16), X_RCX, X_R8);
                if (!dst_nonref)
                    x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                tb_bind(c, cont);
                if (se_dst) {
                    if (se_dst->pinned == 2 && se_dst->xmm >= 4) {
                        if (se_dst->ktag == TJIT_KTAG_F64)
                            x_movq_xr(c, se_dst->xmm, X_RCX);
                        else
                            x_movd_xr(c, se_dst->xmm, X_RCX);
                    } else if (!se_dst->pinned) {
                        se_dst->ktag = se_src ? se_src->ktag : TJIT_KTAG_UNKNOWN;
                        se_dst->xmm = -1;
                        if (se_dst->ktag == TJIT_KTAG_UNKNOWN)
                            se_dst->valid = 0;
                    }
                }
                pos = next_pos + sz2;
                {
                    *p_pos = pos;
                    return 1;
                }
            }
            /* Pattern 2, 2b, 2c & 5: get_slot X + get_slot Y + ... */
            if (cu->tc.vs_depth <= 1 && tc_decode_get_slot(bc, next_pos, &base2, &loc2, &sz2)) {
                uint32_t p2 = next_pos + sz2;
                if (p2 < bc_len && !tc_is_boundary(cu->tc.boundaries, p2)) {
                    int op2 = bc[p2];
                    int cc = tc_cmp_to_x86_cc(op2);
                    if (cu->tc.vs_depth == 0 && cc >= 0) {
                        uint32_t p3 = p2 + (uint32_t)tc_opcode_size(op2);
                        if (p3 < bc_len && !tc_is_boundary(cu->tc.boundaries, p3)) {
                            int op3 = bc[p3];
                            if (op3 == OP_if_false || op3 == OP_if_false8 || op3 == OP_if_true ||
                                op3 == OP_if_true8) {
                                int32_t br_tgt = tc_branch_target(bc, p3, op3);
                                int32_t br_lbl = cu->tc.pc_labels[br_tgt];
                                int is_if_false = (op3 == OP_if_false || op3 == OP_if_false8);
                                int taken_cc = is_if_false ? (cc ^ 1) : cc;
                                int32_t fall_lbl = tb_new_label(c);
                                int32_t f64_lbl = tb_new_label(c);
                                int32_t fb_lbl = tb_new_label(c);
                                {
                                    TJitSlotEntry *se1 = tc_sc_find(&cu->tc, base1 == X_R15, loc1);
                                    TJitSlotEntry *se2 = tc_sc_find(&cu->tc, base2 == X_R15, loc2);
                                    if (se1 && se2 && se1->ktag == TJIT_KTAG_INT &&
                                        se2->ktag == TJIT_KTAG_INT) {
                                        if (se1->xmm >= 4)
                                            x_movd_rx(c, X_RAX, se1->xmm);
                                        else
                                            x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                        if (se2->xmm >= 4)
                                            x_movd_rx(c, X_RCX, se2->xmm);
                                        else
                                            x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                        x_cmp32_rr(c, X_RAX, X_RCX);
                                        x_jcc(c, taken_cc, br_lbl);
                                        pos = p3 + (uint32_t)tc_opcode_size(op3);
                                        {
                                            *p_pos = pos;
                                            return 1;
                                        }
                                    }
                                    if (se1 && se2 &&
                                        (se1->ktag == TJIT_KTAG_F64 ||
                                         se1->ktag == TJIT_KTAG_INT) &&
                                        (se2->ktag == TJIT_KTAG_F64 ||
                                         se2->ktag == TJIT_KTAG_INT)) {
                                        int x1 = 1, x2 = 2;
                                        if (se1->ktag == TJIT_KTAG_F64 && se1->xmm >= 4)
                                            x1 = se1->xmm;
                                        else if (se1->ktag == TJIT_KTAG_F64)
                                            x_movsd_rm(c, 1, base1, (int32_t)(loc1 * 16));
                                        else if (se1->xmm >= 4) {
                                            x_movd_rx(c, X_RAX, se1->xmm);
                                            x_cvtsi2sd(c, 1, X_RAX);
                                        } else
                                            x_cvtsi2sd_rm(c, 1, base1, (int32_t)(loc1 * 16));
                                        if (se2->ktag == TJIT_KTAG_F64 && se2->xmm >= 4)
                                            x2 = se2->xmm;
                                        else if (se2->ktag == TJIT_KTAG_F64)
                                            x_movsd_rm(c, 2, base2, (int32_t)(loc2 * 16));
                                        else if (se2->xmm >= 4) {
                                            x_movd_rx(c, X_RCX, se2->xmm);
                                            x_cvtsi2sd(c, 2, X_RCX);
                                        } else
                                            x_cvtsi2sd_rm(c, 2, base2, (int32_t)(loc2 * 16));
                                        x_ucomisd(c, x1, x2);
                                        int is_neq = (op2 == OP_neq || op2 == OP_strict_neq);
                                        int nan_br = is_if_false ? !is_neq : is_neq;
                                        x_jcc(c, TJIT_CC_FP_NAN, nan_br ? br_lbl : fall_lbl);
                                        int fcc = (op2 == OP_lt)                          ? X_CC_B
                                                  : (op2 == OP_lte)                       ? X_CC_BE
                                                  : (op2 == OP_gt)                        ? X_CC_A
                                                  : (op2 == OP_gte)                       ? X_CC_AE
                                                  : (op2 == OP_eq || op2 == OP_strict_eq) ? X_CC_E
                                                                                          : X_CC_NE;
                                        x_jcc(c, is_if_false ? (fcc ^ 1) : fcc, br_lbl);
                                        tb_bind(c, fall_lbl);
                                        pos = p3 + (uint32_t)tc_opcode_size(op3);
                                        {
                                            *p_pos = pos;
                                            return 1;
                                        }
                                    }
                                }
                                int32_t slow =
                                    tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, p2, fall_lbl, br_lbl,
                                                (uint32_t)op2, (uint32_t)is_if_false);
                                x_mov32_rm(c, X_RDX, base1, (int32_t)(loc1 * 16 + 8));
                                x_mov32_rm(c, X_R8, base2, (int32_t)(loc2 * 16 + 8));
                                x_mov32_rr(c, X_R9, X_RDX);
                                x_or32_rr(c, X_R9, X_R8);
                                x_test32_rr(c, X_R9, X_R9);
                                x_jcc(c, X_CC_NE, f64_lbl);
                                x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                x_cmp32_rr(c, X_RAX, X_RCX);
                                x_jcc(c, taken_cc, br_lbl);
                                x_jmp(c, fall_lbl);

                                /* Inline Non-Int32 Equality (Symbol/Object/Null/Undef/Bool/String, ZERO RC RMW!) + SSE2 Float64! */
                                tb_bind(c, f64_lbl);
                                if (op2 == OP_strict_eq || op2 == OP_strict_neq || op2 == OP_eq ||
                                    op2 == OP_neq) {
                                    int is_strict = (op2 == OP_strict_eq || op2 == OP_strict_neq);
                                    int is_neq = (op2 == OP_neq || op2 == OP_strict_neq);
                                    int32_t eq_true_lbl = is_if_false
                                                              ? (is_neq ? br_lbl : fall_lbl)
                                                              : (is_neq ? fall_lbl : br_lbl);
                                    int32_t eq_false_lbl = is_if_false
                                                               ? (is_neq ? fall_lbl : br_lbl)
                                                               : (is_neq ? br_lbl : fall_lbl);
                                    int32_t same_t = tb_new_label(c), try_f64_p = tb_new_label(c);
                                    int32_t chk_ptr = tb_new_label(c), ptr_cmp = tb_new_label(c),
                                            chk_str = tb_new_label(c);
                                    int32_t str_diff = tb_new_label(c),
                                            str_eq_len = tb_new_label(c);
                                    x_cmp32_rr(c, X_RDX, X_R8);
                                    x_jcc(c, X_CC_E, same_t);
                                    if (is_strict) {
                                        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                                        x_jcc(c, X_CC_E, try_f64_p);
                                        x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
                                        x_jcc(c, X_CC_E, try_f64_p);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
                                        x_jcc(c, X_CC_E, fb_lbl);
                                        x_cmp32_ri(c, X_R8, JS_TAG_STRING_ROPE);
                                        x_jcc(c, X_CC_E, fb_lbl);
                                        x_jmp(c, eq_false_lbl);
                                    } else {
                                        int32_t b_nu = tb_new_label(c), a_nu = tb_new_label(c);
                                        size_t hdda_off = 0;
                                        uint8_t hdda_mask = 0;
                                        {
                                            hdda_off = tjit_bf_layout()->obj_htmldda_off;
                                            hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
                                        }
                                        x_cmp32_ri(c, X_R8, JS_TAG_NULL);
                                        x_jcc(c, X_CC_E, b_nu);
                                        x_cmp32_ri(c, X_R8, JS_TAG_UNDEFINED);
                                        x_jcc(c, X_CC_E, b_nu);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                                        x_jcc(c, X_CC_E, a_nu);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                                        x_jcc(c, X_CC_NE, try_f64_p);
                                        /* a is null/undef, b is NOT null/undef */
                                        tb_bind(c, a_nu);
                                        if (hdda_mask) {
                                            int32_t nb_obj = tb_new_label(c);
                                            x_cmp32_ri(c, X_R8, JS_TAG_OBJECT);
                                            x_jcc(c, X_CC_NE, nb_obj);
                                            x_mov_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                            x_test8_mi(c, X_RCX, (int32_t)hdda_off, hdda_mask);
                                            x_jcc(c, X_CC_NE, fb_lbl);
                                            tb_bind(c, nb_obj);
                                        }
                                        x_jmp(c, eq_false_lbl);
                                        /* b is null/undef */
                                        tb_bind(c, b_nu);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                                        x_jcc(c, X_CC_E, eq_true_lbl);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                                        x_jcc(c, X_CC_E, eq_true_lbl);
                                        if (hdda_mask) {
                                            int32_t na_obj = tb_new_label(c);
                                            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                                            x_jcc(c, X_CC_NE, na_obj);
                                            x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                            x_test8_mi(c, X_RAX, (int32_t)hdda_off, hdda_mask);
                                            x_jcc(c, X_CC_NE, fb_lbl);
                                            tb_bind(c, na_obj);
                                        }
                                        x_jmp(c, eq_false_lbl);
                                    }
                                    tb_bind(c, same_t);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
                                    x_jcc(c, X_CC_E, ptr_cmp);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                                    x_jcc(c, X_CC_NE, chk_ptr);
                                    tb_bind(c, ptr_cmp);
                                    x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                    x_mov_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                    x_cmp64_rr(c, X_RAX, X_RCX);
                                    x_jcc(c, X_CC_E, eq_true_lbl);
                                    x_jmp(c, eq_false_lbl);

                                    tb_bind(c, chk_ptr);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                                    x_jcc(c, X_CC_E, eq_true_lbl);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                                    x_jcc(c, X_CC_E, eq_true_lbl);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_BOOL);
                                    x_jcc(c, X_CC_NE, chk_str);
                                    x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                    x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                    x_cmp32_rr(c, X_RAX, X_RCX);
                                    x_jcc(c, X_CC_E, eq_true_lbl);
                                    x_jmp(c, eq_false_lbl);

                                    tb_bind(c, chk_str);
                                    {
                                        int32_t chk_s_or_bi = tb_new_label(c),
                                                do_p2_call = tb_new_label(c);
                                        (void)str_diff;
                                        (void)str_eq_len;
                                        x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
                                        x_jcc(c, X_CC_NE, chk_s_or_bi);
                                        x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                        x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                        x_cmp32_rr(c, X_RAX, X_RCX);
                                        x_jcc(c, X_CC_E, eq_true_lbl);
                                        x_jmp(c, eq_false_lbl);
                                        tb_bind(c, chk_s_or_bi);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
                                        x_jcc(c, X_CC_E, do_p2_call);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
                                        x_jcc(c, X_CC_NE, try_f64_p);
                                        tb_bind(c, do_p2_call);
                                        x_mov_rm(c, X_RDI, base1, (int32_t)(loc1 * 16));
                                        x_mov_rm(c, X_RSI, base2, (int32_t)(loc2 * 16));
                                        x_cmp64_rr(c, X_RDI, X_RSI);
                                        x_jcc(c, X_CC_E, eq_true_lbl);
                                        x_mov_ri64(c, X_RAX,
                                                   (uint64_t)(uintptr_t)tjit_asm_p2_str_or_bi_eq);
                                        x_call_c_reg(c, X_RAX);
                                        tc_sc_emit_reload_live_xmm(c, &cu->tc);
                                        x_test32_rr(c, X_RAX, X_RAX);
                                        x_jcc(c, X_CC_NE, eq_true_lbl);
                                        x_jmp(c, eq_false_lbl);
                                    }
                                    tb_bind(c, try_f64_p);
                                }
                                if (op2 == OP_lt || op2 == OP_lte || op2 == OP_gt ||
                                    op2 == OP_gte) {
                                    int32_t not_bi_p2 = tb_new_label(c),
                                            bi_lhs_p2 = tb_new_label(c);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
                                    x_jcc(c, X_CC_NE, bi_lhs_p2);
                                    int32_t sbi_bi_p2 = tb_new_label(c);
                                    x_cmp32_ri(c, X_R8, JS_TAG_SHORT_BIG_INT);
                                    x_jcc(c, X_CC_NE, sbi_bi_p2);
                                    x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                    x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                    x_cmp32_rr(c, X_RAX, X_RCX);
                                    x_jcc(c, taken_cc, br_lbl);
                                    x_jmp(c, fall_lbl);
                                    tb_bind(c, sbi_bi_p2);
                                    x_cmp32_ri(c, X_R8, JS_TAG_BIG_INT);
                                    x_jcc(c, X_CC_NE, not_bi_p2);
                                    /* SHORT_BIG_INT vs BIG_INT: lt/lte true iff BIG_INT > 0 (sign bit 0) */
                                    x_mov_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                    x_mov32_rm(c, X_RAX, X_RCX, offsetof(JSBigInt, len));
                                    x_shl64_ri(c, X_RAX, 2);
                                    x_add64_rr(c, X_RCX, X_RAX);
                                    x_mov32_rm(c, X_RAX, X_RCX,
                                               (int32_t)offsetof(JSBigInt, tab) - 4);
                                    x_test32_rr(c, X_RAX, X_RAX);
                                    {
                                        int bcc =
                                            (op2 == OP_lt || op2 == OP_lte) ? X_CC_NS : X_CC_S;
                                        x_jcc(c, is_if_false ? (bcc ^ 1) : bcc, br_lbl);
                                        x_jmp(c, fall_lbl);
                                    }
                                    tb_bind(c, bi_lhs_p2);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
                                    x_jcc(c, X_CC_NE, not_bi_p2);
                                    x_cmp32_ri(c, X_R8, JS_TAG_SHORT_BIG_INT);
                                    x_jcc(c, X_CC_NE, fb_lbl);
                                    /* BIG_INT vs SHORT_BIG_INT: gt/gte true iff BIG_INT > 0 (sign bit 0) */
                                    x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                    x_mov32_rm(c, X_RCX, X_RAX, offsetof(JSBigInt, len));
                                    x_shl64_ri(c, X_RCX, 2);
                                    x_add64_rr(c, X_RAX, X_RCX);
                                    x_mov32_rm(c, X_RAX, X_RAX,
                                               (int32_t)offsetof(JSBigInt, tab) - 4);
                                    x_test32_rr(c, X_RAX, X_RAX);
                                    {
                                        int bcc =
                                            (op2 == OP_gt || op2 == OP_gte) ? X_CC_NS : X_CC_S;
                                        x_jcc(c, is_if_false ? (bcc ^ 1) : bcc, br_lbl);
                                        x_jmp(c, fall_lbl);
                                    }
                                    tb_bind(c, not_bi_p2);
                                }
                                {
                                    int32_t a_f = tb_new_label(c), a_d = tb_new_label(c);
                                    int32_t b_f = tb_new_label(c), b_d = tb_new_label(c);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                                    x_jcc(c, X_CC_E, a_f);
                                    x_test32_rr(c, X_RDX, X_RDX);
                                    x_jcc(c, X_CC_NE, fb_lbl);
                                    x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                    x_cvtsi2sd(c, 1, X_RAX);
                                    x_jmp(c, a_d);
                                    tb_bind(c, a_f);
                                    x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                    x_movq_xr(c, 1, X_RAX);
                                    tb_bind(c, a_d);

                                    x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
                                    x_jcc(c, X_CC_E, b_f);
                                    x_test32_rr(c, X_R8, X_R8);
                                    x_jcc(c, X_CC_NE, fb_lbl);
                                    x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                    x_cvtsi2sd(c, 2, X_RCX);
                                    x_jmp(c, b_d);
                                    tb_bind(c, b_f);
                                    x_mov_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                                    x_movq_xr(c, 2, X_RCX);
                                    tb_bind(c, b_d);

                                    x_ucomisd(c, 1, 2);
                                    int is_neq = (op2 == OP_neq || op2 == OP_strict_neq);
                                    int nan_br = is_if_false ? !is_neq : is_neq;
                                    x_jcc(c, TJIT_CC_FP_NAN, nan_br ? br_lbl : fall_lbl);
                                    int fcc = (op2 == OP_lt)                          ? X_CC_B
                                              : (op2 == OP_lte)                       ? X_CC_BE
                                              : (op2 == OP_gt)                        ? X_CC_A
                                              : (op2 == OP_gte)                       ? X_CC_AE
                                              : (op2 == OP_eq || op2 == OP_strict_eq) ? X_CC_E
                                                                                      : X_CC_NE;
                                    x_jcc(c, is_if_false ? (fcc ^ 1) : fcc, br_lbl);
                                    x_jmp(c, fall_lbl);
                                }

                                tb_bind(c, fb_lbl);
                                x_load_jsval(c, X_RAX, X_RDX, base1, (int32_t)(loc1 * 16));
                                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                                x_load_jsval(c, X_RAX, X_RDX, base2, (int32_t)(loc2 * 16));
                                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                                x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                                x_add64_ri(c, X_R13, 32);
                                x_jmp(c, slow);
                                tb_bind(c, fall_lbl);
                                pos = p3 + (uint32_t)tc_opcode_size(op3);
                                {
                                    *p_pos = pos;
                                    return 1;
                                }
                            }
                        }
                    } else if (loc1 <= 0xffffu && loc2 <= 0xffffu &&
                               tc_decode_push_int(bc, p2, &imm2, &sz2)) {
                        uint32_t p3 = p2 + sz2;
                        if (p3 + 1 < bc_len && !tc_is_boundary(cu->tc.boundaries, p3) &&
                            !tc_is_boundary(cu->tc.boundaries, p3 + 1) &&
                            (bc[p3] == OP_add || bc[p3] == OP_sub) &&
                            bc[p3 + 1] == OP_get_array_el) {
                            /* G5-2 & G5-3 Pattern 2c: a[idx +- K] -> VS_VAL_REG, LICM fast_array, Pass-2 cold tail! */
                            int is_sub = (bc[p3] == OP_sub);
                            tc_vs_prepare_push_rax(&cu->tc);
                            uint32_t sv_x3 =
                                (cu->tc.vs_depth == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind))
                                    ? (cu->tc.vs[0].kind == TJIT_VS_VAL_XMM3
                                           ? 3u
                                           : (cu->tc.vs[0].kind == TJIT_VS_F64_XMM3 ? 2u : 1u))
                                    : 0u;
                            int32_t cont = tb_new_label(c);
                            uint32_t pk1 = (loc1 & 0xffffu) | ((base1 == X_R15 ? 1u : 0u) << 16);
                            uint32_t pk2 = (loc2 & 0xffffu) | ((base2 == X_R15 ? 1u : 0u) << 16) |
                                           ((is_sub ? 1u : 0u) << 17) | (sv_x3 << 18);
                            int32_t tail_sl =
                                tc_add_slow(&cu->tc, TJIT_SLOW_P2C_TAIL, p3, cont, -1, pk1, pk2);
                            cu->tc.stubs[cu->tc.stub_cnt - 1].extra_imm = imm2;
                            TJitSlotEntry *se_i = tc_sc_find(&cu->tc, base2 == X_R15, loc2);
                            if (se_i && se_i->ktag == TJIT_KTAG_INT) {
                                if (se_i->xmm >= 4)
                                    x_movd_rx(c, X_RCX, se_i->xmm);
                                else
                                    x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                            } else {
                                x_cmp32_mi(c, base2, (int32_t)(loc2 * 16 + 8), JS_TAG_INT);
                                x_jcc(c, X_CC_NE, tail_sl);
                                x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                            }
                            if (is_sub)
                                x_sub32_ri(c, X_RCX, imm2);
                            else
                                x_add32_ri(c, X_RCX, imm2);
                            x_jcc(c, X_CC_O, tail_sl);
                            tc_emit_fast_arr_get(c, base1, loc1, tail_sl, cont);
                            tb_bind(c, cont);
                            tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
                            pos = p3 + 2;
                            {
                                *p_pos = pos;
                                return 1;
                            }
                        }
                    } else if (op2 == OP_get_array_el && loc1 <= 0xffffu && loc2 <= 0xffffu) {
                        /* G5-2 & G5-3 Pattern 2b: a[i] -> VS_VAL_REG, LICM fast_array, Pass-2 cold tail! */
                        tc_vs_prepare_push_rax(&cu->tc);
                        uint32_t sv_x3 =
                            (cu->tc.vs_depth == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind))
                                ? (cu->tc.vs[0].kind == TJIT_VS_VAL_XMM3
                                       ? 3u
                                       : (cu->tc.vs[0].kind == TJIT_VS_F64_XMM3 ? 2u : 1u))
                                : 0u;
                        int32_t cont = tb_new_label(c);
                        uint32_t pk1 = (loc1 & 0xffffu) | ((base1 == X_R15 ? 1u : 0u) << 16);
                        uint32_t pk2 =
                            (loc2 & 0xffffu) | ((base2 == X_R15 ? 1u : 0u) << 16) | (sv_x3 << 18);
                        int32_t tail_sl =
                            tc_add_slow(&cu->tc, TJIT_SLOW_P2B_TAIL, p2, cont, -1, pk1, pk2);
                        TJitSlotEntry *se_i = tc_sc_find(&cu->tc, base2 == X_R15, loc2);
                        if (se_i && se_i->ktag == TJIT_KTAG_INT) {
                            if (se_i->xmm >= 4)
                                x_movd_rx(c, X_RCX, se_i->xmm);
                            else
                                x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                        } else {
                            x_cmp32_mi(c, base2, (int32_t)(loc2 * 16 + 8), JS_TAG_INT);
                            x_jcc(c, X_CC_NE, tail_sl);
                            x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                        }
                        tc_emit_fast_arr_get(c, base1, loc1, tail_sl, cont);
                        tb_bind(c, cont);
                        tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
                        pos = p2 + 1;
                        {
                            *p_pos = pos;
                            return 1;
                        }
                    } else if ((op2 == OP_add || op2 == OP_sub || op2 == OP_mul || op2 == OP_and ||
                                op2 == OP_or || op2 == OP_xor || op2 == OP_strict_eq ||
                                op2 == OP_strict_neq)) {
                        const TJitSlotEntry *se5_1 = tc_sc_find(&cu->tc, base1 == X_R15, loc1);
                        const TJitSlotEntry *se5_2 = tc_sc_find(&cu->tc, base2 == X_R15, loc2);
                        if (cu->tc.vs_depth != 0 || (se5_1 && se5_1->xmm >= 4) ||
                            (se5_2 && se5_2->xmm >= 4))
                            goto skip_pat5;
                        /* AF-1 Pattern 5b: get_slot X + get_slot Y + OP_strict_eq/neq (0 stack push, 0 RC!) */
                        if (op2 == OP_strict_eq || op2 == OP_strict_neq) {
                            int is_neq = (op2 == OP_strict_neq);
                            int32_t cont = tb_new_label(c), non_i32 = tb_new_label(c),
                                    same_t = tb_new_label(c);
                            int32_t ptr_cmp = tb_new_label(c), push_eq = tb_new_label(c),
                                    push_neq = tb_new_label(c), fb_eq = tb_new_label(c);
                            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, p2, cont, -1,
                                                       (uint32_t)op2, 0);
                            x_mov32_rm(c, X_RDX, base1, (int32_t)(loc1 * 16 + 8));
                            x_mov32_rm(c, X_R8, base2, (int32_t)(loc2 * 16 + 8));
                            x_mov32_rr(c, X_R9, X_RDX);
                            x_or32_rr(c, X_R9, X_R8);
                            x_test32_rr(c, X_R9, X_R9);
                            x_jcc(c, X_CC_NE, non_i32);
                            x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                            x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                            x_cmp32_rr(c, X_RAX, X_RCX);
                            x_setcc(c, is_neq ? X_CC_NE : X_CC_E, X_RAX);
                            x_movzx8_rr(c, X_RAX, X_RAX);
                            x_mov32_mr(c, X_R13, 0, X_RAX);
                            x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
                            x_add64_ri(c, X_R13, 16);
                            x_jmp(c, cont);
                            tb_bind(c, non_i32);
                            x_cmp32_rr(c, X_RDX, X_R8);
                            x_jcc(c, X_CC_E, same_t);
                            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_E, fb_eq);
                            x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_E, fb_eq);
                            x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
                            x_jcc(c, X_CC_E, fb_eq);
                            x_cmp32_ri(c, X_R8, JS_TAG_STRING_ROPE);
                            x_jcc(c, X_CC_E, fb_eq);
                            x_jmp(c, push_neq);
                            tb_bind(c, same_t);
                            x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
                            x_jcc(c, X_CC_E, ptr_cmp);
                            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                            x_jcc(c, X_CC_E, ptr_cmp);
                            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                            x_jcc(c, X_CC_E, push_eq);
                            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                            x_jcc(c, X_CC_E, push_eq);
                            x_cmp32_ri(c, X_RDX, JS_TAG_BOOL);
                            x_jcc(c, X_CC_NE, fb_eq);
                            x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                            x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                            x_cmp32_rr(c, X_RAX, X_RCX);
                            x_jcc(c, X_CC_E, push_eq);
                            x_jmp(c, push_neq);
                            tb_bind(c, ptr_cmp);
                            x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                            x_cmp64_mr(c, base2, (int32_t)(loc2 * 16), X_RAX);
                            x_jcc(c, X_CC_E, push_eq);
                            tb_bind(c, push_neq);
                            x_mov_mi32(c, X_R13, 0, is_neq ? 1 : 0);
                            x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
                            x_add64_ri(c, X_R13, 16);
                            x_jmp(c, cont);
                            tb_bind(c, push_eq);
                            x_mov_mi32(c, X_R13, 0, is_neq ? 0 : 1);
                            x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
                            x_add64_ri(c, X_R13, 16);
                            x_jmp(c, cont);
                            tb_bind(c, fb_eq);
                            x_load_jsval(c, X_RAX, X_RDX, base1, (int32_t)(loc1 * 16));
                            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                            x_load_jsval(c, X_RAX, X_RDX, base2, (int32_t)(loc2 * 16));
                            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                            x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                            x_add64_ri(c, X_R13, 32);
                            x_jmp(c, slow);
                            tb_bind(c, cont);
                            pos = p2 + (uint32_t)tc_opcode_size(op2);
                            {
                                *p_pos = pos;
                                return 1;
                            }
                        }
                        /* Pattern 5: get_slot X + get_slot Y + ALU -> TJIT_VS_VAL_REG (skip when Gear-A or XMM-cached!) */
                        int32_t cont = tb_new_label(c), slow_res5 = tb_new_label(c);
                        int32_t f64_lbl = tb_new_label(c);
                        int32_t fb_lbl = tb_new_label(c);
                        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, p2, slow_res5, -1,
                                                   (uint32_t)op2, 0);
                        x_mov32_rm(c, X_RDX, base1, (int32_t)(loc1 * 16 + 8));
                        x_mov32_rm(c, X_R8, base2, (int32_t)(loc2 * 16 + 8));
                        x_mov32_rr(c, X_R9, X_RDX);
                        x_or32_rr(c, X_R9, X_R8);
                        x_test32_rr(c, X_R9, X_R9);
                        x_jcc(c, X_CC_NE,
                              (op2 == OP_add || op2 == OP_sub || op2 == OP_mul) ? f64_lbl : fb_lbl);
                        x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                        x_mov32_rm(c, X_RCX, base2, (int32_t)(loc2 * 16));
                        if (op2 == OP_add) {
                            x_add32_rr(c, X_RAX, X_RCX);
                            x_jcc(c, X_CC_O, f64_lbl);
                        } else if (op2 == OP_sub) {
                            x_sub32_rr(c, X_RAX, X_RCX);
                            x_jcc(c, X_CC_O, f64_lbl);
                        } else if (op2 == OP_mul) {
                            x_mov32_rr(c, X_R10, X_RAX);
                            x_or32_rr(c, X_R10, X_RCX);
                            x_imul32_rr(c, X_RAX, X_RCX);
                            x_jcc(c, X_CC_O, f64_lbl);
                            int32_t mok = tb_new_label(c);
                            x_test32_rr(c, X_RAX, X_RAX);
                            x_jcc(c, X_CC_NE, mok);
                            x_test32_rr(c, X_R10, X_R10);
                            x_jcc(c, X_CC_S, f64_lbl);
                            tb_bind(c, mok);
                        } else if (op2 == OP_and)
                            x_and32_rr(c, X_RAX, X_RCX);
                        else if (op2 == OP_or)
                            x_or32_rr(c, X_RAX, X_RCX);
                        else
                            x_xor32_rr(c, X_RAX, X_RCX);
                        x_movsxd(c, X_RAX, X_RAX);
                        x_xor32_rr(c, X_RDX, X_RDX);
                        x_jmp(c, cont);

                        if (op2 == OP_add || op2 == OP_sub || op2 == OP_mul) {
                            tb_bind(c, f64_lbl);
                            int32_t a_f = tb_new_label(c), a_d = tb_new_label(c);
                            int32_t b_f = tb_new_label(c), b_d = tb_new_label(c);
                            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_E, a_f);
                            x_test32_rr(c, X_RDX, X_RDX);
                            x_jcc(c, X_CC_NE, fb_lbl);
                            x_cvtsi2sd_rm(c, 1, base1, (int32_t)(loc1 * 16));
                            x_jmp(c, a_d);
                            tb_bind(c, a_f);
                            x_movsd_rm(c, 1, base1, (int32_t)(loc1 * 16));
                            tb_bind(c, a_d);

                            x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_E, b_f);
                            x_test32_rr(c, X_R8, X_R8);
                            x_jcc(c, X_CC_NE, fb_lbl);
                            x_cvtsi2sd_rm(c, 2, base2, (int32_t)(loc2 * 16));
                            x_jmp(c, b_d);
                            tb_bind(c, b_f);
                            x_movsd_rm(c, 2, base2, (int32_t)(loc2 * 16));
                            tb_bind(c, b_d);

                            if (op2 == OP_add)
                                x_addsd(c, 1, 2);
                            else if (op2 == OP_sub)
                                x_subsd(c, 1, 2);
                            else
                                x_mulsd(c, 1, 2);
                            x_movq_rx(c, X_RAX, 1);
                            x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                            x_jmp(c, cont);
                        } else {
                            tb_bind(c, f64_lbl);
                        }

                        tb_bind(c, fb_lbl);
                        x_load_jsval(c, X_RAX, X_RDX, base1, (int32_t)(loc1 * 16));
                        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_load_jsval(c, X_RAX, X_RDX, base2, (int32_t)(loc2 * 16));
                        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                        x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 32);
                        x_jmp(c, slow);
                        tb_bind(c, slow_res5);
                        x_sub64_ri(c, X_R13, 16);
                        x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                        tb_bind(c, cont);
                        cu->tc.vs_depth = 1;
                        cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                        pos = p2 + 1;
                        {
                            *p_pos = pos;
                            return 1;
                        }
                    skip_pat5:;
                    }
                }
            }
            /* Pattern 3 & 4: get_slot X + push_int K + (cmp+branch OR Int32/Float64 ALU) */
            if (cu->tc.vs_depth == 0 && tc_decode_push_int(bc, next_pos, &imm2, &sz2)) {
                uint32_t p2 = next_pos + sz2;
                if (p2 < bc_len && !tc_is_boundary(cu->tc.boundaries, p2)) {
                    int op2 = bc[p2];
                    int cc = tc_cmp_to_x86_cc(op2);
                    if (cc >= 0) {
                        uint32_t p3 = p2 + (uint32_t)tc_opcode_size(op2);
                        if (p3 < bc_len && !tc_is_boundary(cu->tc.boundaries, p3)) {
                            int op3 = bc[p3];
                            if (op3 == OP_if_false || op3 == OP_if_false8 || op3 == OP_if_true ||
                                op3 == OP_if_true8) {
                                int32_t br_tgt = tc_branch_target(bc, p3, op3);
                                int32_t br_lbl = cu->tc.pc_labels[br_tgt];
                                int is_if_false = (op3 == OP_if_false || op3 == OP_if_false8);
                                int taken_cc = is_if_false ? (cc ^ 1) : cc;
                                int32_t fall_lbl = tb_new_label(c);
                                int32_t f64_lbl = tb_new_label(c);
                                int32_t fb_lbl = tb_new_label(c);
                                {
                                    TJitSlotEntry *se1 = tc_sc_find(&cu->tc, base1 == X_R15, loc1);
                                    if (se1 && se1->ktag == TJIT_KTAG_INT) {
                                        if (se1->xmm >= 4) {
                                            x_movd_rx(c, X_RAX, se1->xmm);
                                            x_cmp32_ri(c, X_RAX, imm2);
                                        } else {
                                            x_cmp32_mi(c, base1, (int32_t)(loc1 * 16), imm2);
                                        }
                                        x_jcc(c, taken_cc, br_lbl);
                                        pos = p3 + (uint32_t)tc_opcode_size(op3);
                                        {
                                            *p_pos = pos;
                                            return 1;
                                        }
                                    }
                                    if (se1 && se1->pinned == 2)
                                        goto skip_pat34;
                                }
                                int32_t slow =
                                    tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, p2, fall_lbl, br_lbl,
                                                (uint32_t)op2, (uint32_t)is_if_false);
                                x_mov32_rm(c, X_RDX, base1, (int32_t)(loc1 * 16 + 8));
                                x_test32_rr(c, X_RDX, X_RDX);
                                x_jcc(c, X_CC_NE, f64_lbl);
                                x_cmp32_mi(c, base1, (int32_t)(loc1 * 16), imm2);
                                x_jcc(c, taken_cc, br_lbl);
                                x_jmp(c, fall_lbl);

                                tb_bind(c, f64_lbl);
                                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                                if (op2 == OP_strict_eq || op2 == OP_strict_neq) {
                                    int is_sneq = (op2 == OP_strict_neq);
                                    int32_t neq_tgt = is_if_false ? (is_sneq ? fall_lbl : br_lbl)
                                                                  : (is_sneq ? br_lbl : fall_lbl);
                                    x_jcc(c, X_CC_NE, neq_tgt);
                                } else {
                                    x_jcc(c, X_CC_NE, fb_lbl);
                                }
                                x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                                x_movq_xr(c, 1, X_RAX);
                                x_mov_ri32(c, X_RCX, imm2);
                                x_cvtsi2sd(c, 2, X_RCX);
                                x_ucomisd(c, 1, 2);
                                {
                                    int is_neq = (op2 == OP_neq || op2 == OP_strict_neq);
                                    int nan_br = is_if_false ? !is_neq : is_neq;
                                    x_jcc(c, TJIT_CC_FP_NAN, nan_br ? br_lbl : fall_lbl);
                                    int fcc = (op2 == OP_lt)                          ? X_CC_B
                                              : (op2 == OP_lte)                       ? X_CC_BE
                                              : (op2 == OP_gt)                        ? X_CC_A
                                              : (op2 == OP_gte)                       ? X_CC_AE
                                              : (op2 == OP_eq || op2 == OP_strict_eq) ? X_CC_E
                                                                                      : X_CC_NE;
                                    x_jcc(c, is_if_false ? (fcc ^ 1) : fcc, br_lbl);
                                    x_jmp(c, fall_lbl);
                                }

                                tb_bind(c, fb_lbl);
                                x_load_jsval(c, X_RAX, X_RDX, base1, (int32_t)(loc1 * 16));
                                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                                x_mov_mi32(c, X_R13, 16, imm2);
                                x_mov_mi32(c, X_R13, 24, JS_TAG_INT);
                                x_add64_ri(c, X_R13, 32);
                                x_jmp(c, slow);
                                tb_bind(c, fall_lbl);
                                pos = p3 + (uint32_t)tc_opcode_size(op3);
                                {
                                    *p_pos = pos;
                                    return 1;
                                }
                            }
                        }
                    } else if ((op2 == OP_add || op2 == OP_sub || op2 == OP_mul || op2 == OP_and ||
                                op2 == OP_or || op2 == OP_xor || op2 == OP_shr) &&
                               (!tc_can_borrow_slot(&cu->tc, base1 == X_R15, loc1) ||
                                (p2 + 1 < bc_len && !tc_is_boundary(cu->tc.boundaries, p2 + 1) &&
                                 tc_decode_put_loc(bc, p2 + 1, &loc2, &sz2)))) {
                        /* Pattern 4: get_slot X + push_int K + ALU (+ optional put_loc Z direct write!) */
                        uint32_t dst_loc = 0, dst_sz = 0;
                        int fuse_put =
                            (p2 + 1 < bc_len && !tc_is_boundary(cu->tc.boundaries, p2 + 1) &&
                             tc_decode_put_loc(bc, p2 + 1, &dst_loc, &dst_sz));
                        {
                            const TJitSlotEntry *se_p4 = tc_sc_find(&cu->tc, base1 == X_R15, loc1);
                            const TJitSlotEntry *se_dst =
                                fuse_put ? tc_sc_find(&cu->tc, 0, dst_loc) : NULL;
                            if ((se_p4 && se_p4->pinned == 2) || (se_dst && se_dst->pinned == 2))
                                goto skip_pat34;
                        }
                        int32_t cont = tb_new_label(c);
                        int32_t put_cont = fuse_put ? tb_new_label(c) : cont;
                        int32_t f64_lbl = tb_new_label(c);
                        int32_t fb_lbl = tb_new_label(c);
                        int32_t shr_u32_f64 = (op2 == OP_shr) ? tb_new_label(c) : -1;
                        int32_t slow =
                            tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, p2, cont, -1, (uint32_t)op2, 0);
                        x_mov32_rm(c, X_RDX, base1, (int32_t)(loc1 * 16 + 8));
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE,
                              (op2 == OP_add || op2 == OP_sub || op2 == OP_mul || op2 == OP_or ||
                               op2 == OP_shr)
                                  ? f64_lbl
                                  : fb_lbl);
                        x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                        if (op2 == OP_add) {
                            x_add32_ri(c, X_RAX, imm2);
                            x_jcc(c, X_CC_O, f64_lbl);
                        } else if (op2 == OP_sub) {
                            x_sub32_ri(c, X_RAX, imm2);
                            x_jcc(c, X_CC_O, f64_lbl);
                        } else if (op2 == OP_mul) {
                            x_mov_ri32(c, X_RCX, imm2);
                            x_mov32_rr(c, X_R10, X_RAX);
                            x_or32_rr(c, X_R10, X_RCX);
                            x_imul32_rr(c, X_RAX, X_RCX);
                            x_jcc(c, X_CC_O, f64_lbl);
                            int32_t mok = tb_new_label(c);
                            x_test32_rr(c, X_RAX, X_RAX);
                            x_jcc(c, X_CC_NE, mok);
                            x_test32_rr(c, X_R10, X_R10);
                            x_jcc(c, X_CC_S, f64_lbl);
                            tb_bind(c, mok);
                        } else if (op2 == OP_shr) {
                            uint8_t sh = (uint8_t)(imm2 & 31);
                            if (sh)
                                x_shr32_ri(c, X_RAX, sh);
                            x_test32_rr(c, X_RAX, X_RAX);
                            x_jcc(c, X_CC_S, shr_u32_f64);
                        } else if (op2 == OP_and)
                            x_and32_ri(c, X_RAX, imm2);
                        else if (op2 == OP_or)
                            x_or32_ri(c, X_RAX, imm2);
                        else
                            x_xor32_ri(c, X_RAX, imm2);
                        if (fuse_put) {
                            int32_t slow_fr = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, p2 + 1,
                                                          put_cont, -1, dst_loc, 0);
                            x_load_jsval(c, X_RCX, X_RDX, X_R14, (int32_t)(dst_loc * 16));
                            x_mov32_mr(c, X_R14, (int32_t)(dst_loc * 16), X_RAX);
                            x_mov_mi32(c, X_R14, (int32_t)(dst_loc * 16 + 8), JS_TAG_INT);
                            x_mov_rr(c, X_RAX, X_RCX);
                            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow_fr);
                            x_jmp(c, put_cont);
                        } else {
                            x_mov32_mr(c, X_R13, 0, X_RAX);
                            x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                            x_add64_ri(c, X_R13, 16);
                            x_jmp(c, cont);
                        }

                        if (op2 == OP_add || op2 == OP_sub || op2 == OP_mul) {
                            tb_bind(c, f64_lbl);
                            int32_t p4_a_f64 = tb_new_label(c), p4_a_ok = tb_new_label(c);
                            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_E, p4_a_f64);
                            x_test32_rr(c, X_RDX, X_RDX);
                            x_jcc(c, X_CC_NE, fb_lbl);
                            x_mov32_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                            x_cvtsi2sd(c, 1, X_RAX);
                            x_jmp(c, p4_a_ok);
                            tb_bind(c, p4_a_f64);
                            x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                            x_movq_xr(c, 1, X_RAX);
                            tb_bind(c, p4_a_ok);
                            x_mov_ri32(c, X_RCX, imm2);
                            x_cvtsi2sd(c, 2, X_RCX);
                            if (op2 == OP_add)
                                x_addsd(c, 1, 2);
                            else if (op2 == OP_sub)
                                x_subsd(c, 1, 2);
                            else
                                x_mulsd(c, 1, 2);
                            x_movq_rx(c, X_RAX, 1);
                            if (fuse_put) {
                                int32_t slow_fr = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, p2 + 1,
                                                              put_cont, -1, dst_loc, 0);
                                x_load_jsval(c, X_RCX, X_RDX, X_R14, (int32_t)(dst_loc * 16));
                                x_mov_mr(c, X_R14, (int32_t)(dst_loc * 16), X_RAX);
                                x_mov_mi32(c, X_R14, (int32_t)(dst_loc * 16 + 8), JS_TAG_FLOAT64);
                                x_mov_rr(c, X_RAX, X_RCX);
                                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow_fr);
                                x_jmp(c, put_cont);
                            } else {
                                x_mov_mr(c, X_R13, 0, X_RAX);
                                x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
                                x_add64_ri(c, X_R13, 16);
                                x_jmp(c, cont);
                            }
                        } else if (op2 == OP_or) {
                            tb_bind(c, f64_lbl);
                            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_NE, fb_lbl);
                            x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                            x_movq_xr(c, 1, X_RAX);
                            x_cvttsd2si(c, X_RAX, 1);
                            x_cmp32_ri(c, X_RAX, (int32_t)0x80000000);
                            x_jcc(c, X_CC_E, fb_lbl);
                            if (imm2 != 0)
                                x_or32_ri(c, X_RAX, imm2);
                            if (fuse_put) {
                                int32_t slow_fr = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, p2 + 1,
                                                              put_cont, -1, dst_loc, 0);
                                x_load_jsval(c, X_RCX, X_RDX, X_R14, (int32_t)(dst_loc * 16));
                                x_mov32_mr(c, X_R14, (int32_t)(dst_loc * 16), X_RAX);
                                x_mov_mi32(c, X_R14, (int32_t)(dst_loc * 16 + 8), JS_TAG_INT);
                                x_mov_rr(c, X_RAX, X_RCX);
                                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow_fr);
                                x_jmp(c, put_cont);
                            } else {
                                x_mov32_mr(c, X_R13, 0, X_RAX);
                                x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                                x_add64_ri(c, X_R13, 16);
                                x_jmp(c, cont);
                            }
                        } else if (op2 == OP_shr) {
                            int32_t p4_shr_ok = tb_new_label(c);
                            tb_bind(c, f64_lbl);
                            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                            x_jcc(c, X_CC_NE, fb_lbl);
                            x_mov_rm(c, X_RAX, base1, (int32_t)(loc1 * 16));
                            x_movq_xr(c, 1, X_RAX);
                            x_cvttsd2si64(c, X_RAX, 1);
                            x_mov_rr(c, X_R9, X_RAX);
                            x_neg64(c, X_R9);
                            x_jcc(c, X_CC_O, fb_lbl);
                            x_mov32_rr(c, X_RAX, X_RAX); /* zero-extend low 32 bits */
                            if (imm2 & 31)
                                x_shr32_ri(c, X_RAX, (uint8_t)(imm2 & 31));
                            x_test32_rr(c, X_RAX, X_RAX);
                            x_jcc(c, X_CC_S, shr_u32_f64);
                            if (fuse_put) {
                                int32_t slow_fr = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, p2 + 1,
                                                              put_cont, -1, dst_loc, 0);
                                x_load_jsval(c, X_RCX, X_RDX, X_R14, (int32_t)(dst_loc * 16));
                                x_mov32_mr(c, X_R14, (int32_t)(dst_loc * 16), X_RAX);
                                x_mov_mi32(c, X_R14, (int32_t)(dst_loc * 16 + 8), JS_TAG_INT);
                                x_mov_rr(c, X_RAX, X_RCX);
                                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow_fr);
                                x_jmp(c, put_cont);
                            } else {
                                x_mov32_mr(c, X_R13, 0, X_RAX);
                                x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                                x_add64_ri(c, X_R13, 16);
                                x_jmp(c, cont);
                            }
                            tb_bind(c, shr_u32_f64);
                            /* EAX holds uint32 >= 2^31 already zero-extended in 64-bit RAX! */
                            x_cvtsi2sd64(c, 1, X_RAX);
                            x_movq_rx(c, X_RAX, 1);
                            (void)p4_shr_ok;
                            if (fuse_put) {
                                int32_t slow_fr = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, p2 + 1,
                                                              put_cont, -1, dst_loc, 0);
                                x_load_jsval(c, X_RCX, X_RDX, X_R14, (int32_t)(dst_loc * 16));
                                x_mov_mr(c, X_R14, (int32_t)(dst_loc * 16), X_RAX);
                                x_mov_mi32(c, X_R14, (int32_t)(dst_loc * 16 + 8), JS_TAG_FLOAT64);
                                x_mov_rr(c, X_RAX, X_RCX);
                                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow_fr);
                                x_jmp(c, put_cont);
                            } else {
                                x_mov_mr(c, X_R13, 0, X_RAX);
                                x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
                                x_add64_ri(c, X_R13, 16);
                                x_jmp(c, cont);
                            }
                        } else {
                            tb_bind(c, f64_lbl);
                        }

                        tb_bind(c, fb_lbl);
                        x_load_jsval(c, X_RAX, X_RDX, base1, (int32_t)(loc1 * 16));
                        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_mov_mi32(c, X_R13, 16, imm2);
                        x_mov_mi32(c, X_R13, 24, JS_TAG_INT);
                        x_add64_ri(c, X_R13, 32);
                        x_jmp(c, slow);
                        tb_bind(c, cont);
                        if (fuse_put) {
                            int32_t slow_fr = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, p2 + 1,
                                                          put_cont, -1, dst_loc, 0);
                            x_sub64_ri(c, X_R13, 16);
                            x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
                            x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(dst_loc * 16));
                            x_store_jsval(c, X_R14, (int32_t)(dst_loc * 16), X_RCX, X_R8);
                            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow_fr);
                            tb_bind(c, put_cont);
                            {
                                TJitSlotEntry *es = tc_sc_find(&cu->tc, 0, dst_loc);
                                if (es && !es->pinned) {
                                    es->valid = 0;
                                    es->xmm = -1;
                                }
                            }
                            pos = p2 + 1 + dst_sz;
                        } else {
                            pos = p2 + 1;
                        }
                        {
                            *p_pos = pos;
                            return 1;
                        }
                    }
                skip_pat34:;
                }
            }
        }
    }
    return 0;
}

static inline int tc_try_emit_eq_and_typeof_peepholes(TJitCompileCtx *cu, uint32_t *p_pos, int op,
                                                      uint32_t next_pos)
{
    JSContext *ctx = cu->ctx;
    JSRuntime *rt = cu->rt;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    uint32_t pos = *p_pos;
    (void)ctx;
    (void)rt;
    (void)jrt;
    (void)b;
    (void)bc;
    (void)bc_len;
    (void)c;
    (void)op;
    (void)next_pos;
    /* === TS2-2d: Zero-Stack Contiguous Integer Switch-Chain Peephole (8B per case!) === */
    if (op == OP_dup && next_pos + 2 < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos)) {
        int32_t sw_imm0 = 0;
        uint32_t sw_isz0 = 0;
        if (tc_decode_push_int(bc, next_pos, &sw_imm0, &sw_isz0)) {
            uint32_t p_eq0 = next_pos + sw_isz0;
            uint32_t p_br0 = p_eq0 + 1;
            if (p_br0 < bc_len && !tc_is_boundary(cu->tc.boundaries, p_eq0) &&
                !tc_is_boundary(cu->tc.boundaries, p_br0) && bc[p_eq0] == OP_strict_eq &&
                (bc[p_br0] == OP_if_true8 || bc[p_br0] == OP_if_true)) {
                tc_flush_tos(&cu->tc);
                int32_t sw_chain_lbl = tb_new_label(c);
                int32_t sw_non_int = tb_new_label(c);
                int32_t sw_end_lbl = tb_new_label(c);

                x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, sw_non_int);
                x_mov32_rm(c, X_RAX, X_R13, -16);

                tb_bind(c, sw_chain_lbl);
                uint32_t cur_p = pos;
                for (int sw_k = 0; sw_k < 256 && cur_p < bc_len; sw_k++) {
                    if (sw_k > 0 && tc_is_boundary(cu->tc.boundaries, cur_p))
                        break;
                    if (bc[cur_p] != OP_dup || cur_p + 3 >= bc_len ||
                        tc_is_boundary(cu->tc.boundaries, cur_p + 1))
                        break;
                    int32_t ki = 0;
                    uint32_t ksz = 0;
                    if (!tc_decode_push_int(bc, cur_p + 1, &ki, &ksz))
                        break;
                    uint32_t peq = cur_p + 1 + ksz;
                    uint32_t pbr = peq + 1;
                    if (pbr >= bc_len || tc_is_boundary(cu->tc.boundaries, peq) ||
                        tc_is_boundary(cu->tc.boundaries, pbr) || bc[peq] != OP_strict_eq)
                        break;
                    int brop = bc[pbr];
                    if (brop != OP_if_true8 && brop != OP_if_true)
                        break;
                    int32_t btgt = tc_branch_target(bc, pbr, brop);
                    x_cmp32_ri(c, X_RAX, ki);
                    x_jcc(c, X_CC_E, cu->tc.pc_labels[btgt]);
                    cur_p = pbr + (uint32_t)tc_opcode_size(brop);
                }
                x_jmp(c, sw_end_lbl);

                /* Cold IEEE-754 exact Float64 discriminant check (-0.0 === 0, INT32_MIN..INT32_MAX) */
                tb_bind(c, sw_non_int);
                x_cmp32_mi(c, X_R13, -8, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, sw_end_lbl);
                x_mov_rm(c, X_RCX, X_R13, -16);
                x_movq_xr(c, 1, X_RCX);
                x_cvttsd2si64(c, X_RAX, 1);
                x_movsxd32(c, X_RCX, X_RAX);
                x_cmp64_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_NE, sw_end_lbl);
                x_cvtsi2sd(c, 2, X_RAX);
                x_ucomisd(c, 1, 2);
                x_jcc(c, TJIT_CC_FP_NAN, sw_end_lbl);
                x_jcc(c, X_CC_E, sw_chain_lbl);

                tb_bind(c, sw_end_lbl);
                pos = cur_p;
                {
                    *p_pos = pos;
                    return 1;
                }
            }
        }
    }

    /* === PR-1a & PR-1b: Zero-Refcount Switch Case & Constant-Atom Equality Peepholes === */
    if (op == OP_dup && next_pos + 6 < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos)) {
        int cop1 = bc[next_pos];
        /* PR-1a: OP_dup + OP_push_atom_value(atom) + OP_strict_eq/neq + branch (AST switch(n.type)!) */
        if (cop1 == OP_push_atom_value && !tc_is_boundary(cu->tc.boundaries, next_pos + 5)) {
            int cop2 = bc[next_pos + 5];
            uint32_t p_br = next_pos + 6;
            if ((cop2 == OP_strict_eq || cop2 == OP_strict_neq) && p_br < bc_len &&
                !tc_is_boundary(cu->tc.boundaries, p_br)) {
                int cop3 = bc[p_br];
                if (cop3 == OP_if_false || cop3 == OP_if_false8 || cop3 == OP_if_true ||
                    cop3 == OP_if_true8) {
                    uint32_t atom = get_u32(bc + next_pos + 1);
                    if (!__JS_AtomIsTaggedInt(atom) && atom < (uint32_t)ctx->rt->atom_size &&
                        ctx->rt->atom_array[atom] != NULL) {
                        tc_flush_tos(&cu->tc);
                        JSAtomStruct *aptr = ctx->rt->atom_array[atom];
                        int is_if_false = (cop3 == OP_if_false || cop3 == OP_if_false8);
                        int is_neq = (cop2 == OP_strict_neq);
                        int32_t br_tgt = tc_branch_target(bc, p_br, cop3);
                        int32_t br_lbl = cu->tc.pc_labels[br_tgt];
                        int32_t fall_lbl = tb_new_label(c);
                        int32_t eq_true_lbl = is_if_false ? (is_neq ? br_lbl : fall_lbl)
                                                          : (is_neq ? fall_lbl : br_lbl);
                        int32_t eq_false_lbl = is_if_false ? (is_neq ? fall_lbl : br_lbl)
                                                           : (is_neq ? br_lbl : fall_lbl);

                        if (aptr->atom_type != JS_ATOM_TYPE_STRING) {
                            /* Symbol case: exact pointer + tag check in 6 insns, 0 refcount ops! */
                            x_cmp32_mi(c, X_R13, -8, JS_TAG_SYMBOL);
                            x_jcc(c, X_CC_NE, eq_false_lbl);
                            x_mov_rm(c, X_RAX, X_R13, -16);
                            x_mov_ri64(c, X_RCX, (uint64_t)(uintptr_t)aptr);
                            x_cmp64_rr(c, X_RAX, X_RCX);
                            x_jcc(c, X_CC_E, eq_true_lbl);
                            x_jmp(c, eq_false_lbl);
                        } else {
                            /* String atom case: 0 refcount ops, 0 stack ops, instant length filter! */
                            int32_t chk_rope = tb_new_label(c), chk_wide_len = tb_new_label(c),
                                    do_mem_eq = tb_new_label(c);
                            int32_t slow =
                                tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, next_pos + 5, fall_lbl,
                                            br_lbl, (uint32_t)cop2, (uint32_t)is_if_false);
                            x_mov32_rm(c, X_RDX, X_R13, -8);
                            x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
                            x_jcc(c, X_CC_NE, chk_rope);
                            x_mov_rm(c, X_RAX, X_R13, -16);
                            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)aptr);
                            x_cmp64_rr(c, X_RAX, X_RSI);
                            x_jcc(c, X_CC_E, eq_true_lbl);
                            if (!aptr->is_wide_char) {
                                x_mov32_rm(c, X_RDX, X_RAX, 0);
                                x_cmp32_ri(c, X_RDX, (int32_t)aptr->len);
                                x_jcc(c, X_CC_NE, chk_wide_len);
                                /* Fast reject if s is ALSO an interned string atom (atom_type == 1 -> != guaranteed!) */
                                x_mov32_rm(c, X_RCX, X_RAX, 4);
                                x_and32_ri(c, X_RCX, (int32_t)0xC0000000u);
                                x_cmp32_ri(c, X_RCX, (int32_t)0x40000000u);
                                x_jcc(c, X_CC_E, eq_false_lbl);
                                x_jmp(c, do_mem_eq);
                                tb_bind(c, chk_wide_len);
                                x_cmp32_ri(c, X_RDX, (int32_t)((uint32_t)aptr->len | 0x80000000u));
                                x_jcc(c, X_CC_NE, eq_false_lbl);
                            } else {
                                x_mov32_rm(c, X_RDX, X_RAX, 0);
                                x_and32_ri(c, X_RDX, 0x7fffffff);
                                x_cmp32_ri(c, X_RDX, (int32_t)aptr->len);
                                x_jcc(c, X_CC_NE, eq_false_lbl);
                            }
                            tb_bind(c, do_mem_eq);
                            x_mov_rr(c, X_RDI, X_RAX);
                            tc_sc_clear_xmm_unpinned(&cu->tc);
                            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_str_eq_same_len);
                            x_call_c_reg(c, X_RAX);
                            tc_sc_emit_reload_live_xmm(c, &cu->tc);
                            x_test32_rr(c, X_RAX, X_RAX);
                            x_jcc(c, X_CC_NE, eq_true_lbl);
                            x_jmp(c, eq_false_lbl);

                            tb_bind(c, chk_rope);
                            x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
                            x_jcc(c, X_CC_NE, eq_false_lbl);
                            /* Rare rope discriminant: materialize dup(sp[-1]) + dup(aptr) for TJIT_SLOW_CMP_BRANCH */
                            x_mov_rm(c, X_RAX, X_R13, -16);
                            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                            x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)aptr);
                            x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                            x_mov_mr(c, X_R13, 16, X_RAX);
                            x_mov_mi32(c, X_R13, 24, JS_TAG_STRING);
                            x_add64_ri(c, X_R13, 32);
                            x_jmp(c, slow);
                        }
                        tb_bind(c, fall_lbl);
                        pos = p_br + (uint32_t)tc_opcode_size(cop3);
                        {
                            *p_pos = pos;
                            return 1;
                        }
                    }
                }
            }
        }
    }

    /* === PR-1a (standalone): <TOS> + OP_push_atom_value(atom) + OP_strict_eq/neq [+ branch] === */
    if (op == OP_push_atom_value && next_pos < bc_len &&
        !tc_is_boundary(cu->tc.boundaries, next_pos)) {
        int cop2 = bc[next_pos];
        if (cop2 == OP_strict_eq || cop2 == OP_strict_neq) {
            uint32_t atom = get_u32(bc + pos + 1);
            if (!__JS_AtomIsTaggedInt(atom) && atom < (uint32_t)ctx->rt->atom_size &&
                ctx->rt->atom_array[atom] != NULL &&
                ctx->rt->atom_array[atom]->atom_type == JS_ATOM_TYPE_STRING &&
                !ctx->rt->atom_array[atom]->is_wide_char) {
                tc_flush_tos(&cu->tc);
                JSAtomStruct *aptr = ctx->rt->atom_array[atom];
                int is_neq = (cop2 == OP_strict_neq);
                uint32_t p_after_eq = next_pos + 1;
                int has_br = 0, cop3 = 0, is_if_false = 0;
                int32_t br_lbl = -1;
                if (p_after_eq < bc_len && !tc_is_boundary(cu->tc.boundaries, p_after_eq)) {
                    cop3 = bc[p_after_eq];
                    if (cop3 == OP_if_false || cop3 == OP_if_false8 || cop3 == OP_if_true ||
                        cop3 == OP_if_true8) {
                        has_br = 1;
                        is_if_false = (cop3 == OP_if_false || cop3 == OP_if_false8);
                        br_lbl = cu->tc.pc_labels[tc_branch_target(bc, p_after_eq, cop3)];
                    }
                }
                int32_t done_lbl = tb_new_label(c);
                int32_t eq_hit = tb_new_label(c), eq_miss = tb_new_label(c);
                int32_t non_str = tb_new_label(c), rel_rc1_t = tb_new_label(c),
                        rel_rc1_f = tb_new_label(c);
                int32_t chk_wlen = tb_new_label(c), do_scmp = tb_new_label(c);

                x_mov32_rm(c, X_RDX, X_R13, -8);
                x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
                x_jcc(c, X_CC_NE, non_str);
                x_mov_rm(c, X_RAX, X_R13, -16);
                x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)aptr);
                x_cmp64_rr(c, X_RAX, X_RSI);
                x_jcc(c, X_CC_E, eq_hit);
                x_mov32_rm(c, X_RCX, X_RAX, 0);
                x_cmp32_ri(c, X_RCX, (int32_t)aptr->len);
                x_jcc(c, X_CC_NE, chk_wlen);
                x_mov32_rm(c, X_RCX, X_RAX, 4);
                x_and32_ri(c, X_RCX, (int32_t)0xC0000000u);
                x_cmp32_ri(c, X_RCX, (int32_t)0x40000000u);
                x_jcc(c, X_CC_E, eq_miss);
                x_jmp(c, do_scmp);

                tb_bind(c, chk_wlen);
                x_cmp32_ri(c, X_RCX, (int32_t)((uint32_t)aptr->len | 0x80000000u));
                x_jcc(c, X_CC_NE, eq_miss);

                tb_bind(c, do_scmp);
                x_mov_rr(c, X_RDI, X_RAX);
                tc_sc_clear_xmm_unpinned(&cu->tc);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_str_eq_same_len);
                x_call_c_reg(c, X_RAX);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
                x_mov_rm(c, X_RCX, X_R13, -16);
                x_mov32_rm(c, X_RDX, X_R13, -8);
                x_test32_rr(c, X_RAX, X_RAX);
                x_mov_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_NE, eq_hit);
                x_jmp(c, eq_miss);

                tb_bind(c, non_str);
                x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
                if (has_br) {
                    int32_t slow_r = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, next_pos, done_lbl,
                                                 br_lbl, (uint32_t)cop2, (uint32_t)is_if_false);
                    int32_t ns_nrope = tb_new_label(c);
                    x_jcc(c, X_CC_NE, ns_nrope);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)aptr);
                    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_mov_mr(c, X_R13, 0, X_RAX);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_STRING);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow_r);
                    tb_bind(c, ns_nrope);
                } else {
                    int32_t slow_r = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, next_pos, done_lbl, -1,
                                                 (uint32_t)cop2, 0);
                    int32_t ns_nrope = tb_new_label(c);
                    x_jcc(c, X_CC_NE, ns_nrope);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)aptr);
                    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_mov_mr(c, X_R13, 0, X_RAX);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_STRING);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow_r);
                    tb_bind(c, ns_nrope);
                }
                /* Non-string, non-rope tag -> guaranteed not equal! Release if refcounted */
                {
                    int32_t ns_done = tb_new_label(c);
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NS, ns_done);
                    x_mov_rm(c, X_RAX, X_R13, -16);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, rel_rc1_f);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    tb_bind(c, ns_done);
                    if (has_br) {
                        x_sub64_ri(c, X_R13, 16);
                        int32_t eq_f_lbl = is_if_false ? (is_neq ? done_lbl : br_lbl)
                                                       : (is_neq ? br_lbl : done_lbl);
                        if (eq_f_lbl != done_lbl)
                            x_jmp(c, eq_f_lbl);
                        else
                            x_jmp(c, done_lbl);
                    } else {
                        x_mov_mi32(c, X_R13, -16, is_neq ? 1 : 0);
                        x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
                        x_jmp(c, done_lbl);
                    }
                }

                /* String eq_hit (RAX = JSString*, RDX = JS_TAG_STRING) */
                tb_bind(c, eq_hit);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, rel_rc1_t);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                if (has_br) {
                    x_sub64_ri(c, X_R13, 16);
                    int32_t eq_t_lbl =
                        is_if_false ? (is_neq ? br_lbl : done_lbl) : (is_neq ? done_lbl : br_lbl);
                    if (eq_t_lbl != done_lbl)
                        x_jmp(c, eq_t_lbl);
                    else
                        x_jmp(c, done_lbl);
                } else {
                    x_mov_mi32(c, X_R13, -16, is_neq ? 0 : 1);
                    x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
                    x_jmp(c, done_lbl);
                }

                /* String eq_miss (RAX = JSString*, RDX = JS_TAG_STRING) */
                tb_bind(c, eq_miss);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, rel_rc1_f);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                if (has_br) {
                    x_sub64_ri(c, X_R13, 16);
                    int32_t eq_f_lbl =
                        is_if_false ? (is_neq ? done_lbl : br_lbl) : (is_neq ? br_lbl : done_lbl);
                    if (eq_f_lbl != done_lbl)
                        x_jmp(c, eq_f_lbl);
                    else
                        x_jmp(c, done_lbl);
                } else {
                    x_mov_mi32(c, X_R13, -16, is_neq ? 1 : 0);
                    x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
                    x_jmp(c, done_lbl);
                }

                tb_bind(c, rel_rc1_t);
                x_sub64_ri(c, X_R13, 16);
                x_mov32_rm(c, X_RDX, X_R13, 8);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_rr(c, X_RSI, X_RAX);
                tc_sc_clear_xmm_unpinned(&cu->tc);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_release_rc1);
                x_call_c_reg(c, X_RAX);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
                if (has_br) {
                    int32_t eq_t_lbl =
                        is_if_false ? (is_neq ? br_lbl : done_lbl) : (is_neq ? done_lbl : br_lbl);
                    if (eq_t_lbl != done_lbl)
                        x_jmp(c, eq_t_lbl);
                    else
                        x_jmp(c, done_lbl);
                } else {
                    x_mov_mi32(c, X_R13, 0, is_neq ? 0 : 1);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, done_lbl);
                }

                tb_bind(c, rel_rc1_f);
                x_sub64_ri(c, X_R13, 16);
                x_mov32_rm(c, X_RDX, X_R13, 8);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_rr(c, X_RSI, X_RAX);
                tc_sc_clear_xmm_unpinned(&cu->tc);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_release_rc1);
                x_call_c_reg(c, X_RAX);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
                if (has_br) {
                    int32_t eq_f_lbl =
                        is_if_false ? (is_neq ? done_lbl : br_lbl) : (is_neq ? br_lbl : done_lbl);
                    if (eq_f_lbl != done_lbl)
                        x_jmp(c, eq_f_lbl);
                    else
                        x_jmp(c, done_lbl);
                } else {
                    x_mov_mi32(c, X_R13, 0, is_neq ? 1 : 0);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
                    x_add64_ri(c, X_R13, 16);
                }

                tb_bind(c, done_lbl);
                pos = has_br ? (p_after_eq + (uint32_t)tc_opcode_size(cop3)) : p_after_eq;
                {
                    *p_pos = pos;
                    return 1;
                }
            }
        }
    }

    /* === PR-5: Fused OP_typeof + OP_push_atom_value(atom) + OP_strict_eq/neq/eq/neq [+ branch] === */
    if (op == OP_typeof && next_pos + 5 < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos) &&
        bc[next_pos] == OP_push_atom_value && !tc_is_boundary(cu->tc.boundaries, next_pos + 5)) {
        int cop2 = bc[next_pos + 5];
        if (cop2 == OP_strict_eq || cop2 == OP_strict_neq || cop2 == OP_eq || cop2 == OP_neq) {
            uint32_t atom = get_u32(bc + next_pos + 1);
            if (!__JS_AtomIsTaggedInt(atom) && atom < (uint32_t)ctx->rt->atom_size &&
                ctx->rt->atom_array[atom] != NULL &&
                ctx->rt->atom_array[atom]->atom_type == JS_ATOM_TYPE_STRING) {
                tc_flush_tos(&cu->tc);
                int is_neq = (cop2 == OP_strict_neq || cop2 == OP_neq);
                uint32_t p_after_eq = next_pos + 6;
                int has_br = 0, cop3 = 0, is_if_false = 0;
                int32_t br_lbl = -1;
                if (p_after_eq < bc_len && !tc_is_boundary(cu->tc.boundaries, p_after_eq)) {
                    cop3 = bc[p_after_eq];
                    if (cop3 == OP_if_false || cop3 == OP_if_false8 || cop3 == OP_if_true ||
                        cop3 == OP_if_true8) {
                        has_br = 1;
                        is_if_false = (cop3 == OP_if_false || cop3 == OP_if_false8);
                        br_lbl = cu->tc.pc_labels[tc_branch_target(bc, p_after_eq, cop3)];
                    }
                }
                size_t hdda_off = 0;
                uint8_t hdda_mask = 0;
                {
                    hdda_off = tjit_bf_layout()->obj_htmldda_off;
                    hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
                }
                int32_t done_lbl = tb_new_label(c);
                int32_t is_t = tb_new_label(c), is_f = tb_new_label(c);
                int32_t rel_t = tb_new_label(c), rel_f = tb_new_label(c);
                int32_t rc1_t = tb_new_label(c), rc1_f = tb_new_label(c);

                x_mov32_rm(c, X_RDX, X_R13, -8); /* op1.tag */
                if (atom == JS_ATOM_string) {
                    x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
                    x_jcc(c, X_CC_E, rel_t);
                    x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
                    x_jcc(c, X_CC_E, rel_t);
                    x_jmp(c, rel_f);
                } else if (atom == JS_ATOM_number) {
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_E, is_t);
                    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                    x_jcc(c, X_CC_E, is_t);
                    x_jmp(c, rel_f);
                } else if (atom == JS_ATOM_boolean) {
                    x_cmp32_ri(c, X_RDX, JS_TAG_BOOL);
                    x_jcc(c, X_CC_E, is_t);
                    x_jmp(c, rel_f);
                } else if (atom == JS_ATOM_symbol) {
                    x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
                    x_jcc(c, X_CC_E, rel_t);
                    x_jmp(c, rel_f);
                } else if (atom == JS_ATOM_bigint) {
                    x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
                    x_jcc(c, X_CC_E, is_t);
                    x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
                    x_jcc(c, X_CC_E, rel_t);
                    x_jmp(c, rel_f);
                } else if (atom == JS_ATOM_undefined) {
                    x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                    x_jcc(c, X_CC_E, is_t);
                    if (hdda_mask) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, rel_f);
                        x_mov_rm(c, X_RAX, X_R13, -16);
                        x_test8_mi(c, X_RAX, (int32_t)hdda_off, hdda_mask);
                        x_jcc(c, X_CC_NE, rel_t);
                    }
                    x_jmp(c, rel_f);
                } else if (atom == JS_ATOM_object || atom == JS_ATOM_function) {
                    int want_fn = (atom == JS_ATOM_function);
                    int32_t chk_obj = tb_new_label(c), chk_cid_slow = tb_new_label(c);
                    if (!want_fn) {
                        x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                        x_jcc(c, X_CC_E, is_t);
                    }
                    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_E, chk_obj);
                    x_jmp(c, rel_f);

                    tb_bind(c, chk_obj);
                    x_mov_rm(c, X_RAX, X_R13, -16);
                    if (hdda_mask) {
                        x_test8_mi(c, X_RAX, (int32_t)hdda_off, hdda_mask);
                        x_jcc(c, X_CC_NE, rel_f);
                    }
                    x_movzx16_rm(c, X_RCX, X_RAX, offsetof(JSObject, class_id));
                    x_cmp32_ri(c, X_RCX, JS_CLASS_OBJECT);
                    x_jcc(c, X_CC_E, want_fn ? rel_f : rel_t);
                    x_cmp32_ri(c, X_RCX, JS_CLASS_ARRAY);
                    x_jcc(c, X_CC_E, want_fn ? rel_f : rel_t);
                    x_cmp32_ri(c, X_RCX, JS_CLASS_BYTECODE_FUNCTION);
                    x_jcc(c, X_CC_E, want_fn ? rel_t : rel_f);
                    x_cmp32_ri(c, X_RCX, JS_CLASS_C_FUNCTION);
                    x_jcc(c, X_CC_E, want_fn ? rel_t : rel_f);
                    x_jmp(c, chk_cid_slow);

                    tb_bind(c, chk_cid_slow);
                    x_mov_rr(c, X_RDI, X_R12);
                    x_mov_rr(c, X_RSI, X_RAX);
                    tc_sc_clear_xmm_unpinned(&cu->tc);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_is_callable_obj);
                    x_call_c_reg(c, X_RAX);
                    tc_sc_emit_reload_live_xmm(c, &cu->tc);
                    x_mov32_rm(c, X_RDX, X_R13, -8);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, want_fn ? rel_t : rel_f);
                    x_jmp(c, want_fn ? rel_f : rel_t);
                } else {
                    /* Non-standard typeof target string -> always false! */
                    x_jmp(c, rel_f);
                }

                tb_bind(c, rel_t);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NS, is_t);
                x_mov_rm(c, X_RAX, X_R13, -16);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, rc1_t);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                tb_bind(c, is_t);
                if (has_br) {
                    x_sub64_ri(c, X_R13, 16);
                    int32_t t_lbl =
                        is_if_false ? (is_neq ? br_lbl : done_lbl) : (is_neq ? done_lbl : br_lbl);
                    if (t_lbl != done_lbl)
                        x_jmp(c, t_lbl);
                    else
                        x_jmp(c, done_lbl);
                } else {
                    x_mov_mi32(c, X_R13, -16, is_neq ? 0 : 1);
                    x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
                    x_jmp(c, done_lbl);
                }

                tb_bind(c, rel_f);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NS, is_f);
                x_mov_rm(c, X_RAX, X_R13, -16);
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, rc1_f);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                tb_bind(c, is_f);
                if (has_br) {
                    x_sub64_ri(c, X_R13, 16);
                    int32_t f_lbl =
                        is_if_false ? (is_neq ? done_lbl : br_lbl) : (is_neq ? br_lbl : done_lbl);
                    if (f_lbl != done_lbl)
                        x_jmp(c, f_lbl);
                    else
                        x_jmp(c, done_lbl);
                } else {
                    x_mov_mi32(c, X_R13, -16, is_neq ? 1 : 0);
                    x_mov_mi32(c, X_R13, -8, JS_TAG_BOOL);
                    x_jmp(c, done_lbl);
                }

                tb_bind(c, rc1_t);
                x_sub64_ri(c, X_R13, 16);
                x_mov32_rm(c, X_RDX, X_R13, 8);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_rr(c, X_RSI, X_RAX);
                tc_sc_clear_xmm_unpinned(&cu->tc);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_release_rc1);
                x_call_c_reg(c, X_RAX);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
                if (has_br) {
                    int32_t t_lbl =
                        is_if_false ? (is_neq ? br_lbl : done_lbl) : (is_neq ? done_lbl : br_lbl);
                    if (t_lbl != done_lbl)
                        x_jmp(c, t_lbl);
                    else
                        x_jmp(c, done_lbl);
                } else {
                    x_mov_mi32(c, X_R13, 0, is_neq ? 0 : 1);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, done_lbl);
                }

                tb_bind(c, rc1_f);
                x_sub64_ri(c, X_R13, 16);
                x_mov32_rm(c, X_RDX, X_R13, 8);
                x_mov_rr(c, X_RDI, X_R12);
                x_mov_rr(c, X_RSI, X_RAX);
                tc_sc_clear_xmm_unpinned(&cu->tc);
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_release_rc1);
                x_call_c_reg(c, X_RAX);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
                if (has_br) {
                    int32_t f_lbl =
                        is_if_false ? (is_neq ? done_lbl : br_lbl) : (is_neq ? br_lbl : done_lbl);
                    if (f_lbl != done_lbl)
                        x_jmp(c, f_lbl);
                    else
                        x_jmp(c, done_lbl);
                } else {
                    x_mov_mi32(c, X_R13, 0, is_neq ? 1 : 0);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
                    x_add64_ri(c, X_R13, 16);
                }

                tb_bind(c, done_lbl);
                pos = has_br ? (p_after_eq + (uint32_t)tc_opcode_size(cop3)) : p_after_eq;
                {
                    *p_pos = pos;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static inline int tc_try_emit_cmp_branch_peephole(TJitCompileCtx *cu, uint32_t *p_pos, int op,
                                                  uint32_t next_pos)
{
    JSContext *ctx = cu->ctx;
    JSRuntime *rt = cu->rt;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    uint32_t pos = *p_pos;
    (void)ctx;
    (void)rt;
    (void)jrt;
    (void)b;
    (void)bc;
    (void)bc_len;
    (void)c;
    (void)op;
    (void)next_pos;
    /* Peephole: Compare + Branch Fusion (G4-2: consumes Dual-Slot Virtual TOS with 0 R13 traffic!) */
    if ((op == OP_lt || op == OP_lte || op == OP_gt || op == OP_gte || op == OP_eq ||
         op == OP_neq || op == OP_strict_eq || op == OP_strict_neq) &&
        next_pos < bc_len && !(cu->tc.boundaries[next_pos >> 3] & (1u << (next_pos & 7)))) {
        int next_op = bc[next_pos];
        if (next_op == OP_if_false || next_op == OP_if_false8 || next_op == OP_if_true ||
            next_op == OP_if_true8) {
            int32_t br_tgt = tc_branch_target(bc, next_pos, next_op);
            int32_t br_lbl = cu->tc.pc_labels[br_tgt];
            int is_if_false = (next_op == OP_if_false || next_op == OP_if_false8);
            int cc = tc_cmp_to_x86_cc(op);
            int taken_cc = is_if_false ? (cc ^ 1) : cc;

            /* AC4-a: Zero-stack, zero-RC, zero-stub inline BORROW vs CONST_IMM(UNDEFINED/NULL/BOOL)! */
            if (cu->tc.vs_depth == 2 &&
                (op == OP_strict_eq || op == OP_strict_neq || op == OP_eq || op == OP_neq)) {
                int b_idx = -1, c_idx = -1;
                if (cu->tc.vs[0].kind == TJIT_VS_BORROW && cu->tc.vs[1].kind == TJIT_VS_CONST_IMM) {
                    b_idx = 0;
                    c_idx = 1;
                } else if (cu->tc.vs[1].kind == TJIT_VS_BORROW &&
                           cu->tc.vs[0].kind == TJIT_VS_CONST_IMM) {
                    b_idx = 1;
                    c_idx = 0;
                }
                if (b_idx >= 0) {
                    int32_t ctag = cu->tc.vs[c_idx].tag;
                    int32_t cimm = cu->tc.vs[c_idx].imm;
                    uint8_t breg = cu->tc.vs[b_idx].base_reg;
                    int32_t bdisp = cu->tc.vs[b_idx].disp;
                    int want_eq =
                        ((op == OP_strict_eq || op == OP_eq) ? !is_if_false : is_if_false);
                    if ((op == OP_strict_eq || op == OP_strict_neq) &&
                        (ctag == JS_TAG_UNDEFINED || ctag == JS_TAG_NULL)) {
                        x_cmp32_mi(c, breg, bdisp + 8, ctag);
                        x_jcc(c, want_eq ? X_CC_E : X_CC_NE, br_lbl);
                        cu->tc.vs_depth = 0;
                        pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                        {
                            *p_pos = pos;
                            return 1;
                        }
                    }
                    if ((op == OP_strict_eq || op == OP_strict_neq) && ctag == JS_TAG_BOOL) {
                        int32_t fall_b = tb_new_label(c);
                        x_cmp32_mi(c, breg, bdisp + 8, JS_TAG_BOOL);
                        x_jcc(c, X_CC_NE, want_eq ? fall_b : br_lbl);
                        x_cmp32_mi(c, breg, bdisp, cimm);
                        x_jcc(c, want_eq ? X_CC_E : X_CC_NE, br_lbl);
                        tb_bind(c, fall_b);
                        cu->tc.vs_depth = 0;
                        pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                        {
                            *p_pos = pos;
                            return 1;
                        }
                    }
                    if ((op == OP_eq || op == OP_neq) &&
                        (ctag == JS_TAG_UNDEFINED || ctag == JS_TAG_NULL)) {
                        size_t hdda_off = tjit_bf_layout()->obj_htmldda_off;
                        uint8_t hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
                        int32_t fall_nu = tb_new_label(c);
                        x_mov32_rm(c, X_RDX, breg, bdisp + 8);
                        x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                        x_jcc(c, X_CC_E, want_eq ? br_lbl : fall_nu);
                        x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                        x_jcc(c, X_CC_E, want_eq ? br_lbl : fall_nu);
                        if (hdda_mask) {
                            int32_t not_obj_nu = tb_new_label(c), cold_hdda = tb_new_label(c);
                            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_nu,
                                                       br_lbl, (uint32_t)op, (uint32_t)is_if_false);
                            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                            x_jcc(c, X_CC_NE, not_obj_nu);
                            x_mov_rm(c, X_RAX, breg, bdisp);
                            x_test8_mi(c, X_RAX, (int32_t)hdda_off, hdda_mask);
                            x_jcc(c, X_CC_NE, cold_hdda);
                            tb_bind(c, not_obj_nu);
                            if (!want_eq)
                                x_jmp(c, br_lbl);
                            x_jmp(c, fall_nu);
                            tb_bind(c, cold_hdda);
                            tc_emit_push_vslot_code(c, cu->tc.vs[0].kind, cu->tc.vs[0].base_reg,
                                                    cu->tc.vs[0].disp, cu->tc.vs[0].imm,
                                                    cu->tc.vs[0].tag);
                            tc_emit_push_vslot_code(c, cu->tc.vs[1].kind, cu->tc.vs[1].base_reg,
                                                    cu->tc.vs[1].disp, cu->tc.vs[1].imm,
                                                    cu->tc.vs[1].tag);
                            x_jmp(c, slow);
                        } else {
                            if (!want_eq)
                                x_jmp(c, br_lbl);
                        }
                        tb_bind(c, fall_nu);
                        cu->tc.vs_depth = 0;
                        pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                        {
                            *p_pos = pos;
                            return 1;
                        }
                    }
                }
            }

            /* AC4-b: Zero-push, zero-RC VS_BORROW + VS_BORROW & VS_CONST_IMM(INT) + VS_BORROW fast paths! */
            if (cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_BORROW &&
                cu->tc.vs[1].kind == TJIT_VS_BORROW) {
                uint8_t b0 = cu->tc.vs[0].base_reg, b1 = cu->tc.vs[1].base_reg;
                int32_t d0 = cu->tc.vs[0].disp, d1 = cu->tc.vs[1].disp;
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                x_mov32_rm(c, X_RDX, b0, d0 + 8);
                x_mov32_rm(c, X_R8, b1, d1 + 8);
                x_mov32_rr(c, X_R9, X_RDX);
                x_or32_rr(c, X_R9, X_R8);
                x_jcc(c, X_CC_NE, cold_fb);
                x_mov32_rm(c, X_RAX, b0, d0);
                x_cmp32_rm(c, X_RAX, b1, d1);
                x_jcc(c, taken_cc, br_lbl);
                x_jmp(c, fall_lbl);

                tb_bind(c, cold_fb);
                {
                    uint8_t *cbr = jrt ? tjit_ensure_cmp_br_reg_stub(jrt, op) : NULL;
                    if (cbr) {
                        int32_t do_slow_push = tb_new_label(c);
                        x_mov_rm(c, X_RAX, b0, d0);
                        x_mov_rm(c, X_RCX, b1, d1);
                        x_call_stub(c, jrt, cbr);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, do_slow_push);
                        x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                        x_jmp(c, fall_lbl);
                        tb_bind(c, do_slow_push);
                    }
                    tc_emit_push_vslot_code(c, TJIT_VS_BORROW, b0, d0, 0, 0);
                    tc_emit_push_vslot_code(c, TJIT_VS_BORROW, b1, d1, 0, 0);
                    x_jmp(c, slow);
                }
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }
            if (cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_CONST_IMM &&
                cu->tc.vs[0].tag == JS_TAG_INT && cu->tc.vs[1].kind == TJIT_VS_BORROW) {
                int32_t lhs_imm = cu->tc.vs[0].imm;
                uint8_t b1 = cu->tc.vs[1].base_reg;
                int32_t d1 = cu->tc.vs[1].disp;
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                x_cmp32_mi(c, b1, d1 + 8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, cold_fb);
                x_mov_ri32(c, X_RAX, lhs_imm);
                x_cmp32_rm(c, X_RAX, b1, d1);
                x_jcc(c, taken_cc, br_lbl);
                x_jmp(c, fall_lbl);
                tb_bind(c, cold_fb);
                {
                    uint8_t *cbr = jrt ? tjit_ensure_cmp_br_reg_stub(jrt, op) : NULL;
                    if (cbr) {
                        int32_t do_slow_push = tb_new_label(c);
                        x_mov_ri32(c, X_RAX, lhs_imm);
                        x_xor32_rr(c, X_RDX, X_RDX);
                        x_load_jsval(c, X_RCX, X_R8, b1, d1);
                        x_call_stub(c, jrt, cbr);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, do_slow_push);
                        x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                        x_jmp(c, fall_lbl);
                        tb_bind(c, do_slow_push);
                    }
                    tc_emit_push_vslot_code(c, TJIT_VS_CONST_IMM, 0, 0, lhs_imm, JS_TAG_INT);
                    tc_emit_push_vslot_code(c, TJIT_VS_BORROW, b1, d1, 0, 0);
                    x_jmp(c, slow);
                }
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }

            /* G5-1b: Zero-stack XMM3 / XMM0 / INT_RAX Compare + Branch fast paths! */
            if (cu->tc.vs_depth == 2 &&
                (cu->tc.vs[0].kind == TJIT_VS_INT_XMM3 || cu->tc.vs[0].kind == TJIT_VS_F64_XMM3 ||
                 cu->tc.vs[0].kind == TJIT_VS_F64_XMM0) &&
                (cu->tc.vs[1].kind == TJIT_VS_INT_RAX || cu->tc.vs[1].kind == TJIT_VS_F64_XMM0 ||
                 (cu->tc.vs[1].kind == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT))) {
                if (cu->tc.vs[0].kind == TJIT_VS_INT_XMM3 &&
                    (cu->tc.vs[1].kind == TJIT_VS_INT_RAX ||
                     cu->tc.vs[1].kind == TJIT_VS_CONST_IMM)) {
                    x_movd_rx(c, X_RCX, 3);
                    if (cu->tc.vs[1].kind == TJIT_VS_INT_RAX)
                        x_cmp32_rr(c, X_RCX, X_RAX);
                    else
                        x_cmp32_ri(c, X_RCX, cu->tc.vs[1].imm);
                    x_jcc(c, taken_cc, br_lbl);
                    cu->tc.vs_depth = 0;
                    pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
                int32_t fall_lbl = tb_new_label(c);
                int x1 = (cu->tc.vs[0].kind == TJIT_VS_F64_XMM3)
                             ? 3
                             : (cu->tc.vs[0].kind == TJIT_VS_F64_XMM0 ? 0 : 1);
                if (cu->tc.vs[0].kind == TJIT_VS_INT_XMM3) {
                    x_movd_rx(c, X_RCX, 3);
                    x_cvtsi2sd(c, 1, X_RCX);
                }
                int x2 = 2;
                if (cu->tc.vs[1].kind == TJIT_VS_F64_XMM0)
                    x2 = 0;
                else if (cu->tc.vs[1].kind == TJIT_VS_INT_RAX)
                    x_cvtsi2sd(c, 2, X_RAX);
                else {
                    x_mov_ri32(c, X_RCX, cu->tc.vs[1].imm);
                    x_cvtsi2sd(c, 2, X_RCX);
                }
                x_ucomisd(c, x1, x2);
                {
                    int is_neq = (op == OP_neq || op == OP_strict_neq);
                    int nan_br = is_if_false ? !is_neq : is_neq;
                    x_jcc(c, TJIT_CC_FP_NAN, nan_br ? br_lbl : fall_lbl);
                    int fcc = (op == OP_lt)                         ? X_CC_B
                              : (op == OP_lte)                      ? X_CC_BE
                              : (op == OP_gt)                       ? X_CC_A
                              : (op == OP_gte)                      ? X_CC_AE
                              : (op == OP_eq || op == OP_strict_eq) ? X_CC_E
                                                                    : X_CC_NE;
                    x_jcc(c, is_if_false ? (fcc ^ 1) : fcc, br_lbl);
                }
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }
            if (cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_INT_XMM3 &&
                (cu->tc.vs[1].kind == TJIT_VS_VAL_REG || cu->tc.vs[1].kind == TJIT_VS_BORROW)) {
                int is_vr = (cu->tc.vs[1].kind == TJIT_VS_VAL_REG);
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                if (is_vr) {
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, cold_fb);
                    x_movd_rx(c, X_RCX, 3);
                    x_cmp32_rr(c, X_RCX, X_RAX);
                } else {
                    x_cmp32_mi(c, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp + 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, cold_fb);
                    x_movd_rx(c, X_RCX, 3);
                    x_cmp32_rm(c, X_RCX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                }
                x_jcc(c, taken_cc, br_lbl);
                x_jmp(c, fall_lbl);
                tb_bind(c, cold_fb);
                if (!is_vr && jrt) {
                    uint8_t *cbr = tjit_ensure_cmp_br_reg_stub(jrt, op);
                    if (cbr) {
                        int32_t do_sp = tb_new_label(c);
                        x_movd_rx(c, X_RAX, 3);
                        x_xor32_rr(c, X_RDX, X_RDX);
                        x_load_jsval(c, X_RCX, X_R8, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                        x_call_stub(c, jrt, cbr);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, do_sp);
                        x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                        x_jmp(c, fall_lbl);
                        tb_bind(c, do_sp);
                    }
                }
                tc_emit_push_vslot_code(c, TJIT_VS_INT_XMM3, 0, 0, 0, 0);
                tc_emit_push_vslot_code(c, cu->tc.vs[1].kind, cu->tc.vs[1].base_reg,
                                        cu->tc.vs[1].disp, 0, 0);
                x_jmp(c, slow);
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }
            if (cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_VAL_XMM3 &&
                (cu->tc.vs[1].kind == TJIT_VS_INT_RAX || cu->tc.vs[1].kind == TJIT_VS_VAL_REG ||
                 cu->tc.vs[1].kind == TJIT_VS_BORROW ||
                 (cu->tc.vs[1].kind == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT))) {
                uint8_t k1 = cu->tc.vs[1].kind;
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                x_pshufd(c, 2, 3, 0xEE);
                x_movd_rx(c, X_R9, 2);
                x_test32_rr(c, X_R9, X_R9);
                x_jcc(c, X_CC_NE, cold_fb);
                x_movd_rx(c, X_RCX, 3);
                if (k1 == TJIT_VS_INT_RAX) {
                    x_cmp32_rr(c, X_RCX, X_RAX);
                } else if (k1 == TJIT_VS_VAL_REG) {
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, cold_fb);
                    x_cmp32_rr(c, X_RCX, X_RAX);
                } else if (k1 == TJIT_VS_CONST_IMM) {
                    x_cmp32_ri(c, X_RCX, cu->tc.vs[1].imm);
                } else {
                    x_cmp32_mi(c, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp + 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, cold_fb);
                    x_cmp32_rm(c, X_RCX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                }
                x_jcc(c, taken_cc, br_lbl);
                x_jmp(c, fall_lbl);

                tb_bind(c, cold_fb);
                tc_emit_push_vslot_code(c, TJIT_VS_VAL_XMM3, 0, 0, 0, 0);
                tc_emit_push_vslot_code(c, k1, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp,
                                        cu->tc.vs[1].imm, cu->tc.vs[1].tag);
                {
                    uint8_t *cb_st = jrt ? tjit_ensure_cmp_br_stub(jrt, op) : NULL;
                    if (cb_st) {
                        x_mov32_rm(c, X_RDX, X_R13, -24);
                        x_mov32_rm(c, X_R8, X_R13, -8);
                        x_call_stub(c, jrt, cb_st);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, slow);
                        x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                    } else {
                        x_jmp(c, slow);
                    }
                }
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }

            /* Fast-path when RHS is VS_CONST_IMM(JS_TAG_INT) and LHS is in vs[0] (INT_RAX, VAL_REG, or BORROW)! */
            if (cu->tc.vs_depth == 2 && cu->tc.vs[1].kind == TJIT_VS_CONST_IMM &&
                cu->tc.vs[1].tag == JS_TAG_INT &&
                (cu->tc.vs[0].kind == TJIT_VS_INT_RAX || cu->tc.vs[0].kind == TJIT_VS_VAL_REG ||
                 cu->tc.vs[0].kind == TJIT_VS_BORROW)) {
                int32_t rhs_imm = cu->tc.vs[1].imm;
                if (cu->tc.vs[0].kind == TJIT_VS_INT_RAX) {
                    x_cmp32_ri(c, X_RAX, rhs_imm);
                    x_jcc(c, taken_cc, br_lbl);
                    cu->tc.vs_depth = 0;
                    pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                    {
                        *p_pos = pos;
                        return 1;
                    }
                }
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                if (cu->tc.vs[0].kind == TJIT_VS_VAL_REG) {
                    /* E.g. if (this.kind === 42) or if (node.type !== 1): RAX:RDX holds owned JSValue! */
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, cold_fb);
                    x_cmp32_ri(c, X_RAX, rhs_imm);
                    x_jcc(c, taken_cc, br_lbl);
                    x_jmp(c, fall_lbl);
                    tb_bind(c, cold_fb);
                    /* Fast reject non-F64 non-ref or refcounted on === / !== when possible via cmp_br_stub */
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_mov_mi32(c, X_R13, 16, rhs_imm);
                    x_mov_mi32(c, X_R13, 24, JS_TAG_INT);
                    x_add64_ri(c, X_R13, 32);
                } else {
                    /* VS_BORROW: compare slot in place without loading 64-bit ptr or touching refcount! */
                    x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, cold_fb);
                    x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, rhs_imm);
                    x_jcc(c, taken_cc, br_lbl);
                    x_jmp(c, fall_lbl);
                    tb_bind(c, cold_fb);
                    {
                        uint8_t *cbr = jrt ? tjit_ensure_cmp_br_reg_stub(jrt, op) : NULL;
                        if (cbr) {
                            int32_t do_sp = tb_new_label(c);
                            x_load_jsval(c, X_RAX, X_RDX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                            x_mov_ri32(c, X_RCX, rhs_imm);
                            x_xor32_rr(c, X_R8, X_R8);
                            x_call_stub(c, jrt, cbr);
                            x_test32_rr(c, X_RAX, X_RAX);
                            x_jcc(c, X_CC_S, do_sp);
                            x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                            x_jmp(c, fall_lbl);
                            tb_bind(c, do_sp);
                        }
                    }
                    tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[0].base_reg,
                                            cu->tc.vs[0].disp, 0, 0);
                    x_mov_mi32(c, X_R13, 0, rhs_imm);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow);
                }
                {
                    uint8_t *cb_st = jrt ? tjit_ensure_cmp_br_stub(jrt, op) : NULL;
                    if (cb_st) {
                        x_mov32_rm(c, X_RDX, X_R13, -24);
                        x_mov32_rm(c, X_R8, X_R13, -8);
                        x_call_stub(c, jrt, cb_st);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, slow);
                        x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                    } else {
                        x_jmp(c, slow);
                    }
                }
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }

            /* Fast-path when vs_depth == 2 and both are INT_RAX / BORROW! */
            if (cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_INT_RAX &&
                cu->tc.vs[1].kind == TJIT_VS_BORROW) {
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                x_cmp32_mi(c, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp + 8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, cold_fb);
                x_cmp32_rm(c, X_RAX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                x_jcc(c, taken_cc, br_lbl);
                x_jmp(c, fall_lbl);
                tb_bind(c, cold_fb);
                {
                    uint8_t *cbr = jrt ? tjit_ensure_cmp_br_reg_stub(jrt, op) : NULL;
                    if (cbr) {
                        int32_t do_sp = tb_new_label(c);
                        x_mov32_rr(c, X_R9, X_RAX);
                        x_xor32_rr(c, X_RDX, X_RDX);
                        x_load_jsval(c, X_RCX, X_R8, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                        x_call_stub(c, jrt, cbr);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, do_sp);
                        x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                        x_jmp(c, fall_lbl);
                        tb_bind(c, do_sp);
                        x_mov32_rr(c, X_RAX, X_R9);
                    }
                }
                tc_emit_push_vslot_code(c, TJIT_VS_INT_RAX, 0, 0, 0, 0);
                tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp,
                                        0, 0);
                x_jmp(c, slow);
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }

            /* Fast-path: vs_depth == 2 && vs[0] == BORROW && (vs[1] == INT_RAX || vs[1] == VAL_REG) (e.g. i < arr.length, x === obj.prop)! */
            if (cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_BORROW &&
                (cu->tc.vs[1].kind == TJIT_VS_INT_RAX || cu->tc.vs[1].kind == TJIT_VS_VAL_REG)) {
                int is_vr = (cu->tc.vs[1].kind == TJIT_VS_VAL_REG);
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                if (is_vr) {
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, cold_fb);
                }
                x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, cold_fb);
                x_mov32_rm(c, X_RCX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                x_cmp32_rr(c, X_RCX, X_RAX);
                x_jcc(c, taken_cc, br_lbl);
                x_jmp(c, fall_lbl);
                tb_bind(c, cold_fb);
                if (!is_vr && jrt) {
                    uint8_t *cbr = tjit_ensure_cmp_br_reg_stub(jrt, op);
                    if (cbr) {
                        int32_t do_sp = tb_new_label(c);
                        x_mov32_rr(c, X_RCX, X_RAX);
                        x_xor32_rr(c, X_R8, X_R8);
                        x_load_jsval(c, X_RAX, X_RDX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                        x_call_stub(c, jrt, cbr);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, do_sp);
                        x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                        x_jmp(c, fall_lbl);
                        tb_bind(c, do_sp);
                        x_mov32_rr(c, X_RAX, X_RCX);
                    }
                }
                tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp,
                                        0, 0);
                tc_emit_push_vslot_code(c, cu->tc.vs[1].kind, 0, 0, 0, 0);
                if (is_vr) {
                    uint8_t *cb_st = jrt ? tjit_ensure_cmp_br_stub(jrt, op) : NULL;
                    if (cb_st) {
                        x_mov32_rm(c, X_RDX, X_R13, -24);
                        x_mov32_rm(c, X_R8, X_R13, -8);
                        x_call_stub(c, jrt, cb_st);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, slow);
                        x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                    } else {
                        x_jmp(c, slow);
                    }
                } else {
                    x_jmp(c, slow);
                }
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }

            /* Fast-path: vs_depth == 2 && vs[0] == VAL_REG && vs[1] == BORROW (e.g. this.pos < limit, a.x === y)! */
            if (cu->tc.vs_depth == 2 && cu->tc.vs[0].kind == TJIT_VS_VAL_REG &&
                cu->tc.vs[1].kind == TJIT_VS_BORROW) {
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, cold_fb);
                x_cmp32_mi(c, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp + 8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, cold_fb);
                x_cmp32_rm(c, X_RAX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                x_jcc(c, taken_cc, br_lbl);
                x_jmp(c, fall_lbl);
                tb_bind(c, cold_fb);
                tc_emit_push_vslot_code(c, TJIT_VS_VAL_REG, 0, 0, 0, 0);
                tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp,
                                        0, 0);
                uint8_t *cb_st = jrt ? tjit_ensure_cmp_br_stub(jrt, op) : NULL;
                if (cb_st) {
                    x_mov32_rm(c, X_RDX, X_R13, -24);
                    x_mov32_rm(c, X_R8, X_R13, -8);
                    x_call_stub(c, jrt, cb_st);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_S, slow);
                    x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                } else {
                    x_jmp(c, slow);
                }
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }

            /* Fast-path: vs_depth == 1 && (vs[0] == INT_RAX || vs[0] == VAL_REG) (e.g. this.pos < this.len)! */
            if (cu->tc.vs_depth == 1 &&
                (cu->tc.vs[0].kind == TJIT_VS_INT_RAX || cu->tc.vs[0].kind == TJIT_VS_VAL_REG)) {
                int is_vr = (cu->tc.vs[0].kind == TJIT_VS_VAL_REG);
                int32_t fall_lbl = tb_new_label(c), cold_fb = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                           (uint32_t)op, (uint32_t)is_if_false);
                if (is_vr) {
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, cold_fb);
                }
                x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, cold_fb);
                x_mov32_rm(c, X_RCX, X_R13, -16);
                x_sub64_ri(c, X_R13, 16);
                x_cmp32_rr(c, X_RCX, X_RAX);
                x_jcc(c, taken_cc, br_lbl);
                x_jmp(c, fall_lbl);
                tb_bind(c, cold_fb);
                tc_emit_push_vslot_code(c, cu->tc.vs[0].kind, 0, 0, 0, 0);
                uint8_t *cb_st = jrt ? tjit_ensure_cmp_br_stub(jrt, op) : NULL;
                if (cb_st) {
                    x_mov32_rm(c, X_RDX, X_R13, -24);
                    x_mov32_rm(c, X_R8, X_R13, -8);
                    x_call_stub(c, jrt, cb_st);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_S, slow);
                    x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                } else {
                    x_jmp(c, slow);
                }
                tb_bind(c, fall_lbl);
                cu->tc.vs_depth = 0;
                pos = next_pos + (uint32_t)tc_opcode_size(next_op);
                {
                    *p_pos = pos;
                    return 1;
                }
            }

            tc_flush_tos(&cu->tc);
            int32_t fall_lbl = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_CMP_BRANCH, pos, fall_lbl, br_lbl,
                                       (uint32_t)op, (uint32_t)is_if_false);

            int32_t f64_cmp_lbl = tb_new_label(c);
            /* Check both operands are JS_TAG_INT (0) */
            x_mov32_rm(c, X_RDX, X_R13, -24); /* sp[-2].tag */
            x_mov32_rm(c, X_R8, X_R13, -8);   /* sp[-1].tag */
            x_mov32_rr(c, X_R9, X_RDX);
            x_or32_rr(c, X_R9, X_R8);
            x_test32_rr(c, X_R9, X_R9);
            x_jcc(c, X_CC_NE, f64_cmp_lbl);

            x_mov32_rm(c, X_RAX, X_R13, -32); /* sp[-2].int32 */
            x_mov32_rm(c, X_RCX, X_R13, -16); /* sp[-1].int32 */
            x_sub64_ri(c, X_R13, 32);
            x_cmp32_rr(c, X_RAX, X_RCX);
            x_jcc(c, taken_cc, br_lbl);
            x_jmp(c, fall_lbl);

            tb_bind(c, f64_cmp_lbl);
            {
                uint8_t *cb_st = jrt ? tjit_ensure_cmp_br_stub(jrt, op) : NULL;
                if (cb_st) {
                    x_call_stub(c, jrt, cb_st);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_S, slow);
                    x_jcc(c, is_if_false ? X_CC_E : X_CC_NE, br_lbl);
                } else {
                    x_jmp(c, slow);
                }
            }
            tb_bind(c, fall_lbl);

            pos = next_pos + (uint32_t)tc_opcode_size(next_op);
            {
                *p_pos = pos;
                return 1;
            }
        }
    }

    return 0;
}

static inline int tc_try_emit_pass1_peepholes(TJitCompileCtx *cu, uint32_t *p_pos, int op,
                                              uint32_t next_pos)
{
    if (tc_try_emit_ic_and_switch_peepholes(cu, p_pos, op, next_pos))
        return 1;
    if (tc_try_emit_slot_super_peepholes(cu, p_pos, op, next_pos))
        return 1;
    if (tc_try_emit_eq_and_typeof_peepholes(cu, p_pos, op, next_pos))
        return 1;
    if (tc_try_emit_cmp_branch_peephole(cu, p_pos, op, next_pos))
        return 1;
    return 0;
}
