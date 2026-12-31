/* QuickJS-Turbo AArch64 Tier-2 Pass-1 Opcode Fragment: Properties, Arrays, Calls & Ctors */
case OP_get_field:
case OP_get_field2: {
    uint32_t atom = get_u32(bc + pos + 1);
    int is_f2 = (op == OP_get_field2);
#ifdef QJS_PROPERTY_IC
    if (is_f2 && next_pos < bc_len && !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u)))) {
        /* U61-3: Zero-DCS AArch64 Tier-2 `<slot>.pop()` and `<slot>.push(<slot_or_imm>)` fast lane! */
        if (cu->vs_depth >= 1u && (cu->vs[cu->vs_depth - 1u].kind == A64_VS_BORROW ||
                                   cu->vs[cu->vs_depth - 1u].kind == A64_VS_PIN_OBJ)) {
            if (next_pos + 3u <= bc_len && bc[next_pos] == OP_call_method &&
                get_u16(bc + next_pos + 1) == 0) {
                uint32_t after_cm = next_pos + 3u;
                if (after_cm < bc_len && cu->pc_labels[after_cm] < 0 &&
                    (!cu->cur_lp1 || after_cm < cu->loops[cu->cur_lp1 - 1u].end_pc) &&
                    tjit_prepare_arr_pop_push_meta(ctx, jrt, atom, 0)) {
                    uint8_t *pop_st = tjit_a64_ensure_arr_pop_push_fast_stub(jrt, 0);
                    if (pop_st) {
                        while (cu->vs_depth > 1u)
                            a64_t2_flush_vs_bottom(cu, pos);
                        A64T2VSlot recv = cu->vs[0];
                        cu->pc_labels[after_cm] = tb_new_label(c);
                        cu->boundaries[after_cm >> 3] |= (uint8_t)(1u << (after_cm & 7u));
                        int32_t pop_miss = tb_new_label(c);
                        if (recv.kind == A64_VS_PIN_OBJ) {
                            a64_mov_rr(c, 1, A64_X8, recv.reg);
                        } else {
                            int breg = recv.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                            a64_ldp_jsval(c, A64_X8, A64_X9, breg, (int32_t)(recv.idx * 16u));
                            a64_cmn_ri(c, 0, A64_X9, 1);
                            a64_b_cond_lbl(c, A64_CC_NE, pop_miss);
                        }
                        a64_call_stub_ptr(c, jrt, pop_st);
                        a64_cbnz_lbl(c, 0, A64_X2, pop_miss);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, cu->pc_labels[after_cm]);
                        tb_bind_label(c, pop_miss);
                    }
                }
            } else {
                uint8_t aop0 = bc[next_pos];
                int arg_mode = 0, abase_is_arg = 0;
                uint32_t aloc = 0, asz = 0;
                int32_t aimm = 0, atag = JS_TAG_INT;
                if (aop0 >= OP_get_loc0 && aop0 <= OP_get_loc3) {
                    arg_mode = 1;
                    asz = 1u;
                    aloc = (uint32_t)(aop0 - OP_get_loc0);
                } else if (aop0 == OP_get_loc8 && next_pos + 2u <= bc_len) {
                    arg_mode = 1;
                    asz = 2u;
                    aloc = bc[next_pos + 1];
                } else if (aop0 == OP_get_loc && next_pos + 3u <= bc_len) {
                    arg_mode = 1;
                    asz = 3u;
                    aloc = get_u16(bc + next_pos + 1);
                } else if (aop0 >= OP_get_arg0 && aop0 <= OP_get_arg3) {
                    arg_mode = 1;
                    abase_is_arg = 1;
                    asz = 1u;
                    aloc = (uint32_t)(aop0 - OP_get_arg0);
                } else if (aop0 == OP_get_arg && next_pos + 3u <= bc_len) {
                    arg_mode = 1;
                    abase_is_arg = 1;
                    asz = 3u;
                    aloc = get_u16(bc + next_pos + 1);
                } else if (aop0 >= OP_push_minus1 && aop0 <= OP_push_7) {
                    arg_mode = 2;
                    asz = 1u;
                    aimm = (int32_t)aop0 - (int32_t)OP_push_0;
                } else if (aop0 == OP_push_i8 && next_pos + 2u <= bc_len) {
                    arg_mode = 2;
                    asz = 2u;
                    aimm = (int8_t)bc[next_pos + 1];
                } else if (aop0 == OP_push_i16 && next_pos + 3u <= bc_len) {
                    arg_mode = 2;
                    asz = 3u;
                    aimm = (int16_t)get_u16(bc + next_pos + 1);
                } else if (aop0 == OP_push_i32 && next_pos + 5u <= bc_len) {
                    arg_mode = 2;
                    asz = 5u;
                    aimm = (int32_t)get_u32(bc + next_pos + 1);
                } else if (aop0 == OP_push_true || aop0 == OP_push_false) {
                    arg_mode = 2;
                    asz = 1u;
                    aimm = (aop0 == OP_push_true) ? 1 : 0;
                    atag = JS_TAG_BOOL;
                } else if (aop0 == OP_null || aop0 == OP_undefined) {
                    arg_mode = 2;
                    asz = 1u;
                    aimm = 0;
                    atag = (aop0 == OP_null) ? JS_TAG_NULL : JS_TAG_UNDEFINED;
                }
                uint32_t p_cm = next_pos + asz;
                if (arg_mode != 0 && p_cm + 3u < bc_len &&
                    !(cu->boundaries[p_cm >> 3] & (1u << (p_cm & 7u))) &&
                    bc[p_cm] == OP_call_method && get_u16(bc + p_cm + 1) == 1) {
                    uint32_t after_cm = p_cm + 3u;
                    int fuse_drop = (after_cm + 1u < bc_len && bc[after_cm] == OP_drop &&
                                     cu->pc_labels[after_cm] < 0 &&
                                     !(cu->boundaries[after_cm >> 3] & (1u << (after_cm & 7u))));
                    uint32_t join_pc = fuse_drop ? (after_cm + 1u) : after_cm;
                    if (join_pc < bc_len && cu->pc_labels[join_pc] < 0 &&
                        (!cu->cur_lp1 || join_pc < cu->loops[cu->cur_lp1 - 1u].end_pc) &&
                        tjit_prepare_arr_pop_push_meta(ctx, jrt, atom, 1)) {
                        uint8_t *push_st = tjit_a64_ensure_arr_pop_push_fast_stub(jrt, 1);
                        if (push_st) {
                            while (cu->vs_depth > 1u)
                                a64_t2_flush_vs_bottom(cu, pos);
                            A64T2VSlot recv = cu->vs[0];
                            cu->pc_labels[join_pc] = tb_new_label(c);
                            cu->boundaries[join_pc >> 3] |= (uint8_t)(1u << (join_pc & 7u));
                            int32_t push_miss = tb_new_label(c);
                            if (recv.kind == A64_VS_PIN_OBJ) {
                                a64_mov_rr(c, 1, A64_X8, recv.reg);
                            } else {
                                int breg = recv.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                                a64_ldp_jsval(c, A64_X8, A64_X9, breg, (int32_t)(recv.idx * 16u));
                                a64_cmn_ri(c, 0, A64_X9, 1);
                                a64_b_cond_lbl(c, A64_CC_NE, push_miss);
                            }
                            if (arg_mode == 1) {
                                const A64T2PinSlot *aps = a64_t2_find_pin(cu, abase_is_arg, aloc);
                                if (aps) {
                                    if (aps->kind == A64_PIN_I32) {
                                        a64_uxtw(c, A64_X0, aps->reg);
                                        a64_movz(c, 0, A64_X1, 0, 0);
                                    } else if (aps->kind == A64_PIN_F64) {
                                        a64_fmov_xd(c, A64_X0, aps->reg);
                                        a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                                    } else {
                                        a64_mov_rr(c, 1, A64_X0, aps->reg);
                                        a64_mov_ri64(c, A64_X1, JS_TAG_OBJECT);
                                    }
                                } else {
                                    int abreg = abase_is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                                    a64_ldp_jsval(c, A64_X0, A64_X1, abreg, (int32_t)(aloc * 16u));
                                    a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                                    a64_b_cond_lbl(c, A64_CC_EQ, push_miss);
                                }
                            } else {
                                a64_mov_ri32(c, A64_X0, aimm);
                                a64_mov_ri64(c, A64_X1, atag);
                            }
                            a64_call_stub_ptr(c, jrt, push_st);
                            a64_cbnz_lbl(c, 0, A64_X2, push_miss);
                            if (!fuse_drop) {
                                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                            }
                            a64_b_lbl(c, cu->pc_labels[join_pc]);
                            tb_bind_label(c, push_miss);
                        }
                    }
                }
            }
        }
    }
    JSPropertyICSite *site = (ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED)
                                 ? tc_compile_ic_site(ctx, b, bc + pos)
                                 : NULL;
    /* LICM-3 Fast Path: Receiver is A64_VS_PIN_OBJ with preheader-verified hoist_shape! */
    if (!is_f2 && cu->vs_depth >= 1u && cu->vs[cu->vs_depth - 1u].kind == A64_VS_PIN_OBJ && site &&
        !site->megamorphic && site->count == 1 && site->primary.kind == JS_IC_OWN &&
        site->primary.shape != NULL) {
        A64T2VSlot recv = cu->vs[cu->vs_depth - 1u];
        const A64T2PinSlot *ps = a64_t2_find_pin(cu, recv.is_arg, recv.idx);
        if (ps && ps->hoist_shape == site->primary.shape) {
            /* Flush any deeper VStack items so result sits cleanly on [X21] (or unbox directly if next op is I32/F64!) */
            cu->vs_depth--;
            a64_t2_flush_vs(cu, pos);
            int32_t pdisp = (int32_t)(site->primary.slot * 16u);
            a64_ldr64(c, A64_X9, ps->reg, (int64_t)offsetof(JSObject, prop));
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, pdisp);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
    }
    /* Zero-refcount Borrowed Receiver Baked Monomorphic JS_IC_OWN Fast Path! */
    if (!is_f2 && cu->vs_depth >= 1u &&
        (cu->vs[cu->vs_depth - 1u].kind == A64_VS_BORROW ||
         cu->vs[cu->vs_depth - 1u].kind == A64_VS_PIN_OBJ) &&
        site && !site->megamorphic && site->count == 1 && site->primary.kind == JS_IC_OWN &&
        site->primary.shape != NULL) {
        A64T2VSlot recv = cu->vs[cu->vs_depth - 1u];
        cu->vs_depth--;
        a64_t2_flush_vs(cu, pos);
        int32_t cont_lbl = tb_new_label(c);
        int32_t miss_obj_lbl = tb_new_label(c);
        int32_t miss_nonobj_lbl = (recv.kind == A64_VS_PIN_OBJ) ? -1 : tb_new_label(c);
        int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                           (void *)(uintptr_t)tjit_slow_get_field, atom, 0u, NULL);
        uint8_t *b_pget =
            (ctx->rt->property_ic_mode == 1) ? tjit_a64_ensure_poly_get_stub(jrt) : NULL;
        int32_t poly_lbl = slow_lbl;
        if (b_pget) {
            poly_lbl = a64_t2_add_cold(cu, A64_T2_COLD_POLY_GET, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)b_pget, atom, 0u, NULL);
            if (poly_lbl >= 0)
                cu->stubs[cu->stub_cnt - 1u].branch_lbl = slow_lbl;
            else
                poly_lbl = slow_lbl;
        }
        if (recv.kind == A64_VS_PIN_OBJ) {
            a64_mov_rr(c, 1, A64_X8, recv.reg);
        } else {
            int breg = recv.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
            a64_ldp_jsval(c, A64_X8, A64_X1, breg, (int32_t)(recv.idx * 16u));
            a64_cmn_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, miss_nonobj_lbl);
        }
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)site->primary.shape);
        a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)site);
        a64_cmp_rr(c, 1, A64_X10, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, miss_obj_lbl);
        /* Verify anchor site still holds shape (ABA-safe without pinning shape!) */
        a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.shape));
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, miss_obj_lbl);

        a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X14, (int32_t)(site->primary.slot * 16u));
        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X9);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        a64_b_lbl(c, cont_lbl);

        tb_bind_label(c, miss_obj_lbl);
        a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X9, A64_X9, 1);
        a64_str32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_mov_ri64(c, A64_X9, (uint64_t)(int64_t)JS_TAG_OBJECT);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        a64_b_lbl(c, poly_lbl);

        if (miss_nonobj_lbl >= 0) {
            tb_bind_label(c, miss_nonobj_lbl);
            uint8_t skt =
                (recv.sid < 16u) ? cu->sound_kt[(size_t)pos * 16u + recv.sid] : A64_KT_BOT;
            a64_t2_emit_materialize_vslot(c, &recv, skt);
            a64_b_lbl(c, slow_lbl);
        }
        tb_bind_label(c, cont_lbl);
        break;
    }
#endif
    a64_t2_flush_vs(cu, pos);
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl =
        a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                        (void *)(uintptr_t)tjit_slow_get_field, atom, (uint32_t)is_f2, NULL);
#ifdef QJS_PROPERTY_IC
    uint8_t *pget_stub =
        (ctx->rt->property_ic_mode == 1) ? tjit_a64_ensure_poly_get_stub(jrt) : NULL;
    if (ctx->rt->property_ic_mode == 1) {
        int32_t poly_lbl = slow_lbl;
        if (pget_stub) {
            poly_lbl = a64_t2_add_cold(cu, A64_T2_COLD_POLY_GET, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)pget_stub, atom, (uint32_t)is_f2, NULL);
            if (poly_lbl >= 0)
                cu->stubs[cu->stub_cnt - 1u].branch_lbl = slow_lbl;
            else
                poly_lbl = slow_lbl;
        }
        TJitStrProtoInfo t2_sp;
        memset(&t2_sp, 0, sizeof(t2_sp));
        int t2_str_len = (!is_f2 && atom == JS_ATOM_length);
        if (!t2_str_len &&
            (is_f2 || !(site && ((uintptr_t)site & 3u) == 0u && (uintptr_t)site > 8u &&
                        site->count >= 1 && !site->megamorphic)))
            tc_classify_str_proto(ctx, atom, &t2_sp);
        int32_t t2_try_str = (t2_str_len || t2_sp.mode) ? tb_new_label(c) : slow_lbl;
        a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -16);
        a64_cmn_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, t2_try_str);
        if (!is_f2) {
            a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        }
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        if (b->property_ic == JS_IC_DISABLED) {
            if (pget_stub) {
                a64_movz(c, 1, A64_X11, 0, 0);
                a64_mov_ri32(c, A64_X3, (int32_t)atom);
                a64_mov_ri32(c, A64_X4, is_f2);
                a64_call_stub_ptr(c, jrt, pget_stub);
                a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
            } else {
                a64_b_lbl(c, slow_lbl);
            }
        } else if (site && ((uintptr_t)site & 3u) == 0u && (uintptr_t)site > 8u) {
            a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)site);
            int a64_hmega_hint = site->megamorphic ? tjit_ic_has_homo_mega(site, JS_IC_OWN) : 0;
            int a64_raw_nsec = (!site->megamorphic && site->count >= 2 && site->secondary != NULL)
                                   ? (int)(site->count - 1)
                                   : 0;
            int a64_same_own4 = (a64_raw_nsec >= 4 && a64_raw_nsec <= 15 &&
                                 site->primary.kind == JS_IC_OWN && site->primary.slot < 254u);
            for (int sk4 = 0; a64_same_own4 && sk4 < a64_raw_nsec; sk4++) {
                if (site->secondary[sk4].kind != JS_IC_OWN ||
                    site->secondary[sk4].slot != site->primary.slot)
                    a64_same_own4 = 0;
            }
            if (a64_hmega_hint > 0 || a64_same_own4) {
                uint32_t hslot =
                    (a64_hmega_hint > 0) ? (uint32_t)(a64_hmega_hint - 1) : site->primary.slot;
                const TJitBitfieldLayout *_bfh = tjit_bf_layout();
                a64_ldrb(c, A64_X12, A64_X8, (int64_t)_bfh->obj_exotic_off);
                a64_mov_ri32(c, A64_X13, (int32_t)_bfh->obj_exotic_mask);
                a64_tst_rr(c, 0, A64_X12, A64_X13);
                a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                a64_ldr32(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, prop_count));
                a64_cmp_ri(c, 0, A64_X12, (int32_t)hslot);
                a64_b_cond_lbl(c, A64_CC_LS, poly_lbl);
                a64_ldr32(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
                a64_add_ext64(c, A64_X12, A64_X10, A64_X12, 2);
                a64_add_ri(c, 1, A64_X12, A64_X12,
                           (int64_t)offsetof(JSShape, hash_table) + 4 + (int64_t)(hslot * 8u));
                a64_ldr32(c, A64_X13, A64_X12, 4);
                a64_mov_ri32(c, A64_X14, (int32_t)atom);
                a64_cmp_rr(c, 0, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                a64_ldr32(c, A64_X13, A64_X12, 0);
                a64_lsr_ri(c, 0, A64_X13, A64_X13, 26);
                a64_mov_ri32(c, A64_X14, JS_PROP_TMASK);
                a64_tst_rr(c, 0, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, (int32_t)(hslot * 16u));
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                a64_b_cond_lbl(c, A64_CC_EQ, poly_lbl);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X15);
                if (is_f2) {
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                } else {
                    a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
                    a64_str32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                }
            } else if (!site->megamorphic) {
                int raw_nsec = a64_raw_nsec;
                int inl_nsec = 0;
                int has_unset_way = (site->count >= 1 && site->primary.kind == JS_IC_UNSET) ? 1 : 0;
                int has_proto_way = (site->count >= 1 && site->primary.kind == JS_IC_PROTO) ? 1 : 0;
                if (raw_nsec >= 1 && raw_nsec <= 3 &&
                    (site->primary.kind == JS_IC_OWN || site->primary.kind == JS_IC_UNSET ||
                     site->primary.kind == JS_IC_PROTO)) {
                    int ok_sec = 1;
                    for (int sk = 0; sk < raw_nsec; sk++) {
                        uint32_t wk = site->secondary[sk].kind;
                        if (wk == JS_IC_UNSET)
                            has_unset_way = 1;
                        else if (wk == JS_IC_PROTO && site->secondary[sk].slot <= 4096u)
                            has_proto_way = 1;
                        else if (wk != JS_IC_OWN || site->secondary[sk].slot > 4096u) {
                            ok_sec = 0;
                            break;
                        }
                    }
                    if (ok_sec)
                        inl_nsec = raw_nsec;
                }
                int32_t try_sec_lbl = (inl_nsec > 0) ? tb_new_label(c) : poly_lbl;
                int32_t way_hit_lbl = tb_new_label(c);
                int32_t pic_commit_lbl = tb_new_label(c);
                int32_t way_unset_lbl =
                    (has_unset_way || has_proto_way || (is_f2 && site->count == 0))
                        ? tb_new_label(c)
                        : poly_lbl;

                a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.shape));
                a64_cmp_rr(c, 1, A64_X10, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, try_sec_lbl);
                a64_mov_rr(c, 1, A64_X12, A64_X11);
                a64_b_lbl(c, way_hit_lbl);

                if (inl_nsec > 0) {
                    int32_t sw1_lbl = (inl_nsec >= 2) ? tb_new_label(c) : -1;
                    tb_bind_label(c, try_sec_lbl);
                    a64_ldrb(c, A64_X13, A64_X11, (int64_t)offsetof(JSPropertyICSite, count));
                    a64_cmp_ri(c, 0, A64_X13, 2);
                    a64_b_cond_lbl(c, A64_CC_LO, poly_lbl);
                    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, secondary));
                    a64_cbz_lbl(c, 1, A64_X12, poly_lbl);
                    a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, shape));
                    a64_cmp_rr(c, 1, A64_X10, A64_X14);
                    a64_b_cond_lbl(c, A64_CC_EQ, way_hit_lbl);
                    if (inl_nsec >= 2) {
                        a64_cmp_ri(c, 0, A64_X13, 3);
                        a64_b_cond_lbl(c, A64_CC_LO, poly_lbl);
                        a64_ldr64(
                            c, A64_X14, A64_X12,
                            (int64_t)(sizeof(JSPropertyICWay) + offsetof(JSPropertyICWay, shape)));
                        a64_cmp_rr(c, 1, A64_X10, A64_X14);
                        if (inl_nsec == 2) {
                            a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                            a64_add_ri(c, 1, A64_X12, A64_X12, (int64_t)sizeof(JSPropertyICWay));
                        } else {
                            a64_b_cond_lbl(c, A64_CC_EQ, sw1_lbl);
                            a64_cmp_ri(c, 0, A64_X13, 4);
                            a64_b_cond_lbl(c, A64_CC_LO, poly_lbl);
                            a64_ldr64(c, A64_X14, A64_X12,
                                      (int64_t)(2 * sizeof(JSPropertyICWay) +
                                                offsetof(JSPropertyICWay, shape)));
                            a64_cmp_rr(c, 1, A64_X10, A64_X14);
                            a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                            a64_add_ri(c, 1, A64_X12, A64_X12, (int64_t)sizeof(JSPropertyICWay));
                            tb_bind_label(c, sw1_lbl);
                            a64_add_ri(c, 1, A64_X12, A64_X12, (int64_t)sizeof(JSPropertyICWay));
                        }
                    } else {
                        a64_b_lbl(c, poly_lbl);
                    }
                }

                tb_bind_label(c, way_hit_lbl);
                a64_ldr32(c, A64_X13, A64_X12, (int64_t)offsetof(JSPropertyICWay, kind));
                a64_cmp_ri(c, 0, A64_X13, JS_IC_OWN);
                a64_b_cond_lbl(c, A64_CC_NE, way_unset_lbl);
                a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
                a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(JSObject, prop));
                a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X15);
                a64_b_lbl(c, pic_commit_lbl);

                if (way_unset_lbl != poly_lbl) {
                    const TJitBitfieldLayout *_bf = tjit_bf_layout();
                    int32_t chk_pr = tb_new_label(c), exo_ok_lbl = tb_new_label(c);
                    tb_bind_label(c, way_unset_lbl);
                    a64_ldrb(c, A64_X14, A64_X8, (int64_t)_bf->obj_exotic_off);
                    a64_mov_ri32(c, A64_X15, (int32_t)_bf->obj_exotic_mask);
                    a64_tst_rr(c, 0, A64_X14, A64_X15);
                    if (!__JS_AtomIsTaggedInt((JSAtom)atom)) {
                        a64_b_cond_lbl(c, A64_CC_EQ, exo_ok_lbl);
                        a64_ldrh(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, class_id));
                        a64_cmp_ri(c, 0, A64_X14, JS_CLASS_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                        tb_bind_label(c, exo_ok_lbl);
                    } else {
                        a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                    }
                    a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                    a64_ldr64(c, A64_X14, A64_X14, 0);
                    a64_cbz_lbl(c, 1, A64_X14, poly_lbl);
                    a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(JSPropertyICWay, epoch));
                    a64_cmp_rr(c, 1, A64_X14, A64_X15);
                    a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                    a64_cmp_ri(c, 0, A64_X13, JS_IC_UNSET);
                    a64_b_cond_lbl(c, A64_CC_NE, chk_pr);
                    a64_movz(c, 1, A64_X0, 0, 0);
                    a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
                    a64_b_lbl(c, pic_commit_lbl);
                    tb_bind_label(c, chk_pr);
                    a64_cmp_ri(c, 0, A64_X13, JS_IC_PROTO);
                    a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                    a64_ldr64(c, A64_X15, A64_X12, (int64_t)offsetof(JSPropertyICWay, holder));
                    a64_cbz_lbl(c, 1, A64_X15, poly_lbl);
                    a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(JSObject, prop));
                    a64_ldr32(c, A64_X14, A64_X12, (int64_t)offsetof(JSPropertyICWay, slot));
                    a64_add_ext64(c, A64_X15, A64_X15, A64_X14, 4);
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X15, 0);
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X15);
                }

                tb_bind_label(c, pic_commit_lbl);
                if (is_f2) {
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                } else {
                    a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
                    a64_str32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                }
            } else if (pget_stub) {
                a64_mov_ri32(c, A64_X3, (int32_t)atom);
                a64_mov_ri32(c, A64_X4, is_f2);
                a64_call_stub_ptr(c, jrt, pget_stub);
                a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
            } else {
                a64_b_lbl(c, slow_lbl);
            }
        } else {
            a64_b_lbl(c, slow_lbl);
        }
        if (t2_str_len || t2_sp.mode) {
            a64_b_lbl(c, cont_lbl);
            tb_bind_label(c, t2_try_str);
            a64_add_ri(c, 0, A64_X9, A64_X1, 7);
            a64_cmp_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            if (t2_str_len) {
                a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X9, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
                a64_str32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_ldr32(c, A64_X0, A64_X8, 0);
                a64_lsl_ri(c, 0, A64_X0, A64_X0, 1);
                a64_lsr_ri(c, 0, A64_X0, A64_X0, 1);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
            } else {
                if (!is_f2) {
                    a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_cmp_ri(c, 0, A64_X14, 1);
                    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                }
                a64_mov_ri64(c, A64_X9, (uint64_t)(uintptr_t)t2_sp.sproto);
                a64_ldr64(c, A64_X10, A64_X9, (int64_t)offsetof(JSObject, shape));
                a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)t2_sp.sproto_sh);
                a64_cmp_rr(c, 1, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr32(c, A64_X12, A64_X10, (int64_t)(t2_sp.prs_off + 4u));
                a64_mov_ri32(c, A64_X13, (int32_t)atom);
                a64_cmp_rr(c, 0, A64_X12, A64_X13);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr32(c, A64_X12, A64_X10, (int64_t)t2_sp.prs_off);
                a64_lsr_ri(c, 0, A64_X12, A64_X12, 26);
                a64_mov_ri32(c, A64_X13, JS_PROP_TMASK);
                a64_tst_rr(c, 0, A64_X12, A64_X13);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSObject, prop));
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9,
                              (int32_t)(t2_sp.slot * (int32_t)sizeof(JSProperty) +
                                        (int32_t)offsetof(JSProperty, u.value)));
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X15);
                if (is_f2) {
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                } else {
                    a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
                    a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                }
            }
        }
    } else
#endif
    {
        a64_b_lbl(c, slow_lbl);
    }
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_put_field: {
    uint32_t atom = get_u32(bc + pos + 1);
    if (atom == JS_ATOM_length) {
        a64_t2_flush_vs(cu, pos);
        size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
        uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
        int32_t cont_lbl = tb_new_label(c);
        int32_t pl_chk_sparse = tb_new_label(c);
        int32_t pl_fast_arr = tb_new_label(c);
        int32_t pl_set_prop = tb_new_label(c);
        int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                           (void *)(uintptr_t)tjit_slow_put_field, atom, 0, NULL);
        a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
        a64_cmn_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldp_jsval(c, A64_X0, A64_X2, A64_TJIT_SP, -16);
        a64_cbnz_lbl(c, 0, A64_X2, slow_lbl);
        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
        a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X9, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_ldrh(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X10, JS_CLASS_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X10, slow_lbl);
        /* Check writable length at prop[0]: fast check shape == ctx->array_shape first */
        a64_ldr64(c, A64_X11, A64_TJIT_CTX, (int64_t)offsetof(JSContext, array_shape));
        a64_cmp_rr(c, 1, A64_X10, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, pl_fast_arr);
        /* General array shape: verify prop[0] is writable JS_ATOM_length */
        {
            const int32_t pl_ht_p1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
            a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_ri(c, 0, A64_X11, 1);
            a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
            a64_ldr32(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_ri(c, 1, A64_X12, A64_X12, pl_ht_p1);
            a64_add_ext64(c, A64_X13, A64_X10, A64_X12, 2);
            a64_ldr32(c, A64_X12, A64_X13, 4);
            a64_mov_ri32(c, A64_X14, JS_ATOM_length);
            a64_cmp_rr(c, 0, A64_X12, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_ldr32(c, A64_X12, A64_X13, 0);
            a64_lsr_ri(c, 0, A64_X12, A64_X12, 26);
            a64_mov_ri32(c, A64_X14, JS_PROP_TMASK | JS_PROP_WRITABLE | JS_PROP_LENGTH);
            a64_and_rr(c, 0, A64_X12, A64_X12, A64_X14);
            a64_cmp_ri(c, 0, A64_X12, JS_PROP_WRITABLE | JS_PROP_LENGTH);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        }
        tb_bind_label(c, pl_fast_arr);
        a64_ldrb(c, A64_X11, A64_X8, (int64_t)fa_o);
        a64_mov_ri32(c, A64_X12, fa_m);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_EQ, pl_chk_sparse);
        a64_ldr32(c, A64_X11, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
        a64_cmp_rr(c, 0, A64_X0, A64_X11);
        a64_b_cond_lbl(c, A64_CC_HS, pl_set_prop);
        /* Fast 1-element shrink (e.g. arr.length = i or arr.length--) for non-ref element */
        a64_add_ri(c, 0, A64_X12, A64_X0, 1);
        a64_cmp_rr(c, 0, A64_X12, A64_X11);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_uxtw(c, A64_X12, A64_X0);
        a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
        a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 4);
        a64_ldr32(c, A64_X14, A64_X13, 8);
        a64_cmn_ri(c, 0, A64_X14, 9);
        a64_b_cond_lbl(c, A64_CC_HS, slow_lbl);
        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_X13, 0);
        a64_str32(c, A64_X0, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
        a64_b_lbl(c, pl_set_prop);

        tb_bind_label(c, pl_chk_sparse);
        a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, prop_count));
        a64_ldr32(c, A64_X12, A64_X10, (int64_t)offsetof(JSShape, deleted_prop_count));
        a64_add_ri(c, 0, A64_X12, A64_X12, 1);
        a64_cmp_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);

        tb_bind_label(c, pl_set_prop);
        a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_mov_rr(c, 0, A64_X0, A64_X0);
        a64_stp_jsval(c, A64_X0, A64_XZR, A64_X13, 0);
        a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
        a64_str32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
        tb_bind_label(c, cont_lbl);
        break;
    }
#ifdef QJS_PROPERTY_IC
    JSPropertyICSite *site = (ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED)
                                 ? tc_compile_ic_site(ctx, b, bc + pos)
                                 : NULL;
    /* LICM-3 Fast Path: Receiver is A64_VS_PIN_OBJ with preheader-verified hoist_shape + unboxed val! */
    if (cu->vs_depth >= 2u && cu->vs[cu->vs_depth - 2u].kind == A64_VS_PIN_OBJ &&
        (a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u]) ||
         a64_t2_vs_is_f64(&cu->vs[cu->vs_depth - 1u]) ||
         cu->vs[cu->vs_depth - 1u].kind == A64_VS_TMP_BOOL) &&
        site && !site->megamorphic && site->count == 1 && site->primary.kind == JS_IC_REPLACE &&
        site->primary.shape != NULL) {
        A64T2VSlot recv = cu->vs[cu->vs_depth - 2u];
        const A64T2PinSlot *ps = a64_t2_find_pin(cu, recv.is_arg, recv.idx);
        if (ps && ps->hoist_shape == site->primary.shape && ps->hoist_chk_proto) {
            while (cu->vs_depth > 2u)
                a64_t2_flush_vs_bottom(cu, pos);
            A64T2VSlot val = cu->vs[1];
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int32_t old_ok = tb_new_label(c);
            int32_t pdisp = (int32_t)(site->primary.slot * 16u);
            a64_ldr64(c, A64_X9, ps->reg, (int64_t)offsetof(JSObject, prop));
            a64_ldp_jsval(c, A64_X10, A64_X11, A64_X9, pdisp);
            a64_cmn_ri(c, 0, A64_X11, 9);
            a64_b_cond_lbl(c, A64_CC_LO, old_ok);
            a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 2);
            a64_b_cond_lbl(c, A64_CC_LE, deopt_lbl);
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, old_ok);
            if (a64_t2_vs_is_i32(&val)) {
                int vr = a64_t2_load_vs_i32_reg(c, &val, A64_X8);
                a64_mov_rr(c, 0, A64_X8, vr);
                a64_stp_jsval(c, A64_X8, A64_XZR, A64_X9, pdisp);
            } else if (val.kind == A64_VS_TMP_BOOL) {
                a64_mov_rr(c, 0, A64_X8, val.reg);
                a64_mov_ri64(c, A64_X13, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X8, A64_X13, A64_X9, pdisp);
            } else {
                int vd = a64_t2_load_vs_f64_reg(c, &val, A64_D0, A64_X8);
                a64_fmov_xd(c, A64_X8, vd);
                a64_mov_ri64(c, A64_X13, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X8, A64_X13, A64_X9, pdisp);
            }
            a64_t2_release_vslot_reg(cu, &val);
            cu->vs_depth -= 2u;
            break;
        }
    }
#endif
    a64_t2_flush_vs(cu, pos);
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_put_field, atom, 0, NULL);
#ifdef QJS_PROPERTY_IC
    uint8_t *pput_stub =
        (ctx->rt->property_ic_mode == 1) ? tjit_a64_ensure_poly_put_stub(jrt) : NULL;
    if (ctx->rt->property_ic_mode == 1) {
        int32_t poly_lbl = slow_lbl;
        if (pput_stub) {
            poly_lbl = a64_t2_add_cold(cu, A64_T2_COLD_POLY_PUT, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)pput_stub, atom, 0, NULL);
            if (poly_lbl >= 0)
                cu->stubs[cu->stub_cnt - 1u].branch_lbl = slow_lbl;
            else
                poly_lbl = slow_lbl;
        }
        a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
        a64_cmn_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X9, 1);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        if (site && ((uintptr_t)site & 3u) == 0u && (uintptr_t)site > 8u) {
            a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)site);
            if (!site->megamorphic) {
                int32_t old_ok = tb_new_label(c), nself = tb_new_label(c);
                a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.shape));
                a64_cmp_rr(c, 1, A64_X10, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                a64_ldr32(c, A64_X13, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.kind));
                a64_cmp_ri(c, 0, A64_X13, JS_IC_REPLACE);
                a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                a64_ldr32(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.slot));
                a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
                a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
                a64_ldp_jsval(c, A64_X10, A64_X11, A64_X14, 0);
                a64_cmn_ri(c, 0, A64_X11, 9);
                a64_b_cond_lbl(c, A64_CC_LO, old_ok);
                a64_ldr32(c, A64_X15, A64_X10, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X15, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_cmp_rr(c, 1, A64_X10, A64_X8);
                a64_b_cond_lbl(c, A64_CC_NE, nself);
                a64_cmp_ri(c, 0, A64_X15, 2);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                tb_bind_label(c, nself);
                a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
                a64_str32(c, A64_X15, A64_X10, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, old_ok);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
                a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
                a64_str32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            } else if (pput_stub) {
                a64_mov_ri32(c, A64_X3, (int32_t)atom);
                a64_call_stub_ptr(c, jrt, pput_stub);
                a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
            } else {
                a64_b_lbl(c, slow_lbl);
            }
        } else {
            a64_b_lbl(c, slow_lbl);
        }
    } else
#endif
    {
        a64_b_lbl(c, slow_lbl);
    }
    tb_bind_label(c, cont_lbl);
    break;
}

/* ---- Array Length & Element Access + LICM-4 Hoisted Dense Fast-Array Path ---- */
case OP_get_length: {
    if (cu->vs_depth >= 1u && cu->vs[cu->vs_depth - 1u].kind == A64_VS_PIN_OBJ) {
        A64T2VSlot recv = cu->vs[cu->vs_depth - 1u];
        const A64T2PinSlot *ps = a64_t2_find_pin(cu, recv.is_arg, recv.idx);
        if (ps && ps->hoist_fast_arr) {
            cu->vs_depth--;
            uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_ldr32(c, dr, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
            break;
        }
    }
    a64_t2_flush_vs(cu, pos);
    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
    int32_t cont_lbl = tb_new_label(c), t2_gl_str = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_get_length, 0, 0, NULL);
    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
    a64_cmn_ri(c, 0, A64_X9, 1);
    a64_b_cond_lbl(c, A64_CC_NE, t2_gl_str);
    a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X10, 1);
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
    int32_t t2_gl_arr_ok = tb_new_label(c);
    int t2_ta_len_armed = (jrt && tjit_ta_proto_intact(cu->ctx, jrt));
    int32_t t2_gl_try_ta = t2_ta_len_armed ? tb_new_label(c) : slow_lbl;
    a64_ldrh(c, A64_X11, A64_X8, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_EQ, t2_gl_arr_ok);
    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARGUMENTS);
    a64_b_cond_lbl(c, A64_CC_NE, t2_gl_try_ta);
    {
        const int32_t gl_ht_p1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
        a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X13, slow_lbl);
        a64_ldr32(c, A64_X11, A64_X13, (int64_t)offsetof(JSShape, prop_count));
        a64_cmp_ri(c, 0, A64_X11, 1);
        a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
        a64_ldr32(c, A64_X11, A64_X13, (int64_t)offsetof(JSShape, prop_hash_mask));
        a64_add_ri(c, 1, A64_X11, A64_X11, gl_ht_p1);
        a64_add_ext64(c, A64_X13, A64_X13, A64_X11, 2);
        a64_ldr32(c, A64_X11, A64_X13, 4);
        a64_mov_ri32(c, A64_X12, JS_ATOM_length);
        a64_cmp_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldr32(c, A64_X11, A64_X13, 0);
        a64_lsr_ri(c, 0, A64_X11, A64_X11, 26);
        a64_mov_ri32(c, A64_X12, JS_PROP_TMASK);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    }
    tb_bind_label(c, t2_gl_arr_ok);
    a64_ldrb(c, A64_X11, A64_X8, (int64_t)fa_o);
    a64_mov_ri32(c, A64_X12, fa_m);
    a64_tst_rr(c, 0, A64_X11, A64_X12);
    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
    a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, prop));
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X13, 0);
    a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
    a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
    a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_mov_rr(c, 0, A64_X0, A64_X0);
    a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
    a64_b_lbl(c, cont_lbl);

    if (t2_ta_len_armed) {
        tb_bind_label(c, t2_gl_try_ta);
        a64_sub_ri(c, 0, A64_X12, A64_X11, JS_CLASS_UINT8C_ARRAY);
        a64_cmp_ri(c, 0, A64_X12, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
        a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
        a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_cbz_lbl(c, 1, A64_X13, slow_lbl);
        a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, prop_count));
        a64_cbnz_lbl(c, 0, A64_X12, slow_lbl);
        a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)&cu->ctx->rt->property_ic_epoch);
        a64_ldr64(c, A64_X14, A64_X14, 0);
        a64_mov_ri64(c, A64_X15, cu->jrt->ta_proto_epoch);
        a64_cmp_rr(c, 1, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldr64(c, A64_X14, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X11, 4);
        a64_ldr64(c, A64_X14, A64_X14, 0);
        a64_cbz_lbl(c, 1, A64_X14, slow_lbl);
        a64_ldr64(c, A64_X15, A64_X13, (int64_t)offsetof(JSShape, proto));
        a64_cmp_rr(c, 1, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
        a64_cbz_lbl(c, 1, A64_X14, slow_lbl);
        a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSTypedArray, track_rab));
        a64_cbnz_lbl(c, 0, A64_X15, slow_lbl);
        a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSTypedArray, buffer));
        a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, u.array_buffer));
        a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSArrayBuffer, detached));
        a64_cbnz_lbl(c, 0, A64_X15, slow_lbl);
        a64_ldr32(c, A64_X15, A64_X14, (int64_t)offsetof(JSArrayBuffer, max_byte_length));
        a64_cmp_ri(c, 0, A64_X15, 0);
        a64_b_cond_lbl(c, A64_CC_GE, slow_lbl);
        a64_ldr32(c, A64_X0, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
        a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
        a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
        a64_b_lbl(c, cont_lbl);
    }

    tb_bind_label(c, t2_gl_str);
    a64_add_ri(c, 0, A64_X10, A64_X9, 7); /* JS_TAG_STRING(-7) / JS_TAG_STRING_ROPE(-6) */
    a64_cmp_ri(c, 0, A64_X10, 1);
    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
    a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X10, 1);
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
    a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
    a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_ldr32(c, A64_X0, A64_X8, 0);
    a64_ubfm(c, 0, A64_X0, A64_X0, 0, 30);
    a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_get_array_el: {
    if (cu->vs_depth >= 2u &&
        (cu->vs[cu->vs_depth - 2u].kind == A64_VS_BORROW ||
         cu->vs[cu->vs_depth - 2u].kind == A64_VS_BORROW_THIS ||
         cu->vs[cu->vs_depth - 2u].kind == A64_VS_PIN_OBJ) &&
        a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[cu->vs_depth - 1u]) && cu->cur_lp1 > 0 &&
        cu->loops[cu->cur_lp1 - 1u].pure_i32_arr) {
        if (cu->vs_depth > 2u && (cu->used_gpr_mask & 0x3Fu) == 0x3Fu)
            a64_t2_flush_vs_bottom(cu, pos);
        if ((cu->used_gpr_mask & 0x3Fu) != 0x3Fu) {
            A64T2VSlot recv = cu->vs[cu->vs_depth - 2u];
            A64T2VSlot idxv = cu->vs[cu->vs_depth - 1u];
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int ir = a64_t2_load_vs_i32_spec(cu, pos, c, &idxv, A64_X8, A64_X9, deopt_lbl);
            if (ir != A64_X8)
                a64_mov_rr(c, 0, A64_X8, ir);
            a64_cmp_ri(c, 0, A64_X8, 0);
            a64_b_cond_lbl(c, A64_CC_LT, deopt_lbl);
            if (recv.kind == A64_VS_PIN_OBJ) {
                a64_mov_rr(c, 1, A64_X0, recv.reg);
            } else if (recv.kind == A64_VS_BORROW_THIS) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
            } else {
                int breg = recv.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                a64_ldp_jsval(c, A64_X0, A64_X1, breg, (int32_t)(recv.idx * 16u));
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
            }
            const TJitBitfieldLayout *bf = tjit_bf_layout();
            int32_t try_dict = tb_new_label(c), try_obj = tb_new_label(c);
            int32_t got_val = tb_new_label(c);
            a64_ldrh(c, A64_X9, A64_X0, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X9, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, try_obj);
            a64_ldrb(c, A64_X10, A64_X0, (int64_t)bf->obj_fast_arr_off);
            a64_mov_ri32(c, A64_X11, bf->obj_fast_arr_mask);
            a64_tst_rr(c, 0, A64_X10, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, try_dict);
            a64_ldr32(c, A64_X11, A64_X0, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, A64_X8, A64_X11);
            a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
            a64_uxtw(c, A64_X9, A64_X8);
            a64_ldr64(c, A64_X14, A64_X0, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X14, A64_X14, A64_X9, 4);
            a64_b_lbl(c, got_val);

            tb_bind_label(c, try_obj);
            a64_cmp_ri(c, 0, A64_X9, JS_CLASS_OBJECT);
            a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
            a64_ldrb(c, A64_X10, A64_X0, (int64_t)bf->obj_exotic_off);
            a64_mov_ri32(c, A64_X11, bf->obj_exotic_mask);
            a64_tst_rr(c, 0, A64_X10, A64_X11);
            a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);

            tb_bind_label(c, try_dict);
            a64_t2_emit_dict_int_probe(c, 0, deopt_lbl);

            tb_bind_label(c, got_val);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
            a64_cbnz_lbl(c, 0, A64_X1, deopt_lbl);
            a64_t2_release_vslot_reg(cu, &idxv);
            cu->vs_depth -= 2u;
            uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, dr, A64_X0);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
            break;
        }
    }
    if (cu->vs_depth >= 2u && cu->vs[cu->vs_depth - 2u].kind == A64_VS_PIN_OBJ &&
        a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[cu->vs_depth - 1u])) {
        A64T2VSlot recv = cu->vs[cu->vs_depth - 2u];
        const A64T2PinSlot *ps = a64_t2_find_pin(cu, recv.is_arg, recv.idx);
        if (ps && ps->hoist_fast_arr >= 1u && cu->cur_lp1 > 0 &&
            cu->loops[cu->cur_lp1 - 1u].pure_f64_arr) {
            if (cu->vs_depth > 2u && (cu->used_fpr_mask & 0x3Fu) == 0x3Fu)
                a64_t2_flush_vs_bottom(cu, pos);
            if ((cu->used_fpr_mask & 0x3Fu) != 0x3Fu) {
                A64T2VSlot idxv = cu->vs[cu->vs_depth - 1u];
                int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
                int ir = a64_t2_load_vs_i32_spec(cu, pos, c, &idxv, A64_X8, A64_X14, deopt_lbl);
                a64_ldr32(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
                a64_cmp_rr(c, 0, ir, A64_X11);
                a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
                a64_uxtw(c, A64_X9, ir);
                if (ps->hoist_fast_arr == 1u) {
                    int32_t is_f = tb_new_label(c), num_ok = tb_new_label(c);
                    a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.values));
                    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
                    a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
                    a64_b_cond_lbl(c, A64_CC_EQ, is_f);
                    a64_cbnz_lbl(c, 0, A64_X1, deopt_lbl);
                    a64_scvtf_dx32(c, A64_D0, A64_X0);
                    a64_b_lbl(c, num_ok);
                    tb_bind_label(c, is_f);
                    a64_fmov_dx(c, A64_D0, A64_X0);
                    tb_bind_label(c, num_ok);
                } else {
                    int32_t ge_ta = tb_new_label(c), ge_f64_p = tb_new_label(c);
                    int32_t ge_i32 = tb_new_label(c), ge_u8 = tb_new_label(c);
                    int32_t is_f = tb_new_label(c), ge_done = tb_new_label(c);
                    a64_ldrh(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, class_id));
                    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_NE, ge_ta);
                    a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.values));
                    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
                    a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
                    a64_b_cond_lbl(c, A64_CC_EQ, is_f);
                    a64_cbnz_lbl(c, 0, A64_X1, deopt_lbl);
                    a64_scvtf_dx32(c, A64_D0, A64_X0);
                    a64_b_lbl(c, ge_done);
                    tb_bind_label(c, is_f);
                    a64_fmov_dx(c, A64_D0, A64_X0);
                    a64_b_lbl(c, ge_done);

                    tb_bind_label(c, ge_ta);
                    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_FLOAT32_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_NE, ge_f64_p);
                    a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.ptr));
                    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                    a64_fldr32(c, A64_D0, A64_X10, 0);
                    a64_fcvt_ds(c, A64_D0, A64_D0);
                    a64_b_lbl(c, ge_done);

                    tb_bind_label(c, ge_f64_p);
                    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_FLOAT64_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_NE, ge_i32);
                    a64_ldr64(c, A64_X10, ps->reg,
                              (int64_t)offsetof(JSObject, u.array.u.double_ptr));
                    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
                    a64_ldr64(c, A64_X0, A64_X10, 0);
                    a64_fmov_dx(c, A64_D0, A64_X0);
                    a64_b_lbl(c, ge_done);

                    tb_bind_label(c, ge_i32);
                    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT32_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_NE, ge_u8);
                    a64_ldr64(c, A64_X10, ps->reg,
                              (int64_t)offsetof(JSObject, u.array.u.int32_ptr));
                    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                    a64_ldr32(c, A64_X0, A64_X10, 0);
                    a64_scvtf_dx32(c, A64_D0, A64_X0);
                    a64_b_lbl(c, ge_done);

                    tb_bind_label(c, ge_u8);
                    {
                        int32_t u8_ok = tb_new_label(c), ge_u32 = tb_new_label(c);
                        int32_t ge_i8 = tb_new_label(c), ge_u16 = tb_new_label(c);
                        int32_t ge_i16 = tb_new_label(c);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT8_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_EQ, u8_ok);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT8C_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, ge_u32);
                        tb_bind_label(c, u8_ok);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                        a64_ldrb(c, A64_X0, A64_X10, 0);
                        a64_scvtf_dx32(c, A64_D0, A64_X0);
                        a64_b_lbl(c, ge_done);
                        tb_bind_label(c, ge_u32);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT32_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, ge_i8);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint32_ptr));
                        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                        a64_ldr32(c, A64_X0, A64_X10, 0);
                        a64_scvtf_dx64(c, A64_D0, A64_X0);
                        a64_b_lbl(c, ge_done);
                        tb_bind_label(c, ge_i8);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT8_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, ge_u16);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.int8_ptr));
                        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                        a64_ldrb(c, A64_X0, A64_X10, 0);
                        a64_sxtb(c, 0, A64_X0, A64_X0);
                        a64_scvtf_dx32(c, A64_D0, A64_X0);
                        a64_b_lbl(c, ge_done);
                        tb_bind_label(c, ge_u16);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT16_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, ge_i16);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
                        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                        a64_ldrh(c, A64_X0, A64_X10, 0);
                        a64_scvtf_dx32(c, A64_D0, A64_X0);
                        a64_b_lbl(c, ge_done);
                        tb_bind_label(c, ge_i16);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.int16_ptr));
                        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                        a64_ldrh(c, A64_X0, A64_X10, 0);
                        a64_sbfm(c, 0, A64_X0, A64_X0, 0, 15);
                        a64_scvtf_dx32(c, A64_D0, A64_X0);
                    }

                    tb_bind_label(c, ge_done);
                }
                a64_t2_release_vslot_reg(cu, &idxv);
                cu->vs_depth -= 2u;
                uint8_t dd = a64_t2_alloc_tmp_fpr(cu, pos);
                a64_fmov_dd(c, dd, A64_D0);
                a64_t2_push_tmp(cu, pos, A64_VS_TMP_F64, dd);
                break;
            }
        }
        if (ps && ps->hoist_fast_arr == 1u) {
            while (cu->vs_depth > 2u)
                a64_t2_flush_vs_bottom(cu, pos);
            A64T2VSlot idxv = cu->vs[1];
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int ir = a64_t2_load_vs_i32_reg(c, &idxv, A64_X8);
            a64_ldr32(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, ir, A64_X11);
            a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
            a64_uxtw(c, A64_X9, ir);
            a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
            /* If immediately consumed by OP_add_loc on a pinned I32/F64 slot, fuse in-place without boxing! */
            if (next_pos < bc_len && bc[next_pos] == OP_add_loc && cu->pc_labels[next_pos] < 0 &&
                !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u)))) {
                uint32_t aidx = bc[next_pos + 1];
                const A64T2PinSlot *aps = a64_t2_find_pin(cu, 0, aidx);
                if (aps && aps->kind == A64_PIN_I32) {
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
                    a64_cbnz_lbl(c, 0, A64_X1, deopt_lbl);
                    a64_adds_rr32(c, A64_X12, aps->reg, A64_X0);
                    a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
                    a64_t2_release_vslot_reg(cu, &idxv);
                    cu->vs_depth -= 2u;
                    if (cu->vs_depth > 0)
                        a64_t2_detach_slot(cu, pos, 0, aidx);
                    a64_mov_rr(c, 0, aps->reg, A64_X12);
                    if (aps->write_through)
                        a64_stp_jsval(c, aps->reg, A64_XZR, A64_TJIT_LOC, (int32_t)(aidx * 16u));
                    pos = next_pos + 2u;
                    continue;
                }
                if (aps && aps->kind == A64_PIN_F64) {
                    int32_t is_f = tb_new_label(c), do_f = tb_new_label(c);
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
                    a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
                    a64_b_cond_lbl(c, A64_CC_EQ, is_f);
                    a64_cbnz_lbl(c, 0, A64_X1, deopt_lbl);
                    a64_scvtf_dx32(c, A64_D0, A64_X0);
                    a64_b_lbl(c, do_f);
                    tb_bind_label(c, is_f);
                    a64_fmov_dx(c, A64_D0, A64_X0);
                    tb_bind_label(c, do_f);
                    a64_fadd_d(c, A64_D0, aps->reg, A64_D0);
                    a64_t2_release_vslot_reg(cu, &idxv);
                    cu->vs_depth -= 2u;
                    if (cu->vs_depth > 0)
                        a64_t2_detach_slot(cu, pos, 0, aidx);
                    a64_fmov_dd(c, aps->reg, A64_D0);
                    if (aps->write_through) {
                        a64_fmov_xd(c, A64_X8, aps->reg);
                        a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
                        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_LOC, (int32_t)(aidx * 16u));
                    }
                    pos = next_pos + 2u;
                    continue;
                }
            }
            a64_t2_release_vslot_reg(cu, &idxv);
            cu->vs_depth = 0;
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X12);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        if (ps && ps->hoist_fast_arr >= 2u) {
            /* LICM-4 Hoisted Array OR TypedArray (Uint8/Uint8C/Int32/Float64) Fast Path! */
            while (cu->vs_depth > 2u)
                a64_t2_flush_vs_bottom(cu, pos);
            A64T2VSlot idxv = cu->vs[1];
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int32_t ge_ta = tb_new_label(c), ge_i32 = tb_new_label(c);
            int32_t ge_u8 = tb_new_label(c), ge_done = tb_new_label(c);
            int ir = a64_t2_load_vs_i32_reg(c, &idxv, A64_X8);
            a64_ldr32(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, ir, A64_X11);
            a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
            a64_uxtw(c, A64_X9, ir);
            a64_t2_release_vslot_reg(cu, &idxv);
            cu->vs_depth = 0;

            a64_ldrh(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, ge_ta);
            a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X12);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_b_lbl(c, ge_done);

            tb_bind_label(c, ge_ta);
            if (1) {
                int32_t ge_f64_p = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_FLOAT32_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_f64_p);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                a64_fldr32(c, A64_D0, A64_X10, 0);
                a64_fcvt_ds(c, A64_D0, A64_D0);
                a64_fmov_xd(c, A64_X0, A64_D0);
                a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, ge_done);
                tb_bind_label(c, ge_f64_p);
            }
            a64_cmp_ri(c, 0, A64_X11, JS_CLASS_FLOAT64_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, ge_i32);
            a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
            a64_ldr64(c, A64_X0, A64_X10, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_b_lbl(c, ge_done);

            tb_bind_label(c, ge_i32);
            a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT32_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, ge_u8);
            a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.int32_ptr));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
            a64_ldr32(c, A64_X0, A64_X10, 0);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_b_lbl(c, ge_done);

            tb_bind_label(c, ge_u8);
            {
                int32_t u8_ok = tb_new_label(c), ge_u32 = tb_new_label(c);
                int32_t u32_f64 = tb_new_label(c), ge_i8 = tb_new_label(c);
                int32_t ge_u16 = tb_new_label(c), ge_i16 = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, u8_ok);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT8C_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_u32);
                tb_bind_label(c, u8_ok);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_ldrb(c, A64_X0, A64_X10, 0);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, ge_done);
                tb_bind_label(c, ge_u32);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT32_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_i8);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.uint32_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                a64_ldr32(c, A64_X0, A64_X10, 0);
                a64_cmp_ri(c, 0, A64_X0, 0);
                a64_b_cond_lbl(c, A64_CC_LT, u32_f64);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, ge_done);
                tb_bind_label(c, u32_f64);
                a64_scvtf_dx64(c, A64_D0, A64_X0);
                a64_fmov_xd(c, A64_X0, A64_D0);
                a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, ge_done);
                tb_bind_label(c, ge_i8);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_u16);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.int8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_ldrb(c, A64_X0, A64_X10, 0);
                a64_sxtb(c, 0, A64_X0, A64_X0);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, ge_done);
                tb_bind_label(c, ge_u16);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_i16);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                a64_ldrh(c, A64_X0, A64_X10, 0);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, ge_done);
                tb_bind_label(c, ge_i16);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.int16_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                a64_ldrh(c, A64_X0, A64_X10, 0);
                a64_sbfm(c, 0, A64_X0, A64_X0, 0, 15);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            }

            tb_bind_label(c, ge_done);
            break;
        }
    }
    if (cu->vs_depth >= 2u && cu->vs[cu->vs_depth - 2u].kind == A64_VS_BORROW &&
        a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[cu->vs_depth - 1u]) && cu->cur_lp1 > 0 &&
        cu->loops[cu->cur_lp1 - 1u].pure_f64_arr) {
        if (cu->vs_depth > 2u && (cu->used_fpr_mask & 0x3Fu) == 0x3Fu)
            a64_t2_flush_vs_bottom(cu, pos);
        if ((cu->used_fpr_mask & 0x3Fu) != 0x3Fu) {
            A64T2VSlot recv = cu->vs[cu->vs_depth - 2u];
            A64T2VSlot idxv = cu->vs[cu->vs_depth - 1u];
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int ir = a64_t2_load_vs_i32_spec(cu, pos, c, &idxv, A64_X8, A64_X14, deopt_lbl);
            int breg = recv.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
            a64_ldp_jsval(c, A64_X12, A64_X13, breg, (int32_t)(recv.idx * 16u));
            a64_cmn_ri(c, 0, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
            a64_ldr32(c, A64_X11, A64_X12, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, ir, A64_X11);
            a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
            a64_uxtw(c, A64_X9, ir);
            const TJitBitfieldLayout *bf = tjit_bf_layout();
            int32_t try_f64_ta = tb_new_label(c), is_f = tb_new_label(c);
            int32_t num_ok = tb_new_label(c);
            a64_ldrh(c, A64_X11, A64_X12, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, try_f64_ta);
            a64_ldrb(c, A64_X10, A64_X12, (int64_t)bf->obj_fast_arr_off);
            a64_mov_ri32(c, A64_X11, bf->obj_fast_arr_mask);
            a64_tst_rr(c, 0, A64_X10, A64_X11);
            a64_b_cond_lbl(c, A64_CC_EQ, deopt_lbl);
            a64_ldr64(c, A64_X10, A64_X12, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, is_f);
            a64_cbnz_lbl(c, 0, A64_X1, deopt_lbl);
            a64_scvtf_dx32(c, A64_D0, A64_X0);
            a64_b_lbl(c, num_ok);
            tb_bind_label(c, is_f);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_b_lbl(c, num_ok);
            tb_bind_label(c, try_f64_ta);
            a64_cmp_ri(c, 0, A64_X11, JS_CLASS_FLOAT64_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSObject, u.typed_array));
            a64_cbz_lbl(c, 1, A64_X14, deopt_lbl);
            a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSTypedArray, track_rab));
            a64_cbnz_lbl(c, 0, A64_X15, deopt_lbl);
            a64_ldr64(c, A64_X10, A64_X12, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
            a64_ldr64(c, A64_X0, A64_X10, 0);
            a64_fmov_dx(c, A64_D0, A64_X0);
            tb_bind_label(c, num_ok);
            a64_t2_release_vslot_reg(cu, &idxv);
            cu->vs_depth -= 2u;
            uint8_t dd = a64_t2_alloc_tmp_fpr(cu, pos);
            a64_fmov_dd(c, dd, A64_D0);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_F64, dd);
            break;
        }
    }
    a64_t2_flush_vs(cu, pos);
    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
    int32_t cont_lbl = tb_new_label(c);
    int32_t ge_ta_lbl = tb_new_label(c), ge_i32_lbl = tb_new_label(c);
    int32_t ge_u8_lbl = tb_new_label(c), ge_commit_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_get_array_el, 0, 0, NULL);
    a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -32);
    a64_ldp_jsval(c, A64_X9, A64_X11, A64_TJIT_SP, -16);
    a64_cmn_ri(c, 0, A64_X10, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_cbnz_lbl(c, 0, A64_X11, slow_lbl);
    a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
    a64_ldr32(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
    a64_cmp_rr(c, 0, A64_X9, A64_X13);
    a64_b_cond_lbl(c, A64_CC_HS, slow_lbl);
    a64_uxtw(c, A64_X9, A64_X9);
    int32_t ge_fast_v2 = tb_new_label(c);
    a64_ldrh(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_EQ, ge_fast_v2);
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_ARGUMENTS);
    a64_b_cond_lbl(c, A64_CC_NE, ge_ta_lbl);
    tb_bind_label(c, ge_fast_v2);
    a64_ldrb(c, A64_X14, A64_X8, (int64_t)fa_o);
    a64_mov_ri32(c, A64_X15, fa_m);
    a64_tst_rr(c, 0, A64_X14, A64_X15);
    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X13);
    a64_b_lbl(c, ge_commit_lbl);

    tb_bind_label(c, ge_ta_lbl);
    a64_sub_ri(c, 0, A64_X14, A64_X13, JS_CLASS_UINT8C_ARRAY);
    a64_cmp_ri(c, 0, A64_X14, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
    a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
    a64_cbz_lbl(c, 1, A64_X14, slow_lbl);
    a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSTypedArray, track_rab));
    a64_cbnz_lbl(c, 0, A64_X15, slow_lbl);
    {
        int32_t ge_f64_s = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_FLOAT32_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, ge_f64_s);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.ptr));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
        a64_fldr32(c, A64_D0, A64_X10, 0);
        a64_fcvt_ds(c, A64_D0, A64_D0);
        a64_fmov_xd(c, A64_X0, A64_D0);
        a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
        a64_b_lbl(c, ge_commit_lbl);
        tb_bind_label(c, ge_f64_s);
    }
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_FLOAT64_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, ge_i32_lbl);
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
    a64_ldr64(c, A64_X0, A64_X10, 0);
    a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
    a64_b_lbl(c, ge_commit_lbl);

    tb_bind_label(c, ge_i32_lbl);
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT32_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, ge_u8_lbl);
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int32_ptr));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
    a64_ldr32(c, A64_X0, A64_X10, 0);
    a64_movz(c, 1, A64_X1, 0, 0);
    a64_b_lbl(c, ge_commit_lbl);

    tb_bind_label(c, ge_u8_lbl);
    {
        int32_t u8_ok = tb_new_label(c), ge_u32_lbl = tb_new_label(c);
        int32_t u32_f64_lbl = tb_new_label(c), ge_i8_lbl = tb_new_label(c);
        int32_t ge_u16_lbl = tb_new_label(c), ge_i16_lbl = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT8_ARRAY);
        a64_b_cond_lbl(c, A64_CC_EQ, u8_ok);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT8C_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, ge_u32_lbl);
        tb_bind_label(c, u8_ok);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
        a64_ldrb(c, A64_X0, A64_X10, 0);
        a64_movz(c, 1, A64_X1, 0, 0);
        a64_b_lbl(c, ge_commit_lbl);
        tb_bind_label(c, ge_u32_lbl);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT32_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, ge_i8_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint32_ptr));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
        a64_ldr32(c, A64_X0, A64_X10, 0);
        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, u32_f64_lbl);
        a64_movz(c, 1, A64_X1, 0, 0);
        a64_b_lbl(c, ge_commit_lbl);
        tb_bind_label(c, u32_f64_lbl);
        a64_scvtf_dx64(c, A64_D0, A64_X0);
        a64_fmov_xd(c, A64_X0, A64_D0);
        a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
        a64_b_lbl(c, ge_commit_lbl);
        tb_bind_label(c, ge_i8_lbl);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT8_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, ge_u16_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int8_ptr));
        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
        a64_ldrb(c, A64_X0, A64_X10, 0);
        a64_sxtb(c, 0, A64_X0, A64_X0);
        a64_movz(c, 1, A64_X1, 0, 0);
        a64_b_lbl(c, ge_commit_lbl);
        tb_bind_label(c, ge_u16_lbl);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT16_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, ge_i16_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
        a64_ldrh(c, A64_X0, A64_X10, 0);
        a64_movz(c, 1, A64_X1, 0, 0);
        a64_b_lbl(c, ge_commit_lbl);
        tb_bind_label(c, ge_i16_lbl);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT16_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int16_ptr));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
        a64_ldrh(c, A64_X0, A64_X10, 0);
        a64_sbfm(c, 0, A64_X0, A64_X0, 0, 15);
        a64_movz(c, 1, A64_X1, 0, 0);
    }

    tb_bind_label(c, ge_commit_lbl);
    a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_put_array_el: {
    if (cu->vs_depth >= 3u &&
        (cu->vs[cu->vs_depth - 3u].kind == A64_VS_BORROW ||
         cu->vs[cu->vs_depth - 3u].kind == A64_VS_BORROW_THIS ||
         cu->vs[cu->vs_depth - 3u].kind == A64_VS_PIN_OBJ) &&
        a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[cu->vs_depth - 2u]) &&
        a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[cu->vs_depth - 1u]) && cu->cur_lp1 > 0 &&
        cu->loops[cu->cur_lp1 - 1u].pure_i32_arr) {
        A64T2VSlot recv = cu->vs[cu->vs_depth - 3u];
        A64T2VSlot idxv = cu->vs[cu->vs_depth - 2u];
        A64T2VSlot valv = cu->vs[cu->vs_depth - 1u];
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        int ir = a64_t2_load_vs_i32_spec(cu, pos, c, &idxv, A64_X8, A64_X9, deopt_lbl);
        if (ir != A64_X8)
            a64_mov_rr(c, 0, A64_X8, ir);
        a64_cmp_ri(c, 0, A64_X8, 0);
        a64_b_cond_lbl(c, A64_CC_LT, deopt_lbl);
        int vr = a64_t2_load_vs_i32_spec(cu, pos, c, &valv, A64_X1, A64_X9, deopt_lbl);
        a64_mov_rr(c, 0, A64_X1, vr);
        if (recv.kind == A64_VS_PIN_OBJ) {
            a64_mov_rr(c, 1, A64_X0, recv.reg);
        } else if (recv.kind == A64_VS_BORROW_THIS) {
            a64_ldp_jsval(c, A64_X0, A64_X9, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
            a64_cmn_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
        } else {
            int breg = recv.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
            a64_ldp_jsval(c, A64_X0, A64_X9, breg, (int32_t)(recv.idx * 16u));
            a64_cmn_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
        }
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        int32_t try_dict = tb_new_label(c), try_obj = tb_new_label(c);
        int32_t got_slot = tb_new_label(c), el_ok = tb_new_label(c);
        a64_ldrh(c, A64_X9, A64_X0, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X9, JS_CLASS_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, try_obj);
        a64_ldrb(c, A64_X10, A64_X0, (int64_t)bf->obj_fast_arr_off);
        a64_mov_ri32(c, A64_X11, bf->obj_fast_arr_mask);
        a64_tst_rr(c, 0, A64_X10, A64_X11);
        a64_b_cond_lbl(c, A64_CC_EQ, try_dict);
        a64_ldr32(c, A64_X11, A64_X0, (int64_t)offsetof(JSObject, u.array.count));
        a64_cmp_rr(c, 0, A64_X8, A64_X11);
        a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
        a64_uxtw(c, A64_X9, A64_X8);
        a64_ldr64(c, A64_X14, A64_X0, (int64_t)offsetof(JSObject, u.array.u.values));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X9, 4);
        a64_b_lbl(c, got_slot);

        tb_bind_label(c, try_obj);
        a64_cmp_ri(c, 0, A64_X9, JS_CLASS_OBJECT);
        a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
        a64_ldrb(c, A64_X10, A64_X0, (int64_t)bf->obj_exotic_off);
        a64_mov_ri32(c, A64_X11, bf->obj_exotic_mask);
        a64_tst_rr(c, 0, A64_X10, A64_X11);
        a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);

        tb_bind_label(c, try_dict);
        a64_t2_emit_dict_int_probe(c, 1, deopt_lbl);

        tb_bind_label(c, got_slot);
        a64_ldp_jsval(c, A64_X12, A64_X13, A64_X14, 0);
        a64_cmn_ri(c, 0, A64_X13, 9);
        a64_b_cond_lbl(c, A64_CC_LO, el_ok);
        a64_ldr32(c, A64_X15, A64_X12, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X15, 2);
        a64_b_cond_lbl(c, A64_CC_LE, deopt_lbl);
        a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
        a64_str32(c, A64_X15, A64_X12, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, el_ok);
        a64_stp_jsval(c, A64_X1, A64_XZR, A64_X14, 0);
        a64_t2_release_vslot_reg(cu, &idxv);
        a64_t2_release_vslot_reg(cu, &valv);
        cu->vs_depth -= 3u;
        break;
    }
    if (cu->vs_depth >= 3u && cu->vs[cu->vs_depth - 3u].kind == A64_VS_PIN_OBJ &&
        a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[cu->vs_depth - 2u]) &&
        (a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u]) ||
         a64_t2_vs_is_f64(&cu->vs[cu->vs_depth - 1u]) ||
         cu->vs[cu->vs_depth - 1u].kind == A64_VS_TMP_BOOL)) {
        A64T2VSlot recv = cu->vs[cu->vs_depth - 3u];
        const A64T2PinSlot *ps = a64_t2_find_pin(cu, recv.is_arg, recv.idx);
        if (ps && ps->hoist_fast_arr == 1u) {
            int can_oob_slow = (cu->vs_depth == 3u);
            A64T2VSlot idxv = cu->vs[cu->vs_depth - 2u];
            A64T2VSlot valv = cu->vs[cu->vs_depth - 1u];
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int32_t el_ok = tb_new_label(c);
            int32_t pe1_done = tb_new_label(c);
            int32_t pe1_app = tb_new_label(c);
            int32_t pe1_oob = can_oob_slow ? tb_new_label(c) : deopt_lbl;
            int32_t slow_lbl =
                can_oob_slow
                    ? a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, pe1_done,
                                      (void *)(uintptr_t)tjit_slow_put_array_el, 0, 0, NULL)
                    : -1;
            int ir = a64_t2_load_vs_i32_spec(cu, pos, c, &idxv, A64_X8, A64_X14, deopt_lbl);
            a64_ldr32(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, ir, A64_X11);
            a64_b_cond_lbl(c, A64_CC_HS, pe1_app);
            a64_uxtw(c, A64_X9, ir);
            a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X10, 0);
            a64_cmn_ri(c, 0, A64_X13, 9);
            a64_b_cond_lbl(c, A64_CC_LO, el_ok);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 2);
            a64_b_cond_lbl(c, A64_CC_LE, deopt_lbl);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, el_ok);
            if (a64_t2_vs_is_i32(&valv)) {
                int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X8);
                a64_mov_rr(c, 0, A64_X8, vr);
                a64_stp_jsval(c, A64_X8, A64_XZR, A64_X10, 0);
            } else if (valv.kind == A64_VS_TMP_BOOL) {
                a64_mov_rr(c, 0, A64_X8, valv.reg);
                a64_mov_ri64(c, A64_X15, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X8, A64_X15, A64_X10, 0);
            } else {
                int vd = a64_t2_load_vs_f64_reg(c, &valv, A64_D0, A64_X8);
                a64_fmov_xd(c, A64_X8, vd);
                a64_mov_ri64(c, A64_X15, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X8, A64_X15, A64_X10, 0);
            }
            a64_b_lbl(c, pe1_done);

            tb_bind_label(c, pe1_app);
            a64_b_cond_lbl(c, A64_CC_NE, pe1_oob);
            {
                size_t ext_o = tjit_bf_layout()->obj_ext_off;
                uint8_t ext_m = tjit_bf_layout()->obj_ext_mask;
                size_t sap_o = tjit_bf_layout()->ctx_sap_off;
                uint8_t sap_m = tjit_bf_layout()->ctx_sap_mask;
                a64_ldr32(c, A64_X14, ps->reg, (int64_t)offsetof(JSObject, u.array.u1.size));
                a64_cmp_rr(c, 0, A64_X11, A64_X14);
                a64_b_cond_lbl(c, A64_CC_HS, pe1_oob);
                a64_ldrb(c, A64_X14, ps->reg, (int64_t)ext_o);
                a64_mov_ri32(c, A64_X15, ext_m);
                a64_tst_rr(c, 0, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_EQ, pe1_oob);
                a64_ldrb(c, A64_X14, A64_TJIT_CTX, (int64_t)sap_o);
                a64_mov_ri32(c, A64_X15, sap_m);
                a64_tst_rr(c, 0, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_EQ, pe1_oob);
                a64_ldr64(c, A64_X14, ps->reg, (int64_t)offsetof(JSObject, shape));
                a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, array_shape));
                a64_cmp_rr(c, 1, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, pe1_oob);
                a64_ldr64(c, A64_X14, ps->reg, (int64_t)offsetof(JSObject, prop));
                a64_ldr32(c, A64_X15, A64_X14, 8);
                a64_cbnz_lbl(c, 0, A64_X15, pe1_oob);
                a64_ldr32(c, A64_X15, A64_X14, 0);
                a64_cmp_rr(c, 0, A64_X11, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, pe1_oob);
                a64_uxtw(c, A64_X9, A64_X11);
                a64_add_ri(c, 0, A64_X12, A64_X11, 1);
                a64_str32(c, A64_X12, A64_X14, 0);
                a64_str32(c, A64_X12, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.values));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
                a64_b_lbl(c, el_ok);
            }

            if (can_oob_slow) {
                tb_bind_label(c, pe1_oob);
                a64_mov_rr(c, 0, A64_X8, ir);
                a64_ldr32(c, A64_X12, ps->reg, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X12, A64_X12, 1);
                a64_str32(c, A64_X12, ps->reg, A64_QJS_REF_COUNT_OFF);
                a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
                a64_stp_jsval(c, ps->reg, A64_X13, A64_TJIT_SP, 0);
                a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, 16);
                if (a64_t2_vs_is_i32(&valv)) {
                    int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X9);
                    a64_mov_rr(c, 0, A64_X9, vr);
                    a64_stp_jsval(c, A64_X9, A64_XZR, A64_TJIT_SP, 32);
                } else if (valv.kind == A64_VS_TMP_BOOL) {
                    a64_mov_rr(c, 0, A64_X9, valv.reg);
                    a64_mov_ri64(c, A64_X13, JS_TAG_BOOL);
                    a64_stp_jsval(c, A64_X9, A64_X13, A64_TJIT_SP, 32);
                } else {
                    int vd = a64_t2_load_vs_f64_reg(c, &valv, A64_D0, A64_X9);
                    a64_fmov_xd(c, A64_X9, vd);
                    a64_mov_ri64(c, A64_X13, JS_TAG_FLOAT64);
                    a64_stp_jsval(c, A64_X9, A64_X13, A64_TJIT_SP, 32);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
                a64_b_lbl(c, slow_lbl);
            }

            tb_bind_label(c, pe1_done);
            a64_t2_release_vslot_reg(cu, &idxv);
            a64_t2_release_vslot_reg(cu, &valv);
            cu->vs_depth -= 3u;
            break;
        }
        if (ps && ps->hoist_fast_arr == 3u) {
            /* LICM-4 Hoisted Writable Array OR TypedArray Zero-Box Store! */
            int can_oob_slow = (cu->vs_depth == 3u);
            A64T2VSlot idxv = cu->vs[cu->vs_depth - 2u];
            A64T2VSlot valv = cu->vs[cu->vs_depth - 1u];
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int32_t pe_ta = tb_new_label(c), pe_i32 = tb_new_label(c);
            int32_t pe_u8 = tb_new_label(c), pe_u8c = tb_new_label(c);
            int32_t pe_el_ok = tb_new_label(c), pe_done = tb_new_label(c);
            int32_t pe_app = tb_new_label(c);
            int32_t pe_oob = can_oob_slow ? tb_new_label(c) : deopt_lbl;
            int32_t slow_lbl =
                can_oob_slow
                    ? a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, pe_done,
                                      (void *)(uintptr_t)tjit_slow_put_array_el, 0, 0, NULL)
                    : -1;
            int ir = a64_t2_load_vs_i32_spec(cu, pos, c, &idxv, A64_X8, A64_X14, deopt_lbl);
            a64_ldr32(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, ir, A64_X11);
            a64_b_cond_lbl(c, A64_CC_HS, pe_app);
            a64_uxtw(c, A64_X9, ir);
            a64_ldrh(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, pe_ta);

            a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X10, 0);
            a64_cmn_ri(c, 0, A64_X13, 9);
            a64_b_cond_lbl(c, A64_CC_LO, pe_el_ok);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X14, 2);
            a64_b_cond_lbl(c, A64_CC_LE, deopt_lbl);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pe_el_ok);
            if (a64_t2_vs_is_i32(&valv)) {
                int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X8);
                a64_mov_rr(c, 0, A64_X8, vr);
                a64_stp_jsval(c, A64_X8, A64_XZR, A64_X10, 0);
            } else if (valv.kind == A64_VS_TMP_BOOL) {
                a64_mov_rr(c, 0, A64_X8, valv.reg);
                a64_mov_ri64(c, A64_X15, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X8, A64_X15, A64_X10, 0);
            } else {
                int vd = a64_t2_load_vs_f64_reg(c, &valv, A64_D0, A64_X8);
                a64_fmov_xd(c, A64_X8, vd);
                a64_mov_ri64(c, A64_X15, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X8, A64_X15, A64_X10, 0);
            }
            a64_b_lbl(c, pe_done);

            tb_bind_label(c, pe_ta);
            {
                int32_t pe_f64_p = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_FLOAT32_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, pe_f64_p);
                if (a64_t2_vs_is_f64(&valv)) {
                    int vd = a64_t2_load_vs_f64_reg(c, &valv, A64_D0, A64_X8);
                    a64_fcvt_sd(c, A64_D0, vd);
                    a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.ptr));
                    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                    a64_fstr32(c, A64_D0, A64_X10, 0);
                } else if (a64_t2_vs_is_i32(&valv)) {
                    int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X8);
                    a64_scvtf_sx32(c, A64_D0, vr);
                    a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.ptr));
                    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                    a64_fstr32(c, A64_D0, A64_X10, 0);
                } else {
                    a64_b_lbl(c, deopt_lbl);
                }
                a64_b_lbl(c, pe_done);
                tb_bind_label(c, pe_f64_p);
            }
            a64_cmp_ri(c, 0, A64_X11, JS_CLASS_FLOAT64_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, pe_i32);
            if (a64_t2_vs_is_f64(&valv)) {
                int vd = a64_t2_load_vs_f64_reg(c, &valv, A64_D0, A64_X8);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
                a64_fstr64(c, vd, A64_X10, 0);
            } else if (a64_t2_vs_is_i32(&valv)) {
                int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X8);
                a64_scvtf_dx32(c, A64_D0, vr);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
                a64_fstr64(c, A64_D0, A64_X10, 0);
            } else {
                a64_b_lbl(c, deopt_lbl);
            }
            a64_b_lbl(c, pe_done);

            tb_bind_label(c, pe_i32);
            if (!a64_t2_vs_is_i32(&valv)) {
                a64_b_lbl(c, deopt_lbl);
            } else {
                int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X12);
                int32_t pe_i32_ok = tb_new_label(c), pe_u8_ok = tb_new_label(c);
                int32_t pe_u16 = tb_new_label(c), pe_u16_ok = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT32_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, pe_i32_ok);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT32_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, pe_u8);
                tb_bind_label(c, pe_i32_ok);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.int32_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                a64_str32(c, vr, A64_X10, 0);
                a64_b_lbl(c, pe_done);

                tb_bind_label(c, pe_u8);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, pe_u8_ok);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, pe_u16);
                tb_bind_label(c, pe_u8_ok);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_strb(c, vr, A64_X10, 0);
                a64_b_lbl(c, pe_done);

                tb_bind_label(c, pe_u16);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, pe_u16_ok);
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, pe_u8c);
                tb_bind_label(c, pe_u16_ok);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                a64_strh(c, vr, A64_X10, 0);
                a64_b_lbl(c, pe_done);

                tb_bind_label(c, pe_u8c);
                a64_cmp_ri(c, 0, vr, 0);
                a64_csel(c, 0, A64_X13, A64_XZR, vr, A64_CC_LT);
                a64_mov_ri32(c, A64_X14, 255);
                a64_cmp_ri(c, 0, A64_X13, 255);
                a64_csel(c, 0, A64_X13, A64_X14, A64_X13, A64_CC_GT);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_strb(c, A64_X13, A64_X10, 0);
            }
            a64_b_lbl(c, pe_done);

            tb_bind_label(c, pe_app);
            a64_b_cond_lbl(c, A64_CC_NE, pe_oob);
            {
                size_t ext_o = tjit_bf_layout()->obj_ext_off;
                uint8_t ext_m = tjit_bf_layout()->obj_ext_mask;
                size_t sap_o = tjit_bf_layout()->ctx_sap_off;
                uint8_t sap_m = tjit_bf_layout()->ctx_sap_mask;
                a64_ldrh(c, A64_X14, ps->reg, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X14, JS_CLASS_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, pe_oob);
                a64_ldr32(c, A64_X14, ps->reg, (int64_t)offsetof(JSObject, u.array.u1.size));
                a64_cmp_rr(c, 0, A64_X11, A64_X14);
                a64_b_cond_lbl(c, A64_CC_HS, pe_oob);
                a64_ldrb(c, A64_X14, ps->reg, (int64_t)ext_o);
                a64_mov_ri32(c, A64_X15, ext_m);
                a64_tst_rr(c, 0, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_EQ, pe_oob);
                a64_ldrb(c, A64_X14, A64_TJIT_CTX, (int64_t)sap_o);
                a64_mov_ri32(c, A64_X15, sap_m);
                a64_tst_rr(c, 0, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_EQ, pe_oob);
                a64_ldr64(c, A64_X14, ps->reg, (int64_t)offsetof(JSObject, shape));
                a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, array_shape));
                a64_cmp_rr(c, 1, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, pe_oob);
                a64_ldr64(c, A64_X14, ps->reg, (int64_t)offsetof(JSObject, prop));
                a64_ldr32(c, A64_X15, A64_X14, 8);
                a64_cbnz_lbl(c, 0, A64_X15, pe_oob);
                a64_ldr32(c, A64_X15, A64_X14, 0);
                a64_cmp_rr(c, 0, A64_X11, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, pe_oob);
                a64_uxtw(c, A64_X9, A64_X11);
                a64_add_ri(c, 0, A64_X12, A64_X11, 1);
                a64_str32(c, A64_X12, A64_X14, 0);
                a64_str32(c, A64_X12, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, u.array.u.values));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
                a64_b_lbl(c, pe_el_ok);
            }

            if (can_oob_slow) {
                tb_bind_label(c, pe_oob);
                a64_mov_rr(c, 0, A64_X8, ir);
                a64_ldr32(c, A64_X12, ps->reg, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X12, A64_X12, 1);
                a64_str32(c, A64_X12, ps->reg, A64_QJS_REF_COUNT_OFF);
                a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
                a64_stp_jsval(c, ps->reg, A64_X13, A64_TJIT_SP, 0);
                a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, 16);
                if (a64_t2_vs_is_i32(&valv)) {
                    int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X9);
                    a64_mov_rr(c, 0, A64_X9, vr);
                    a64_stp_jsval(c, A64_X9, A64_XZR, A64_TJIT_SP, 32);
                } else if (valv.kind == A64_VS_TMP_BOOL) {
                    a64_mov_rr(c, 0, A64_X9, valv.reg);
                    a64_mov_ri64(c, A64_X13, JS_TAG_BOOL);
                    a64_stp_jsval(c, A64_X9, A64_X13, A64_TJIT_SP, 32);
                } else {
                    int vd = a64_t2_load_vs_f64_reg(c, &valv, A64_D0, A64_X9);
                    a64_fmov_xd(c, A64_X9, vd);
                    a64_mov_ri64(c, A64_X13, JS_TAG_FLOAT64);
                    a64_stp_jsval(c, A64_X9, A64_X13, A64_TJIT_SP, 32);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
                a64_b_lbl(c, slow_lbl);
            }

            tb_bind_label(c, pe_done);
            a64_t2_release_vslot_reg(cu, &idxv);
            a64_t2_release_vslot_reg(cu, &valv);
            cu->vs_depth -= 3u;
            break;
        }
    }
    if (cu->vs_depth >= 3u && cu->vs[cu->vs_depth - 3u].kind == A64_VS_BORROW &&
        a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[cu->vs_depth - 2u]) &&
        (a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u]) ||
         a64_t2_vs_is_f64(&cu->vs[cu->vs_depth - 1u]) ||
         cu->vs[cu->vs_depth - 1u].kind == A64_VS_TMP_BOOL) &&
        cu->cur_lp1 > 0 && cu->loops[cu->cur_lp1 - 1u].pure_f64_arr) {
        A64T2VSlot recv = cu->vs[cu->vs_depth - 3u];
        A64T2VSlot idxv = cu->vs[cu->vs_depth - 2u];
        A64T2VSlot valv = cu->vs[cu->vs_depth - 1u];
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        int32_t pe_el_ok = tb_new_label(c);
        int ir = a64_t2_load_vs_i32_spec(cu, pos, c, &idxv, A64_X8, A64_X14, deopt_lbl);
        int breg = recv.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        a64_ldp_jsval(c, A64_X10, A64_X11, breg, (int32_t)(recv.idx * 16u));
        a64_cmn_ri(c, 0, A64_X11, 1);
        a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
        a64_ldr32(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.array.count));
        a64_cmp_rr(c, 0, ir, A64_X12);
        a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
        a64_uxtw(c, A64_X9, ir);
        const TJitBitfieldLayout *bf = tjit_bf_layout();
        a64_ldrh(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
        a64_ldrb(c, A64_X12, A64_X10, (int64_t)bf->obj_fast_arr_off);
        a64_mov_ri32(c, A64_X13, bf->obj_fast_arr_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, deopt_lbl);
        a64_ldr64(c, A64_X10, A64_X10, (int64_t)offsetof(JSObject, u.array.u.values));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
        a64_ldp_jsval(c, A64_X12, A64_X13, A64_X10, 0);
        a64_cmn_ri(c, 0, A64_X13, 9);
        a64_b_cond_lbl(c, A64_CC_LO, pe_el_ok);
        a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X14, 2);
        a64_b_cond_lbl(c, A64_CC_LE, deopt_lbl);
        a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
        a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
        tb_bind_label(c, pe_el_ok);
        if (a64_t2_vs_is_i32(&valv)) {
            int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X8);
            a64_mov_rr(c, 0, A64_X8, vr);
            a64_stp_jsval(c, A64_X8, A64_XZR, A64_X10, 0);
        } else if (valv.kind == A64_VS_TMP_BOOL) {
            a64_mov_rr(c, 0, A64_X8, valv.reg);
            a64_mov_ri64(c, A64_X15, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X8, A64_X15, A64_X10, 0);
        } else {
            int vd = a64_t2_load_vs_f64_reg(c, &valv, A64_D0, A64_X8);
            a64_fmov_xd(c, A64_X8, vd);
            a64_mov_ri64(c, A64_X15, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X8, A64_X15, A64_X10, 0);
        }
        a64_t2_release_vslot_reg(cu, &idxv);
        a64_t2_release_vslot_reg(cu, &valv);
        cu->vs_depth -= 3u;
        break;
    }
    a64_t2_flush_vs(cu, pos);
    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
    int32_t cont_lbl = tb_new_label(c), el_ok = tb_new_label(c), nself = tb_new_label(c);
    int32_t pe_ta_lbl = tb_new_label(c), pe_i32_lbl = tb_new_label(c);
    int32_t pe_u8_lbl = tb_new_label(c), pe_u8c_lbl = tb_new_label(c), pe_ta_done = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_put_array_el, 0, 0, NULL);
    a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -48);
    a64_ldp_jsval(c, A64_X9, A64_X11, A64_TJIT_SP, -32);
    a64_cmn_ri(c, 0, A64_X10, 1);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_cbnz_lbl(c, 0, A64_X11, slow_lbl);
    a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
    int32_t pe_try_app_lbl = tb_new_label(c);
    a64_ldr32(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
    a64_cmp_rr(c, 0, A64_X9, A64_X13);
    a64_b_cond_lbl(c, A64_CC_EQ, pe_try_app_lbl);
    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
    a64_uxtw(c, A64_X9, A64_X9);
    a64_ldrh(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, pe_ta_lbl);
    a64_ldrb(c, A64_X14, A64_X8, (int64_t)fa_o);
    a64_mov_ri32(c, A64_X15, fa_m);
    a64_tst_rr(c, 0, A64_X14, A64_X15);
    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
    a64_ldp_jsval(c, A64_X11, A64_X13, A64_X10, 0);
    a64_cmn_ri(c, 0, A64_X13, 9);
    a64_b_cond_lbl(c, A64_CC_LO, el_ok);
    a64_ldr32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X14, 1);
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
    a64_cmp_rr(c, 1, A64_X11, A64_X8);
    a64_b_cond_lbl(c, A64_CC_NE, nself);
    a64_cmp_ri(c, 0, A64_X14, 2);
    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
    tb_bind_label(c, nself);
    a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
    a64_str32(c, A64_X14, A64_X11, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, el_ok);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
    a64_b_lbl(c, pe_ta_done);

    tb_bind_label(c, pe_try_app_lbl);
    {
        size_t ext_o = tjit_bf_layout()->obj_ext_off;
        uint8_t ext_m = tjit_bf_layout()->obj_ext_mask;
        size_t sap_o = tjit_bf_layout()->ctx_sap_off;
        uint8_t sap_m = tjit_bf_layout()->ctx_sap_mask;
        int32_t skip_len_upd = tb_new_label(c);
        a64_ldrh(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X14, JS_CLASS_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldrb(c, A64_X14, A64_X8, (int64_t)fa_o);
        a64_mov_ri32(c, A64_X15, fa_m);
        a64_tst_rr(c, 0, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
        a64_ldr32(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.array.u1.size));
        a64_cmp_rr(c, 0, A64_X13, A64_X14);
        a64_b_cond_lbl(c, A64_CC_HS, slow_lbl);
        a64_ldrb(c, A64_X14, A64_X8, (int64_t)ext_o);
        a64_mov_ri32(c, A64_X15, ext_m);
        a64_tst_rr(c, 0, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
        a64_ldrb(c, A64_X14, A64_TJIT_CTX, (int64_t)sap_o);
        a64_mov_ri32(c, A64_X15, sap_m);
        a64_tst_rr(c, 0, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
        a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_ldr64(c, A64_X15, A64_TJIT_CTX, (int64_t)offsetof(JSContext, array_shape));
        a64_cmp_rr(c, 1, A64_X14, A64_X15);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_ldr32(c, A64_X15, A64_X14, 8);
        a64_cbnz_lbl(c, 0, A64_X15, slow_lbl);
        a64_ldr32(c, A64_X15, A64_X14, 0);
        a64_cmp_rr(c, 0, A64_X13, A64_X15);
        a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
        a64_add_ri(c, 0, A64_X11, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, skip_len_upd);
        a64_str32(c, A64_X11, A64_X14, 0);
        tb_bind_label(c, skip_len_upd);
        a64_str32(c, A64_X11, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
        a64_uxtw(c, A64_X13, A64_X13);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X13, 4);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
        a64_b_lbl(c, pe_ta_done);
    }

    tb_bind_label(c, pe_ta_lbl);
    a64_sub_ri(c, 0, A64_X14, A64_X13, JS_CLASS_UINT8C_ARRAY);
    a64_cmp_ri(c, 0, A64_X14, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
    a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
    a64_cbz_lbl(c, 1, A64_X14, slow_lbl);
    a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSTypedArray, track_rab));
    a64_cbnz_lbl(c, 0, A64_X15, slow_lbl);
    a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSTypedArray, buffer));
    a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, u.array_buffer));
    a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSArrayBuffer, immutable));
    a64_cbnz_lbl(c, 0, A64_X15, slow_lbl);

    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    {
        int32_t pe_f64_s = tb_new_label(c), vf32_f = tb_new_label(c), vf32_st = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_FLOAT32_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, pe_f64_s);
        a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_EQ, vf32_f);
        a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
        a64_scvtf_sx32(c, A64_D0, A64_X0);
        a64_b_lbl(c, vf32_st);
        tb_bind_label(c, vf32_f);
        a64_fmov_dx(c, A64_D0, A64_X0);
        a64_fcvt_sd(c, A64_D0, A64_D0);
        tb_bind_label(c, vf32_st);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.ptr));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
        a64_fstr32(c, A64_D0, A64_X10, 0);
        a64_b_lbl(c, pe_ta_done);
        tb_bind_label(c, pe_f64_s);
    }
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_FLOAT64_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, pe_i32_lbl);
    {
        int32_t vf_f = tb_new_label(c), vf_st = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_EQ, vf_f);
        a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
        a64_scvtf_dx32(c, A64_D0, A64_X0);
        a64_fmov_xd(c, A64_X0, A64_D0);
        a64_b_lbl(c, vf_st);
        tb_bind_label(c, vf_f);
        tb_bind_label(c, vf_st);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
        a64_str64(c, A64_X0, A64_X10, 0);
        a64_b_lbl(c, pe_ta_done);
    }

    tb_bind_label(c, pe_i32_lbl);
    a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
    {
        int32_t pe_i32_ok = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT32_ARRAY);
        a64_b_cond_lbl(c, A64_CC_EQ, pe_i32_ok);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT32_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, pe_u8_lbl);
        tb_bind_label(c, pe_i32_ok);
    }
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int32_ptr));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
    a64_str32(c, A64_X0, A64_X10, 0);
    a64_b_lbl(c, pe_ta_done);

    tb_bind_label(c, pe_u8_lbl);
    {
        int32_t pe_u8_ok = tb_new_label(c), pe_u16_lbl = tb_new_label(c);
        int32_t pe_u16_ok = tb_new_label(c);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT8_ARRAY);
        a64_b_cond_lbl(c, A64_CC_EQ, pe_u8_ok);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT8_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, pe_u16_lbl);
        tb_bind_label(c, pe_u8_ok);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
        a64_strb(c, A64_X0, A64_X10, 0);
        a64_b_lbl(c, pe_ta_done);
        tb_bind_label(c, pe_u16_lbl);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT16_ARRAY);
        a64_b_cond_lbl(c, A64_CC_EQ, pe_u16_ok);
        a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT16_ARRAY);
        a64_b_cond_lbl(c, A64_CC_NE, pe_u8c_lbl);
        tb_bind_label(c, pe_u16_ok);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
        a64_strh(c, A64_X0, A64_X10, 0);
        a64_b_lbl(c, pe_ta_done);
    }

    tb_bind_label(c, pe_u8c_lbl);
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT8C_ARRAY);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_cmp_ri(c, 0, A64_X0, 0);
    a64_csel(c, 0, A64_X0, A64_XZR, A64_X0, A64_CC_LT);
    a64_mov_ri32(c, A64_X14, 255);
    a64_cmp_ri(c, 0, A64_X0, 255);
    a64_csel(c, 0, A64_X0, A64_X14, A64_X0, A64_CC_GT);
    a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
    a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
    a64_strb(c, A64_X0, A64_X10, 0);

    tb_bind_label(c, pe_ta_done);
    a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
    tb_bind_label(c, cont_lbl);
    break;
}

/* ---- Returns (with dirty loop write-back if returning directly from inside a loop!) ---- */
case OP_return: {
    int can_direct_ret = (cu->sp_h && cu->sp_h[pos] == 1);
    if (cu->vs_depth == 1u) {
        A64T2VSlot top = cu->vs[0];
        if (a64_t2_vs_is_i32(&top)) {
            int sr = a64_t2_load_vs_i32_reg(c, &top, A64_X0);
            a64_mov_rr(c, 0, A64_X0, sr);
            a64_movz(c, 1, A64_X1, 0, 0);
            a64_t2_release_vslot_reg(cu, &top);
            cu->vs_depth = 0;
        } else if (a64_t2_vs_is_f64(&top)) {
            int sd = a64_t2_load_vs_f64_reg(c, &top, A64_D0, A64_X0);
            a64_fmov_xd(c, A64_X0, sd);
            a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
            a64_t2_release_vslot_reg(cu, &top);
            cu->vs_depth = 0;
        } else {
            a64_t2_flush_vs(cu, pos);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        }
    } else {
        a64_t2_flush_vs(cu, pos);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    }
    if (cu->cur_lp1 > 0)
        a64_t2_emit_loop_writeback(c, &cu->loops[cu->cur_lp1 - 1u]);
    if (can_direct_ret) {
        a64_b_lbl(c, cu->fast_ret_dispatch_lbl);
    } else {
        if (cu->thin_mat_lbl >= 0)
            a64_bl_lbl(c, cu->thin_mat_lbl);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
        a64_b_lbl(c, cu->exit_return_clean_lbl);
    }
    prev_uncond = 1;
    break;
}
case OP_return_undef:
a64_t2_flush_vs(cu, pos);
if (cu->cur_lp1 > 0)
    a64_t2_emit_loop_writeback(c, &cu->loops[cu->cur_lp1 - 1u]);
a64_movz(c, 1, A64_X0, 0, 0);
a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
if (cu->sp_h && cu->sp_h[pos] == 0) {
    a64_b_lbl(c, cu->fast_ret_dispatch_lbl);
} else {
    if (cu->thin_mat_lbl >= 0)
        a64_bl_lbl(c, cu->thin_mat_lbl);
    a64_stp_jsval(c, A64_XZR, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_b_lbl(c, cu->exit_return_clean_lbl);
}
prev_uncond = 1;
break;

/* ---- Calls & Constructors (Reusing Tier-1 Warmed TJitCallICSite / TJitCtorCache!) ---- */
case OP_call0:
case OP_call1:
case OP_call2:
case OP_call3:
case OP_call:
case OP_call_method: {
    int is_m = (op == OP_call_method);
    uint32_t argc =
        (op >= OP_call0 && op <= OP_call3) ? (uint32_t)(op - OP_call0) : get_u16(bc + pos + 1);
    int32_t call_done_lbl = tb_new_label(c);
    int vs_args_nonref = 0;
    if (argc > 0u && cu->vs_depth >= argc) {
        vs_args_nonref = 1;
        for (uint32_t vi = 0; vi < argc; vi++) {
            const A64T2VSlot *vs_a = &cu->vs[cu->vs_depth - 1u - vi];
            if (!a64_t2_vs_is_i32(vs_a) && !a64_t2_vs_is_f64(vs_a) &&
                vs_a->kind != A64_VS_IMM_TAG) {
                vs_args_nonref = 0;
                break;
            }
        }
    }
    a64_t2_flush_vs(cu, pos);
    TJitCallICSite *cic = NULL;
    if (cu->prev_jc && cu->prev_jc->call_ic_cnt > 0 && jrt->call_ic_pool) {
        TJitCallICSite *pool = (TJitCallICSite *)jrt->call_ic_pool;
        for (uint32_t ci = 0; ci < cu->prev_jc->call_ic_cnt; ci++) {
            if (pool[cu->prev_jc->call_ic_base + ci].pc_off == pos) {
                cic = &pool[cu->prev_jc->call_ic_base + ci];
                break;
            }
        }
    }
    if (!cic) {
        if (!jrt->call_ic_pool)
            jrt->call_ic_pool = calloc(TJIT_CALL_IC_POOL_MAX, sizeof(TJitCallICSite));
        if (jrt->call_ic_pool && jrt->call_ic_pool_next < TJIT_CALL_IC_POOL_MAX &&
            cu->jc->call_ic_cnt < 65535u) {
            uint32_t idx = jrt->call_ic_pool_next++;
            if (cu->jc->call_ic_cnt == 0)
                cu->jc->call_ic_base = idx;
            cu->jc->call_ic_cnt++;
            cic = &((TJitCallICSite *)jrt->call_ic_pool)[idx];
            cic->pc_off = pos;
        }
    }
    {
        int call_mode = (cu->borrow_call_modes && cu->borrow_call_modes[pos])
                            ? (int)cu->borrow_call_modes[pos]
                            : (is_m | (vs_args_nonref ? 2 : 0));
        if (cu->has_self_fast_entry && cu->self_call_modes && cu->self_call_modes[pos] != 0u &&
            !is_m) {
            int sc_mode = (int)cu->self_call_modes[pos] | (call_mode & 2);
            int32_t sc_miss = tb_new_label(c);
            if (argc == 0u)
                a64_mov_rr(c, 1, A64_X9, A64_TJIT_SP);
            else
                a64_sub_ri(c, 1, A64_X9, A64_TJIT_SP, (int64_t)(argc * 16u));
            a64_ldr32(c, A64_X12, A64_X9, -8);
            a64_mov_ri32(c, A64_X13, TJIT_TAG_BORROWED_SELF);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, sc_miss);
            a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
            a64_mov_ri32(c, A64_X2, sc_mode);
            if (cu->self_tco_lbl >= 0 && cu->cur_lp1 == 0 && cu->sp_h &&
                cu->sp_h[pos] == (int32_t)argc + 1 &&
                tjit_call_is_direct_return_tail(bc, bc_len, pos + (uint32_t)sz)) {
                a64_b_lbl(c, cu->self_tco_lbl);
            } else {
                a64_bl_lbl(c, cu->self_fast_entry_lbl);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_b_lbl(c, call_done_lbl);
            }
            tb_bind_label(c, sc_miss);
            call_mode &= ~4;
        }
        if (cu->thin_mat_lbl >= 0)
            a64_bl_lbl(c, cu->thin_mat_lbl);
        int32_t call_fb_lbl = tb_new_label(c);
        if (call_mode <= 1) {
            int32_t inl_miss_lbl = tb_new_label(c);
            (void)a64_t2_try_emit_inline_call(cu, cic, argc, is_m, inl_miss_lbl, call_done_lbl);
            tb_bind_label(c, inl_miss_lbl);
        }
        (void)a64_t2_try_emit_poly_call_ic(cu, pos, cic, argc, call_mode, call_fb_lbl,
                                           call_done_lbl);
        tb_bind_label(c, call_fb_lbl);
        uint8_t *dcall_stub = tjit_a64_ensure_direct_call_stub(jrt);
        if (dcall_stub) {
            a64_mov_ri32(c, A64_X1, (int32_t)argc);
            a64_mov_ri32(c, A64_X2, call_mode);
            a64_mov_ri32(c, A64_X3, (int32_t)pos);
            a64_mov_ri64(c, A64_X4, (uint64_t)(uintptr_t)cic);
            a64_call_stub_ptr(c, jrt, dcall_stub);
            a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
        } else {
            if (call_mode > 1) {
                if (argc == 0)
                    a64_mov_rr(c, 1, A64_X0, A64_TJIT_SP);
                else
                    a64_sub_ri(c, 1, A64_X0, A64_TJIT_SP, (int64_t)(argc * 16u));
                a64_mov_ri32(c, A64_X1, (int32_t)argc);
                a64_mov_ri32(c, A64_X2, call_mode);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
            }
            a64_mov_ri32(c, A64_X1, (int32_t)argc);
            a64_mov_ri32(c, A64_X2, is_m);
            a64_t2_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_call, 1);
        }
        tb_bind_label(c, call_done_lbl);
    }
    break;
}
case OP_tail_call:
case OP_tail_call_method: {
    int is_m = (op == OP_tail_call_method);
    uint32_t argc = get_u16(bc + pos + 1);
    int vs_args_nonref = 0;
    if (argc > 0u && cu->vs_depth >= argc) {
        vs_args_nonref = 1;
        for (uint32_t vi = 0; vi < argc; vi++) {
            const A64T2VSlot *vs_a = &cu->vs[cu->vs_depth - 1u - vi];
            if (!a64_t2_vs_is_i32(vs_a) && !a64_t2_vs_is_f64(vs_a) &&
                vs_a->kind != A64_VS_IMM_TAG) {
                vs_args_nonref = 0;
                break;
            }
        }
    }
    a64_t2_flush_vs(cu, pos);
    if (cu->cur_lp1 > 0)
        a64_t2_emit_loop_writeback(c, &cu->loops[cu->cur_lp1 - 1u]);
    const int can_direct_ret = (cu->sp_h && cu->sp_h[pos] == (int32_t)argc + 1 + is_m);
    int call_mode = (cu->borrow_call_modes && cu->borrow_call_modes[pos])
                        ? (int)cu->borrow_call_modes[pos]
                        : (is_m | (vs_args_nonref ? 2 : 0));
    TJitCallICSite *cic = NULL;
    if (cu->prev_jc && cu->prev_jc->call_ic_cnt > 0 && jrt->call_ic_pool) {
        TJitCallICSite *pool = (TJitCallICSite *)jrt->call_ic_pool;
        for (uint32_t ci = 0; ci < cu->prev_jc->call_ic_cnt; ci++) {
            if (pool[cu->prev_jc->call_ic_base + ci].pc_off == pos) {
                cic = &pool[cu->prev_jc->call_ic_base + ci];
                break;
            }
        }
    }
    if (!cic) {
        if (!jrt->call_ic_pool)
            jrt->call_ic_pool = calloc(TJIT_CALL_IC_POOL_MAX, sizeof(TJitCallICSite));
        if (jrt->call_ic_pool && jrt->call_ic_pool_next < TJIT_CALL_IC_POOL_MAX &&
            cu->jc->call_ic_cnt < 65535u) {
            uint32_t idx = jrt->call_ic_pool_next++;
            if (cu->jc->call_ic_cnt == 0)
                cu->jc->call_ic_base = idx;
            cu->jc->call_ic_cnt++;
            cic = &((TJitCallICSite *)jrt->call_ic_pool)[idx];
            cic->pc_off = pos;
        }
    }
    uint8_t *dcall_stub = tjit_a64_ensure_direct_call_stub(jrt);
    if (dcall_stub) {
        int32_t tc_fb_lbl = tb_new_label(c);
        int32_t tc_done_lbl = tb_new_label(c);
        if (cu->has_self_fast_entry && cu->self_call_modes && cu->self_call_modes[pos] != 0u &&
            !is_m) {
            int sc_mode = (int)cu->self_call_modes[pos] | (call_mode & 2);
            int32_t sc_miss = tb_new_label(c);
            if (argc == 0u)
                a64_mov_rr(c, 1, A64_X9, A64_TJIT_SP);
            else
                a64_sub_ri(c, 1, A64_X9, A64_TJIT_SP, (int64_t)(argc * 16u));
            a64_ldr32(c, A64_X12, A64_X9, -8);
            a64_mov_ri32(c, A64_X13, TJIT_TAG_BORROWED_SELF);
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, sc_miss);
            a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
            a64_mov_ri32(c, A64_X2, sc_mode);
            if (can_direct_ret && cu->self_tco_lbl >= 0 && cu->cur_lp1 == 0) {
                a64_b_lbl(c, cu->self_tco_lbl);
            } else {
                a64_bl_lbl(c, cu->self_fast_entry_lbl);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_b_lbl(c, tc_done_lbl);
            }
            tb_bind_label(c, sc_miss);
            call_mode &= ~4;
        }
        if (cu->thin_mat_lbl >= 0)
            a64_bl_lbl(c, cu->thin_mat_lbl);
        if (call_mode <= 1) {
            int32_t tc_inl_miss = tb_new_label(c);
            (void)a64_t2_try_emit_inline_call(cu, cic, argc, is_m, tc_inl_miss, tc_done_lbl);
            tb_bind_label(c, tc_inl_miss);
        }
        (void)a64_t2_try_emit_poly_call_ic(cu, pos, cic, argc, call_mode, tc_fb_lbl, tc_done_lbl);
        tb_bind_label(c, tc_fb_lbl);
        a64_mov_ri32(c, A64_X1, (int32_t)argc);
        a64_mov_ri32(c, A64_X2, call_mode);
        a64_mov_ri32(c, A64_X3, (int32_t)pos);
        a64_mov_ri64(c, A64_X4, (uint64_t)(uintptr_t)cic);
        a64_call_stub_ptr(c, jrt, dcall_stub);
        a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
        tb_bind_label(c, tc_done_lbl);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        if (can_direct_ret) {
            a64_b_lbl(c, cu->fast_ret_dispatch_lbl);
            prev_uncond = 1;
            break;
        }
        if (cu->thin_mat_lbl >= 0)
            a64_bl_lbl(c, cu->thin_mat_lbl);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int64_t)offsetof(TJitState, result));
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    } else {
        if (call_mode > 1) {
            if (argc == 0)
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_SP);
            else
                a64_sub_ri(c, 1, A64_X0, A64_TJIT_SP, (int64_t)(argc * 16u));
            a64_mov_ri32(c, A64_X1, (int32_t)argc);
            a64_mov_ri32(c, A64_X2, call_mode);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_borrowed_call_frame);
        }
        a64_mov_ri32(c, A64_X1, (int32_t)argc);
        a64_mov_ri32(c, A64_X2, is_m);
        a64_t2_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_call_tail, 1);
    }
    a64_mov_ri32(c, A64_X9, TJIT_EXIT_RETURN);
    a64_str32(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_b_lbl(c, cu->exit_return_clean_lbl);
    prev_uncond = 1;
    break;
}
case OP_call_constructor: {
    a64_t2_flush_vs(cu, pos);
    uint32_t argc = get_u16(bc + pos + 1);
    TJitCtorCache *cc = NULL;
    if (cu->prev_jc && cu->prev_jc->ctor_ic_cnt > 0 && jrt->ctor_pool) {
        TJitCtorCache *pool = (TJitCtorCache *)jrt->ctor_pool;
        for (uint32_t ci = 0; ci < cu->prev_jc->ctor_ic_cnt; ci++) {
            if (pool[cu->prev_jc->ctor_ic_base + ci].pc_off == pos) {
                cc = &pool[cu->prev_jc->ctor_ic_base + ci];
                break;
            }
        }
    }
    if (!cc) {
        if (!jrt->ctor_pool)
            jrt->ctor_pool = calloc(32768, sizeof(TJitCtorCache));
        if (jrt->ctor_pool && jrt->ctor_pool_next < 32768u && cu->jc->ctor_ic_cnt < 65535u) {
            uint32_t cidx = jrt->ctor_pool_next++;
            if (cu->jc->ctor_ic_cnt == 0)
                cu->jc->ctor_ic_base = cidx;
            cu->jc->ctor_ic_cnt++;
            cc = &((TJitCtorCache *)jrt->ctor_pool)[cidx];
            cc->pc_off = pos;
        }
    }
    {
        int32_t ctor_fb_lbl = tb_new_label(c);
        int32_t ctor_done_lbl = tb_new_label(c);
        tc_try_preseed_ctor_cache(ctx, bc, pos, argc, cu->live_var_refs,
                                  cu->live_var_refs ? (uint32_t)b->closure_var_count : 0u, cc);
        (void)a64_t2_try_emit_inline_bp_ctor(cu, cc, argc, ctor_done_lbl, ctor_fb_lbl);
        tb_bind_label(c, ctor_fb_lbl);
        uint8_t *dctor_stub = tjit_a64_ensure_direct_ctor_stub(jrt);
        if (dctor_stub) {
            a64_mov_ri32(c, A64_X1, (int32_t)argc);
            a64_mov_ri64(c, A64_X2, (uint64_t)(uintptr_t)cc);
            a64_mov_ri32(c, A64_X3, (int32_t)pos);
            a64_call_stub_ptr(c, jrt, dctor_stub);
            a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
        } else {
            a64_mov_ri32(c, A64_X1, (int32_t)argc);
            a64_mov_ri64(c, A64_X2, (uint64_t)(uintptr_t)cc);
            a64_t2_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_call_ctor, 1);
        }
        tb_bind_label(c, ctor_done_lbl);
    }
    break;
}

/* ---- Remaining Stack, Closure, Global, Object & Iterator Opcodes ---- */
case OP_drop:
if (cu->vs_depth > 0) {
    A64T2VSlot top = cu->vs[--cu->vs_depth];
    a64_t2_release_vslot_reg(cu, &top);
    break;
}
a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X8);
break;
case OP_dup:
/* Phase 5: O(1) Fixed-Width 4-Byte B-Instruction Dense Switch Jump Table + Outlier Tail! */
if (cu->sw_visited && !cu->sw_visited[pos] && next_pos + 2u < bc_len) {
    int32_t sw_vals[512];
    uint32_t sw_match_pcs[512];
    uint32_t sw_arm_pcs[512];
    uint32_t sw_n = 0;
    uint32_t cur_sw = pos;
    int sw_abort = 0;
    while (cur_sw + 3u < bc_len && sw_n < 512u && bc[cur_sw] == OP_dup) {
        uint32_t np_i = cur_sw + 1u;
        if ((cu->boundaries[np_i >> 3] & (1u << (np_i & 7u))) || cu->pc_labels[np_i] >= 0)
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
        uint32_t pif = peq + 1u;
        if (pif >= bc_len || bc[peq] != OP_strict_eq ||
            (cu->boundaries[peq >> 3] & (1u << (peq & 7u))) || cu->pc_labels[peq] >= 0 ||
            (cu->boundaries[pif >> 3] & (1u << (pif & 7u))) || cu->pc_labels[pif] >= 0)
            break;
        int ifop = bc[pif];
        if (ifop != OP_if_false8 && ifop != OP_if_false && ifop != OP_if_true8 &&
            ifop != OP_if_true)
            break;
        int32_t btgt = tc_branch_target(bc, pif, ifop);
        uint32_t after_if = pif + (uint32_t)tc_opcode_size(ifop);
        if (btgt < 0 || (uint32_t)btgt > bc_len || after_if > bc_len) {
            sw_abort = 1;
            break;
        }
        int is_if_true = (ifop == OP_if_true8 || ifop == OP_if_true);
        uint32_t match_pc = is_if_true ? (uint32_t)btgt : after_if;
        uint32_t next_test = is_if_true ? after_if : (uint32_t)btgt;
        if (match_pc >= bc_len || next_test <= pif || next_test > bc_len) {
            sw_abort = 1;
            break;
        }
        sw_arm_pcs[sw_n] = cur_sw;
        sw_vals[sw_n] = kimm;
        sw_match_pcs[sw_n] = match_pc;
        sw_n++;
        cur_sw = next_test;
        if (cur_sw == bc_len) {
            sw_abort = 1;
            break;
        }
    }
    if (!sw_abort && sw_n >= 3u && cur_sw < bc_len) {
        for (uint32_t si = 0; si < sw_n; si++)
            cu->sw_visited[sw_arm_pcs[si]] = 1;
        a64_t2_flush_vs(cu, pos);
        if (cu->pc_labels[cur_sw] < 0)
            cu->pc_labels[cur_sw] = tb_new_label(c);
        cu->boundaries[cur_sw >> 3] |= (uint8_t)(1u << (cur_sw & 7u));
        for (uint32_t si = 0; si < sw_n; si++) {
            uint32_t mp = sw_match_pcs[si];
            if (cu->pc_labels[mp] < 0)
                cu->pc_labels[mp] = tb_new_label(c);
            cu->boundaries[mp >> 3] |= (uint8_t)(1u << (mp & 7u));
        }
        int32_t def_lbl = a64_t2_get_branch_target_lbl(cu, cur_sw);
        int32_t not_i32 = tb_new_label(c), have_i32 = tb_new_label(c),
                after_sw_hdr = tb_new_label(c);

        /* Extract Int32 value of discriminant [X21 - 16] into W0 (handling exact-integer Float64!) */
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
        a64_cbnz_lbl(c, 0, A64_X1, not_i32);
        a64_b_lbl(c, have_i32);

        tb_bind_label(c, not_i32);
        a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_NE, def_lbl);
        a64_fmov_dx(c, A64_D0, A64_X0);
        a64_fcvtzs_xd32(c, A64_X0, A64_D0);
        a64_scvtf_dx32(c, A64_D1, A64_X0);
        a64_fcmp_dd(c, A64_D0, A64_D1);
        a64_b_cond_lbl(c, A64_CC_NE, def_lbl); /* catches NaN (Z=0), out-of-range & fractions */

        tb_bind_label(c, have_i32);
        int32_t best_lo = sw_vals[0], best_hi = sw_vals[0];
        uint32_t best_cnt = 0;
        for (uint32_t a = 0; a < sw_n; a++) {
            int32_t cand_lo = sw_vals[a], cand_hi = cand_lo;
            uint32_t cnt_in = 0;
            int64_t max_w = (sw_n >= 12u) ? 1023 : 255;
            for (uint32_t b2 = 0; b2 < sw_n; b2++) {
                int64_t diff = (int64_t)sw_vals[b2] - (int64_t)cand_lo;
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
                    slot_lbls[d] = a64_t2_get_branch_target_lbl(cu, sw_match_pcs[si]);
                }
            }
            if (best_lo == 0) {
                a64_mov_rr(c, 0, A64_X10, A64_X0);
            } else {
                a64_mov_ri32(c, A64_X11, best_lo);
                a64_sub_rr(c, 0, A64_X10, A64_X0, A64_X11);
            }
            a64_cmp_ri(c, 0, A64_X10, (int32_t)span);
            a64_b_cond_lbl(c, A64_CC_HI, out_lbl);
            a64_adr_lbl(c, A64_X9, jtab_lbl);
            a64_add_ext64(c, A64_X9, A64_X9, A64_X10, 2);
            a64_br(c, A64_X9);

            if (has_out) {
                tb_bind_label(c, out_lbl);
                for (uint32_t si = 0; si < sw_n; si++) {
                    int64_t d = (int64_t)sw_vals[si] - (int64_t)best_lo;
                    if (d < 0 || d > (int64_t)span) {
                        int dup_prev = 0;
                        for (uint32_t p0 = 0; p0 < si; p0++)
                            if (sw_vals[p0] == sw_vals[si])
                                dup_prev = 1;
                        if (!dup_prev) {
                            a64_cmp_ri(c, 0, A64_X0, sw_vals[si]);
                            a64_b_cond_lbl(c, A64_CC_EQ,
                                           a64_t2_get_branch_target_lbl(cu, sw_match_pcs[si]));
                        }
                    }
                }
                a64_b_lbl(c, def_lbl);
            }
            tb_bind_label(c, jtab_lbl);
            for (uint32_t s = 0; s <= span; s++)
                a64_b_lbl(c, slot_lbls[s]);
            tb_bind_label(c, after_sw_hdr);
        } else {
            for (uint32_t si = 0; si < sw_n; si++) {
                int dup_prev = 0;
                for (uint32_t p0 = 0; p0 < si; p0++)
                    if (sw_vals[p0] == sw_vals[si])
                        dup_prev = 1;
                if (!dup_prev) {
                    a64_cmp_ri(c, 0, A64_X0, sw_vals[si]);
                    a64_b_cond_lbl(c, A64_CC_EQ,
                                   a64_t2_get_branch_target_lbl(cu, sw_match_pcs[si]));
                }
            }
            a64_b_lbl(c, def_lbl);
            tb_bind_label(c, after_sw_hdr);
        }
        prev_uncond = 1;
        pos = next_pos;
        continue;
    }
}
if (cu->vs_depth > 0 && cu->vs_depth < A64_T2_VS_MAX) {
    A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
    if (top.kind == A64_VS_IMM_I32 || top.kind == A64_VS_IMM_TAG || top.kind == A64_VS_IMM_F64 ||
        top.kind == A64_VS_PIN_I32 || top.kind == A64_VS_PIN_F64 || top.kind == A64_VS_PIN_OBJ ||
        top.kind == A64_VS_BORROW) {
        cu->vs[cu->vs_depth++] = top;
        break;
    }
    if (top.kind == A64_VS_TMP_I32 || top.kind == A64_VS_TMP_BOOL) {
        uint8_t nr = a64_t2_alloc_tmp_gpr(cu, pos);
        a64_mov_rr(c, 0, nr, top.reg);
        a64_t2_push_tmp(cu, pos, top.kind, nr);
        break;
    }
    if (top.kind == A64_VS_TMP_F64) {
        uint8_t nd = a64_t2_alloc_tmp_fpr(cu, pos);
        a64_fmov_dd(c, nd, top.reg);
        a64_t2_push_tmp(cu, pos, A64_VS_TMP_F64, nd);
        break;
    }
}
a64_t2_flush_vs(cu, pos);
a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
break;
case OP_swap:
if (cu->vs_depth >= 2u) {
    A64T2VSlot tmp = cu->vs[cu->vs_depth - 1u];
    cu->vs[cu->vs_depth - 1u] = cu->vs[cu->vs_depth - 2u];
    cu->vs[cu->vs_depth - 2u] = tmp;
    break;
}
a64_t2_flush_vs(cu, pos);
a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
break;

case OP_insert3:
if (cu->vs_depth >= 3u && cu->vs_depth < A64_T2_VS_MAX) {
    A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
    A64T2VSlot dup_s = top;
    int ok_ins = 0;
    if (top.kind == A64_VS_TMP_F64 && (cu->used_fpr_mask & 0x3Fu) != 0x3Fu) {
        uint8_t dd = a64_t2_alloc_tmp_fpr(cu, pos);
        a64_fmov_dd(c, dd, top.reg);
        dup_s.reg = dd;
        ok_ins = 1;
    } else if (top.kind == A64_VS_TMP_I32 && (cu->used_gpr_mask & 0x3Fu) != 0x3Fu) {
        uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
        a64_mov_rr(c, 0, dr, top.reg);
        dup_s.reg = dr;
        ok_ins = 1;
    } else if (top.kind == A64_VS_PIN_F64 || top.kind == A64_VS_PIN_I32 ||
               top.kind == A64_VS_IMM_F64 || top.kind == A64_VS_IMM_I32) {
        ok_ins = 1;
    }
    if (ok_ins) {
        uint8_t d = cu->vs_depth;
        cu->vs[d] = cu->vs[d - 1u];
        cu->vs[d - 1u] = cu->vs[d - 2u];
        cu->vs[d - 2u] = cu->vs[d - 3u];
        cu->vs[d - 3u] = dup_s;
        cu->vs_depth++;
        break;
    }
}
a64_t2_flush_vs(cu, pos);
a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
break;

case OP_get_var_ref0:
case OP_get_var_ref1:
case OP_get_var_ref2:
case OP_get_var_ref3:
case OP_get_var_ref: {
    if (cu->vs_depth == 1u && a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[0]) &&
        next_pos + 1u < bc_len && cu->pc_labels[next_pos] < 0 &&
        !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u)))) {
        uint8_t cop = bc[next_pos];
        uint32_t bpos = next_pos + 1u;
        if ((cop == OP_lt || cop == OP_lte || cop == OP_gt || cop == OP_gte) && bpos < bc_len &&
            cu->pc_labels[bpos] < 0 && !(cu->boundaries[bpos >> 3] & (1u << (bpos & 7u))) &&
            (bc[bpos] == OP_if_false8 || bc[bpos] == OP_if_false || bc[bpos] == OP_if_true8 ||
             bc[bpos] == OP_if_true)) {
            uint32_t vri =
                (op == OP_get_var_ref) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_get_var_ref0);
            uint8_t bop = bc[bpos];
            int is_false = (bop == OP_if_false8 || bop == OP_if_false);
            uint32_t tgt = (uint32_t)tc_branch_target(bc, bpos, bop);
            int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, tgt);
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int32_t vr_f64 = tb_new_label(c), vr_done = tb_new_label(c);
            A64T2VSlot lhs = cu->vs[0];
            int lr = a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X10, A64_X11, deopt_lbl);
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
            a64_ldr64(c, A64_X9, A64_X9, (int64_t)(vri * 8u));
            a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_X9, 0);
            a64_cbnz_lbl(c, 0, A64_X9, vr_f64);
            a64_cmp_rr(c, 0, lr, A64_X8);
            uint8_t icc = (cop == OP_lt)    ? A64_CC_LT
                          : (cop == OP_lte) ? A64_CC_LE
                          : (cop == OP_gt)  ? A64_CC_GT
                                            : A64_CC_GE;
            a64_b_cond_lbl(c, is_false ? (uint8_t)(icc ^ 1u) : icc, br_lbl);
            a64_b_lbl(c, vr_done);
            tb_bind_label(c, vr_f64);
            a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
            a64_scvtf_dx32(c, A64_D0, lr);
            a64_fmov_dx(c, A64_D1, A64_X8);
            a64_fcmp_dd(c, A64_D0, A64_D1);
            uint8_t fcc = (cop == OP_lt)    ? A64_CC_MI
                          : (cop == OP_lte) ? A64_CC_LS
                          : (cop == OP_gt)  ? A64_CC_GT
                                            : A64_CC_GE;
            a64_b_cond_lbl(c, is_false ? (uint8_t)(fcc ^ 1u) : fcc, br_lbl);
            tb_bind_label(c, vr_done);
            a64_t2_release_vslot_reg(cu, &lhs);
            cu->vs_depth = 0;
            pos = bpos + ((bop == OP_if_false8 || bop == OP_if_true8) ? 2u : 5u);
            continue;
        }
    }
    goto a64_t2_default_op;
}
