/* QuickJS-Turbo AArch64 Tier-2 Pass-1 Opcode Fragment: Stack, Slots, ALU & Branches */
case OP_push_i32:
a64_t2_push_imm_i32(cu, pos, (int32_t)get_u32(bc + pos + 1));
break;
case OP_push_bigint_i32:
a64_t2_push_imm_tag(cu, pos, JS_TAG_SHORT_BIG_INT, (uint32_t)get_u32(bc + pos + 1));
break;
case OP_undefined:
a64_t2_push_imm_tag(cu, pos, JS_TAG_UNDEFINED, 0);
break;
case OP_null:
a64_t2_push_imm_tag(cu, pos, JS_TAG_NULL, 0);
break;
case OP_push_false:
a64_t2_push_imm_tag(cu, pos, JS_TAG_BOOL, 0);
break;
case OP_push_true:
a64_t2_push_imm_tag(cu, pos, JS_TAG_BOOL, 1);
break;
case OP_push_const8:
case OP_push_const: {
    uint32_t cidx = (op == OP_push_const8) ? bc[pos + 1] : get_u32(bc + pos + 1);
    if (b->cpool && cidx < (uint32_t)b->cpool_count) {
        JSValue cv = b->cpool[cidx];
        int32_t ctag = JS_VALUE_GET_TAG(cv);
        if (ctag == JS_TAG_INT) {
            a64_t2_push_imm_i32(cu, pos, JS_VALUE_GET_INT(cv));
            break;
        }
        if (ctag == JS_TAG_FLOAT64) {
            /* Check LICM-2 hoisted Float64 constant register first! */
            if (cu->cur_lp1 > 0) {
                const A64T2LoopPlan *lp = &cu->loops[cu->cur_lp1 - 1u];
                int found_fpr = -1;
                for (uint8_t fi = 0; fi < lp->nfconsts; fi++) {
                    if (lp->fconsts[fi].cidx == cidx) {
                        found_fpr = lp->fconsts[fi].fpr;
                        break;
                    }
                }
                if (found_fpr >= 0) {
                    a64_t2_prepare_push(cu, pos);
                    A64T2VSlot *v = &cu->vs[cu->vs_depth++];
                    memset(v, 0, sizeof(*v));
                    v->kind = A64_VS_PIN_F64;
                    v->reg = (uint8_t)found_fpr;
                    v->sid = 0xFFu;
                    break;
                }
            }
            a64_t2_push_imm_tag(cu, pos, JS_TAG_FLOAT64, cv.u.uint64);
            break;
        }
        if (!JS_VALUE_HAS_REF_COUNT(cv)) {
            a64_t2_push_imm_tag(cu, pos, ctag, cv.u.uint64);
            break;
        }
    }
    a64_t2_flush_vs(cu, pos);
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, (int32_t)(cidx * 16u));
    if (!(cu->borrow_push_pcs && cu->borrow_push_pcs[pos]))
        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    break;
}
case OP_push_empty_string: {
    a64_t2_flush_vs(cu, pos);
    void *es = ctx->rt->atom_array[JS_ATOM_empty_string];
    a64_mov_ri64(c, A64_X0, (uint64_t)(uintptr_t)es);
    if (!(cu->borrow_push_pcs && cu->borrow_push_pcs[pos])) {
        a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X8, A64_X8, 1);
        a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
    }
    a64_mov_ri64(c, A64_X1, (uint64_t)(int64_t)JS_TAG_STRING);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    break;
}
case OP_push_atom_value: {
    a64_t2_flush_vs(cu, pos);
    uint32_t atom = get_u32(bc + pos + 1);
    if (next_pos < bc_len && cu->pc_labels[next_pos] < 0 &&
        (bc[next_pos] == OP_get_array_el || bc[next_pos] == OP_get_array_el2) &&
        tc_atom_can_lower_bracket_to_field(ctx, atom)) {
        int is_f2 = (bc[next_pos] == OP_get_array_el2);
        TJitBracketICSite *bric = tjit_alloc_bric_site(jrt, atom);
        uint8_t *pg_stub = bric ? tjit_a64_ensure_poly_get_stub(jrt) : NULL;
        if (bric && pg_stub) {
            const int64_t ht_p1 = (int64_t)(offsetof(JSShape, hash_table) >> 2) + 1;
            int32_t b_call = tb_new_label(c), b_done = tb_new_label(c);
            int32_t b_slow = a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos + 1u,
                                             b_done, (void *)(uintptr_t)tjit_slow_get_field, atom,
                                             (uint32_t)is_f2 | 2u, NULL);
            a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, b_slow);
            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_LE, b_slow);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)bric);
            a64_ldrb(c, A64_X4, A64_X8, (int64_t)tjit_bf_layout()->obj_exotic_off);
            a64_mov_ri32(c, A64_X5, tjit_bf_layout()->obj_exotic_mask);
            a64_tst_rr(c, 0, A64_X4, A64_X5);
            a64_b_cond_lbl(c, A64_CC_NE, b_call);
            a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(TJitBracketICSite, own_slot));
            a64_ldr32(c, A64_X13, A64_X10, (int64_t)offsetof(JSShape, prop_count));
            a64_cmp_rr(c, 0, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_HS, b_call);
            a64_ldr32(c, A64_X13, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
            a64_add_rr(c, 1, A64_X13, A64_X13, A64_X12);
            a64_add_rr(c, 1, A64_X13, A64_X13, A64_X12);
            a64_add_ri(c, 1, A64_X13, A64_X13, ht_p1);
            a64_add_ext64(c, A64_X13, A64_X10, A64_X13, 2);
            a64_ldr32(c, A64_X14, A64_X13, 4);
            a64_mov_ri32(c, A64_X3, (int32_t)atom);
            a64_cmp_rr(c, 0, A64_X14, A64_X3);
            a64_b_cond_lbl(c, A64_CC_NE, b_call);
            a64_ldr32(c, A64_X14, A64_X13, 0);
            a64_lsr_ri(c, 0, A64_X14, A64_X14, 26);
            a64_mov_ri32(c, A64_X15, JS_PROP_TMASK);
            a64_tst_rr(c, 0, A64_X14, A64_X15);
            a64_b_cond_lbl(c, A64_CC_NE, b_slow);
            a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X13, 0);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X14);
            if (is_f2) {
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            } else {
                a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
                a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            }
            a64_b_lbl(c, b_done);

            tb_bind_label(c, b_call);
            a64_mov_ri32(c, A64_X3, (int32_t)atom);
            a64_mov_ri32(c, A64_X4, is_f2);
            a64_add_ri(c, 1, A64_X11, A64_X11, 1);
            a64_call_stub_ptr(c, jrt, pg_stub);
            a64_cbnz_lbl(c, 0, A64_X0, b_slow);
            tb_bind_label(c, b_done);
            next_pos += 1u;
            break;
        }
    }
    if (!__JS_AtomIsTaggedInt(atom) && atom < (uint32_t)ctx->rt->atom_size &&
        ctx->rt->atom_array[atom] != NULL) {
        JSAtomStruct *aptr = ctx->rt->atom_array[atom];
        int32_t atag = (aptr->atom_type == JS_ATOM_TYPE_STRING) ? JS_TAG_STRING : JS_TAG_SYMBOL;
        a64_mov_ri64(c, A64_X0, (uint64_t)(uintptr_t)aptr);
        a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X8, A64_X8, 1);
        a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
        a64_mov_ri64(c, A64_X1, (uint64_t)(int64_t)atag);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        break;
    }
    a64_mov_ri32(c, A64_X1, (int32_t)atom);
    a64_t2_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_push_atom_value, 1);
    break;
}
case OP_push_this: {
    if (cu->cur_lp1 > 0 && cu->loops[cu->cur_lp1 - 1u].pure_i32_arr) {
        if (!b->is_strict_mode) {
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
            a64_cmn_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
        }
        a64_t2_prepare_push(cu, pos);
        A64T2VSlot *v = &cu->vs[cu->vs_depth++];
        memset(v, 0, sizeof(*v));
        v->kind = A64_VS_BORROW_THIS;
        v->sid = 0xFFu;
        break;
    }
    a64_t2_flush_vs(cu, pos);
    if (b->is_strict_mode) {
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
        if (!(cu->borrow_push_pcs && cu->borrow_push_pcs[pos]))
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    } else {
        int32_t cont_lbl = tb_new_label(c);
        int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                           (void *)(uintptr_t)tjit_slow_push_this, 0, 0, NULL);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
        a64_cmn_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X8, A64_X8, 1);
        a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        tb_bind_label(c, cont_lbl);
    }
    break;
}

/* ---- Locals & Arguments (0-Insn Pinned Register Push / Direct Register Update!) ---- */
case OP_get_loc0_loc1: {
    for (uint32_t idx = 0; idx < 2u; idx++) {
        const A64T2PinSlot *ps = a64_t2_find_pin(cu, 0, idx);
        if (ps) {
            a64_t2_prepare_push(cu, pos);
            A64T2VSlot *v = &cu->vs[cu->vs_depth++];
            memset(v, 0, sizeof(*v));
            v->kind = (ps->kind == A64_PIN_F64)   ? A64_VS_PIN_F64
                      : (ps->kind == A64_PIN_OBJ) ? A64_VS_PIN_OBJ
                                                  : A64_VS_PIN_I32;
            v->reg = ps->reg;
            v->sid = ps->sid;
            v->is_arg = 0;
            v->idx = (uint16_t)idx;
        } else if (cu->slot_ok & (1u << idx)) {
            a64_t2_prepare_push(cu, pos);
            A64T2VSlot *v = &cu->vs[cu->vs_depth++];
            memset(v, 0, sizeof(*v));
            v->kind = A64_VS_BORROW;
            v->sid = (uint8_t)idx;
            v->is_arg = 0;
            v->idx = (uint16_t)idx;
        } else {
            a64_t2_flush_vs(cu, pos);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, (int32_t)(idx * 16u));
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        }
    }
    break;
}
case OP_get_loc0:
case OP_get_loc1:
case OP_get_loc2:
case OP_get_loc3:
case OP_get_loc8:
case OP_get_loc:
case OP_get_arg0:
case OP_get_arg1:
case OP_get_arg2:
case OP_get_arg3:
case OP_get_arg: {
    int sk_k = 0, is_a = 0;
    uint32_t idx = 0;
    a64_t2_decode_slot_op(bc, pos, &sk_k, &is_a, &idx);
    const A64T2PinSlot *ps = a64_t2_find_pin(cu, is_a, idx);

    if (a64_t2_is_self_callee_push_pc(cu, pos)) {
        a64_t2_flush_vs(cu, pos);
        if (ps) {
            if (ps->kind == A64_PIN_F64) {
                a64_fmov_xd(c, A64_X0, ps->reg);
                a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
            } else if (ps->kind == A64_PIN_OBJ) {
                a64_mov_rr(c, 1, A64_X0, ps->reg);
                a64_mov_ri64(c, A64_X1, JS_TAG_OBJECT);
            } else {
                a64_sxtw(c, A64_X0, ps->reg);
                a64_movz(c, 1, A64_X1, 0, 0);
            }
        } else {
            int breg = is_a ? A64_TJIT_ARG : A64_TJIT_LOC;
            a64_ldp_jsval(c, A64_X0, A64_X1, breg, (int32_t)(idx * 16u));
        }
        a64_t2_emit_self_callee_push_x0_x1(cu);
        break;
    }
    if (cu->borrow_push_pcs && cu->borrow_push_pcs[pos]) {
        a64_t2_flush_vs(cu, pos);
        if (ps) {
            if (ps->kind == A64_PIN_F64) {
                a64_fmov_xd(c, A64_X0, ps->reg);
                a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            } else if (ps->kind == A64_PIN_OBJ) {
                a64_mov_ri64(c, A64_X1, JS_TAG_OBJECT);
                a64_stp_jsval(c, ps->reg, A64_X1, A64_TJIT_SP, 0);
            } else {
                a64_sxtw(c, A64_X0, ps->reg);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
            }
        } else {
            int breg = is_a ? A64_TJIT_ARG : A64_TJIT_LOC;
            a64_ldp_jsval(c, A64_X0, A64_X1, breg, (int32_t)(idx * 16u));
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        }
        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        break;
    }
    if (ps) {
        a64_t2_prepare_push(cu, pos);
        A64T2VSlot *v = &cu->vs[cu->vs_depth++];
        memset(v, 0, sizeof(*v));
        v->kind = (ps->kind == A64_PIN_F64)   ? A64_VS_PIN_F64
                  : (ps->kind == A64_PIN_OBJ) ? A64_VS_PIN_OBJ
                                              : A64_VS_PIN_I32;
        v->reg = ps->reg;
        v->sid = ps->sid;
        v->is_arg = (uint8_t)is_a;
        v->idx = (uint16_t)idx;
        break;
    }
    uint32_t sid = is_a ? (8u + idx) : idx;
    if (idx < 8u && (cu->slot_ok & (1u << sid))) {
        a64_t2_prepare_push(cu, pos);
        A64T2VSlot *v = &cu->vs[cu->vs_depth++];
        memset(v, 0, sizeof(*v));
        v->kind = A64_VS_BORROW;
        v->sid = (uint8_t)sid;
        v->is_arg = (uint8_t)is_a;
        v->idx = (uint16_t)idx;
        break;
    }
    a64_t2_flush_vs(cu, pos);
    int breg = is_a ? A64_TJIT_ARG : A64_TJIT_LOC;
    a64_ldp_jsval(c, A64_X0, A64_X1, breg, (int32_t)(idx * 16u));
    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    break;
}

case OP_put_loc0:
case OP_put_loc1:
case OP_put_loc2:
case OP_put_loc3:
case OP_put_loc8:
case OP_put_loc:
case OP_put_arg0:
case OP_put_arg1:
case OP_put_arg2:
case OP_put_arg3:
case OP_put_arg:
case OP_set_loc0:
case OP_set_loc1:
case OP_set_loc2:
case OP_set_loc3:
case OP_set_loc8:
case OP_set_loc:
case OP_set_arg0:
case OP_set_arg1:
case OP_set_arg2:
case OP_set_arg3:
case OP_set_arg: {
    int sk_k = 0, is_a = 0;
    uint32_t idx = 0;
    a64_t2_decode_slot_op(bc, pos, &sk_k, &is_a, &idx);
    int is_set = (sk_k == 2);
    const A64T2PinSlot *ps = a64_t2_find_pin(cu, is_a, idx);
    int breg = is_a ? A64_TJIT_ARG : A64_TJIT_LOC;
    int32_t disp = (int32_t)(idx * 16u);

    if (ps && cu->vs_depth >= 1u) {
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        if (ps->kind == A64_PIN_I32 && a64_t2_vs_is_i32_spec(cu, pos, &top)) {
            int32_t deopt_lbl = a64_t2_vs_is_i32_kt(cu, pos, &top) ? -1 : a64_t2_add_deopt(cu, pos);
            int src_r = a64_t2_load_vs_i32_spec(cu, pos, c, &top, A64_X11, A64_X9, deopt_lbl);
            if (src_r != A64_X11)
                a64_mov_rr(c, 0, A64_X11, src_r);
            /* Pop top first (unless is_set), detach any deeper references to (is_arg, idx) */
            cu->vs_depth--;
            a64_t2_release_vslot_reg(cu, &top);
            if (cu->vs_depth > 0)
                a64_t2_detach_slot(cu, pos, is_a, idx);
            a64_mov_rr(c, 0, ps->reg, A64_X11);
            if (ps->write_through)
                a64_stp_jsval(c, ps->reg, A64_XZR, breg, disp);
            if (is_set) {
                a64_t2_prepare_push(cu, pos);
                A64T2VSlot *nv = &cu->vs[cu->vs_depth++];
                memset(nv, 0, sizeof(*nv));
                nv->kind = A64_VS_PIN_I32;
                nv->reg = ps->reg;
                nv->sid = ps->sid;
                nv->is_arg = (uint8_t)is_a;
                nv->idx = (uint16_t)idx;
            }
            break;
        }
        if (ps->kind == A64_PIN_F64 && a64_t2_vs_is_num(&top)) {
            cu->vs_depth--;
            int src_d = a64_t2_load_vs_f64_reg(c, &top, A64_D0, A64_X8);
            a64_fmov_dd(c, A64_D0, src_d);
            a64_t2_release_vslot_reg(cu, &top);
            if (cu->vs_depth > 0)
                a64_t2_detach_slot(cu, pos, is_a, idx);
            a64_fmov_dd(c, ps->reg, A64_D0);
            if (ps->write_through) {
                a64_fmov_xd(c, A64_X8, ps->reg);
                a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
            }
            if (is_set) {
                a64_t2_prepare_push(cu, pos);
                A64T2VSlot *nv = &cu->vs[cu->vs_depth++];
                memset(nv, 0, sizeof(*nv));
                nv->kind = A64_VS_PIN_F64;
                nv->reg = ps->reg;
                nv->sid = ps->sid;
                nv->is_arg = (uint8_t)is_a;
                nv->idx = (uint16_t)idx;
            }
            break;
        }
    }
    /* If pinned I32/F64 slot receives a runtime-boxed value (e.g., from array/field load), guard & unbox! */
    if (ps && (ps->kind == A64_PIN_I32 || ps->kind == A64_PIN_F64)) {
        a64_t2_flush_vs(cu, pos);
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
        if (ps->kind == A64_PIN_I32) {
            a64_cbnz_lbl(c, 0, A64_X9, deopt_lbl);
            a64_mov_rr(c, 0, ps->reg, A64_X8);
            if (ps->write_through)
                a64_stp_jsval(c, ps->reg, A64_XZR, breg, disp);
        } else {
            int32_t is_f = tb_new_label(c), ok_f = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, is_f);
            a64_cbnz_lbl(c, 0, A64_X9, deopt_lbl);
            a64_scvtf_dx32(c, ps->reg, A64_X8);
            a64_b_lbl(c, ok_f);
            tb_bind_label(c, is_f);
            a64_fmov_dx(c, ps->reg, A64_X8);
            tb_bind_label(c, ok_f);
            if (ps->write_through) {
                a64_fmov_xd(c, A64_X8, ps->reg);
                a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
            }
        }
        if (!is_set)
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        break;
    }

    /* Non-pinned slot store: elide old_val refcount check when sound_kt proves old value is non-ref! */
    uint32_t sid = is_a ? (8u + idx) : idx;
    int old_nonref = (idx < 8u) && (cu->slot_ok & (1u << sid)) &&
                     a64_t2_kt_is_nonref(cu->sound_kt[(size_t)pos * 16u + sid]);
    if (old_nonref && cu->vs_depth >= 1u) {
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        if (a64_t2_vs_is_i32(&top) || a64_t2_vs_is_f64(&top) || top.kind == A64_VS_TMP_BOOL) {
            cu->vs_depth--;
            if (cu->vs_depth > 0)
                a64_t2_detach_slot(cu, pos, is_a, idx);
            if (a64_t2_vs_is_i32(&top)) {
                int sr = a64_t2_load_vs_i32_reg(c, &top, A64_X8);
                a64_mov_rr(c, 0, A64_X8, sr);
                a64_stp_jsval(c, A64_X8, A64_XZR, breg, disp);
            } else if (top.kind == A64_VS_TMP_BOOL) {
                a64_mov_rr(c, 0, A64_X8, top.reg);
                a64_mov_ri64(c, A64_X9, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
            } else {
                int sd = a64_t2_load_vs_f64_reg(c, &top, A64_D0, A64_X8);
                a64_fmov_xd(c, A64_X8, sd);
                a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
            }
            if (is_set)
                cu->vs[cu->vs_depth++] = top;
            else
                a64_t2_release_vslot_reg(cu, &top);
            break;
        }
    }
    if (!old_nonref && cu->vs_depth >= 1u && cu->cur_lp1 > 0 &&
        (cu->loops[cu->cur_lp1 - 1u].pure_i32_arr || cu->loops[cu->cur_lp1 - 1u].pure_f64_arr) &&
        (a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u]) ||
         (cu->loops[cu->cur_lp1 - 1u].pure_f64_arr &&
          a64_t2_vs_is_f64(&cu->vs[cu->vs_depth - 1u])))) {
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        a64_ldp_jsval(c, A64_X8, A64_X9, breg, disp);
        a64_cmn_ri(c, 0, A64_X9, 9);
        a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
        cu->vs_depth--;
        if (a64_t2_vs_is_i32(&top)) {
            int sr = a64_t2_load_vs_i32_reg(c, &top, A64_X11);
            if (sr != A64_X11)
                a64_mov_rr(c, 0, A64_X11, sr);
            if (cu->vs_depth > 0)
                a64_t2_detach_slot(cu, pos, is_a, idx);
            a64_mov_rr(c, 0, A64_X8, A64_X11);
            a64_stp_jsval(c, A64_X8, A64_XZR, breg, disp);
        } else {
            int sd = a64_t2_load_vs_f64_reg(c, &top, A64_D0, A64_X11);
            if (sd != A64_D0)
                a64_fmov_dd(c, A64_D0, sd);
            if (cu->vs_depth > 0)
                a64_t2_detach_slot(cu, pos, is_a, idx);
            a64_fmov_xd(c, A64_X8, A64_D0);
            a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
        }
        if (is_set)
            cu->vs[cu->vs_depth++] = top;
        else
            a64_t2_release_vslot_reg(cu, &top);
        break;
    }

    a64_t2_flush_vs(cu, pos);
    if (is_set) {
        a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
        a64_emit_jsval_dup_inline(c, A64_X8, A64_X9, A64_X10);
        if (!old_nonref)
            a64_ldp_jsval(c, A64_X0, A64_X1, breg, disp);
        a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
        if (!old_nonref)
            a64_t2_emit_free_loc_jsval(cu, pos, next_pos, is_a, A64_X0, A64_X1, A64_X10);
    } else {
        a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
        if (!old_nonref)
            a64_ldp_jsval(c, A64_X0, A64_X1, breg, disp);
        a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        if (!old_nonref)
            a64_t2_emit_free_loc_jsval(cu, pos, next_pos, is_a, A64_X0, A64_X1, A64_X10);
    }
    break;
}

case OP_inc_loc:
case OP_dec_loc: {
    uint32_t idx = bc[pos + 1];
    int is_dec = (op == OP_dec_loc);
    const A64T2PinSlot *ps = a64_t2_find_pin(cu, 0, idx);
    if (ps && ps->kind == A64_PIN_I32) {
        if (cu->vs_depth > 0)
            a64_t2_detach_slot(cu, pos, 0, idx);
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        if (is_dec)
            a64_subs_ri32(c, A64_X8, ps->reg, 1);
        else
            a64_adds_ri32(c, A64_X8, ps->reg, 1);
        a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
        a64_mov_rr(c, 0, ps->reg, A64_X8);
        if (ps->write_through)
            a64_stp_jsval(c, ps->reg, A64_XZR, A64_TJIT_LOC, (int32_t)(idx * 16u));
        break;
    }
    a64_t2_flush_vs(cu, pos);
    int32_t disp = (int32_t)(idx * 16u);
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl =
        a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                        (void *)(uintptr_t)tjit_slow_inc_dec_loc, idx, (uint32_t)is_dec, NULL);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, disp);
    a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
    if (is_dec)
        a64_subs_ri32(c, A64_X0, A64_X0, 1);
    else
        a64_adds_ri32(c, A64_X0, A64_X0, 1);
    a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
    a64_str64(c, A64_X0, A64_TJIT_LOC, disp);
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_add_loc: {
    uint32_t idx = bc[pos + 1];
    const A64T2PinSlot *ps = a64_t2_find_pin(cu, 0, idx);
    if (ps && ps->kind == A64_PIN_I32 && cu->vs_depth >= 1u &&
        a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u])) {
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        A64T2VSlot rhs = cu->vs[cu->vs_depth - 1u];
        if (rhs.kind == A64_VS_IMM_I32 && rhs.imm32 >= 0 && rhs.imm32 <= 4095) {
            a64_adds_ri32(c, A64_X8, ps->reg, rhs.imm32);
        } else {
            int rr = a64_t2_load_vs_i32_reg(c, &rhs, A64_X9);
            a64_adds_rr32(c, A64_X8, ps->reg, rr);
        }
        a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
        cu->vs_depth--;
        a64_t2_release_vslot_reg(cu, &rhs);
        if (cu->vs_depth > 0)
            a64_t2_detach_slot(cu, pos, 0, idx);
        a64_mov_rr(c, 0, ps->reg, A64_X8);
        if (ps->write_through)
            a64_stp_jsval(c, ps->reg, A64_XZR, A64_TJIT_LOC, (int32_t)(idx * 16u));
        break;
    }
    if (ps && ps->kind == A64_PIN_F64 && cu->vs_depth >= 1u &&
        a64_t2_vs_is_num(&cu->vs[cu->vs_depth - 1u])) {
        A64T2VSlot rhs = cu->vs[cu->vs_depth - 1u];
        int rd = a64_t2_load_vs_f64_reg(c, &rhs, A64_D0, A64_X8);
        a64_fadd_d(c, A64_D0, ps->reg, rd);
        cu->vs_depth--;
        a64_t2_release_vslot_reg(cu, &rhs);
        if (cu->vs_depth > 0)
            a64_t2_detach_slot(cu, pos, 0, idx);
        a64_fmov_dd(c, ps->reg, A64_D0);
        if (ps->write_through) {
            a64_fmov_xd(c, A64_X8, ps->reg);
            a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_LOC, (int32_t)(idx * 16u));
        }
        break;
    }
    if (ps) {
        /* Boxed RHS feeding pinned I32/F64 slot */
        a64_t2_flush_vs(cu, pos);
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
        if (ps->kind == A64_PIN_I32) {
            a64_cbnz_lbl(c, 0, A64_X9, deopt_lbl);
            a64_adds_rr32(c, A64_X8, ps->reg, A64_X8);
            a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
            a64_mov_rr(c, 0, ps->reg, A64_X8);
            if (ps->write_through)
                a64_stp_jsval(c, ps->reg, A64_XZR, A64_TJIT_LOC, (int32_t)(idx * 16u));
        } else {
            int32_t is_f = tb_new_label(c), do_f = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, is_f);
            a64_cbnz_lbl(c, 0, A64_X9, deopt_lbl);
            a64_scvtf_dx32(c, A64_D0, A64_X8);
            a64_b_lbl(c, do_f);
            tb_bind_label(c, is_f);
            a64_fmov_dx(c, A64_D0, A64_X8);
            tb_bind_label(c, do_f);
            a64_fadd_d(c, ps->reg, ps->reg, A64_D0);
            if (ps->write_through) {
                a64_fmov_xd(c, A64_X8, ps->reg);
                a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_LOC, (int32_t)(idx * 16u));
            }
        }
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        break;
    }
    a64_t2_flush_vs(cu, pos);
    int32_t disp = (int32_t)(idx * 16u);
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_add_loc, idx, 0, NULL);
    a64_ldp_jsval(c, A64_X0, A64_X8, A64_TJIT_LOC, disp);
    a64_ldp_jsval(c, A64_X1, A64_X9, A64_TJIT_SP, -16);
    {
        int32_t bw_go = tb_new_label(c);
        int32_t try_sbi = tb_new_label(c);
        a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
        a64_cbz_lbl(c, 0, A64_X10, bw_go);
        a64_b_lbl(c, try_sbi);
        tb_bind_label(c, try_sbi);
        a64_cmp_ri(c, 0, A64_X8, JS_TAG_SHORT_BIG_INT);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_cmp_ri(c, 0, A64_X9, JS_TAG_SHORT_BIG_INT);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_adds_rr32(c, A64_X0, A64_X0, A64_X1);
        a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
        a64_mov_rr(c, 0, A64_X0, A64_X0);
        a64_str64(c, A64_X0, A64_TJIT_LOC, disp);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        a64_b_lbl(c, cont_lbl);
        tb_bind_label(c, bw_go);
    }
    a64_adds_rr32(c, A64_X0, A64_X0, A64_X1);
    a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
    a64_str64(c, A64_X0, A64_TJIT_LOC, disp);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    tb_bind_label(c, cont_lbl);
    break;
}

/* ---- Type-Specialized Unboxed Int32 & Float64 Binary Arithmetic & Bitwise ALU ---- */
case OP_add:
case OP_sub:
case OP_mul:
case OP_div:
case OP_mod:
case OP_and:
case OP_or:
case OP_xor:
case OP_shl:
case OP_sar:
case OP_shr: {
    if (cu->vs_depth >= 2u) {
        A64T2VSlot lhs = cu->vs[cu->vs_depth - 2u];
        A64T2VSlot rhs = cu->vs[cu->vs_depth - 1u];

        /* 1) Unboxed Int32 x Int32 Fast Path (including sound KT_INT & pure_i32_arr BORROW!) */
        if (a64_t2_vs_is_i32_spec(cu, pos, &lhs) && a64_t2_vs_is_i32_spec(cu, pos, &rhs) &&
            op != OP_div && (cu->used_gpr_mask & 0x3Fu) != 0x3Fu) {
            if (op == OP_add || op == OP_sub) {
                int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
                int lr = a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
                if (rhs.kind == A64_VS_IMM_I32 && rhs.imm32 >= 0 && rhs.imm32 <= 4095) {
                    if (op == OP_add)
                        a64_adds_ri32(c, A64_X10, lr, rhs.imm32);
                    else
                        a64_subs_ri32(c, A64_X10, lr, rhs.imm32);
                } else {
                    int rr = a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
                    if (op == OP_add)
                        a64_adds_rr32(c, A64_X10, lr, rr);
                    else
                        a64_subs_rr32(c, A64_X10, lr, rr);
                }
                a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
                a64_t2_release_vslot_reg(cu, &lhs);
                a64_t2_release_vslot_reg(cu, &rhs);
                cu->vs_depth -= 2u;
                uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
                a64_mov_rr(c, 0, dr, A64_X10);
                a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
                break;
            }
            if (op == OP_mul) {
                if (lhs.kind == A64_VS_IMM_I32 && rhs.kind == A64_VS_IMM_I32) {
                    int64_t prod = (int64_t)lhs.imm32 * (int64_t)rhs.imm32;
                    if ((lhs.imm32 != 0 || rhs.imm32 >= 0) && (rhs.imm32 != 0 || lhs.imm32 >= 0) &&
                        prod >= INT32_MIN && prod <= INT32_MAX) {
                        cu->vs_depth -= 2u;
                        a64_t2_push_imm_i32(cu, pos, (int32_t)prod);
                        break;
                    }
                }
                int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
                int32_t ok_mul = tb_new_label(c);
                int lr = a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
                int rr = a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
                a64_smull_rr(c, A64_X10, lr, rr);
                a64_cmp_sxtw(c, A64_X10, A64_X10);
                a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
                a64_cbnz_lbl(c, 0, A64_X10, ok_mul);
                a64_orr_rr(c, 0, A64_X11, lr, rr);
                a64_cmp_ri(c, 0, A64_X11, 0);
                a64_b_cond_lbl(c, A64_CC_LT, deopt_lbl); /* 0 * (-x) -> -0.0 deopt */
                tb_bind_label(c, ok_mul);
                a64_t2_release_vslot_reg(cu, &lhs);
                a64_t2_release_vslot_reg(cu, &rhs);
                cu->vs_depth -= 2u;
                uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
                a64_mov_rr(c, 0, dr, A64_X10);
                a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
                break;
            }
            if (op == OP_mod) {
                int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
                int lr = a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
                int rr = a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
                a64_cmp_ri(c, 0, lr, 0);
                a64_b_cond_lbl(c, A64_CC_LT, deopt_lbl);
                a64_cmp_ri(c, 0, rr, 0);
                a64_b_cond_lbl(c, A64_CC_LE, deopt_lbl);
                a64_udiv_rr32(c, A64_X10, lr, rr);
                a64_msub(c, 0, A64_X10, A64_X10, rr, lr);
                a64_t2_release_vslot_reg(cu, &lhs);
                a64_t2_release_vslot_reg(cu, &rhs);
                cu->vs_depth -= 2u;
                uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
                a64_mov_rr(c, 0, dr, A64_X10);
                a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
                break;
            }
            if (op == OP_and || op == OP_or || op == OP_xor || op == OP_shl || op == OP_sar ||
                (op == OP_shr && rhs.kind == A64_VS_IMM_I32 && (rhs.imm32 & 31) != 0)) {
                int need_d =
                    !a64_t2_vs_is_i32_kt(cu, pos, &lhs) || !a64_t2_vs_is_i32_kt(cu, pos, &rhs);
                int32_t deopt_lbl = need_d ? a64_t2_add_deopt(cu, pos) : -1;
                int lr = a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
                if ((op == OP_shl || op == OP_sar || op == OP_shr) && rhs.kind == A64_VS_IMM_I32) {
                    int sh = rhs.imm32 & 31;
                    if (op == OP_shl)
                        a64_lsl_ri(c, 0, A64_X10, lr, sh);
                    else if (op == OP_sar)
                        a64_asr_ri(c, 0, A64_X10, lr, sh);
                    else
                        a64_lsr_ri(c, 0, A64_X10, lr, sh);
                } else {
                    int rr = a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
                    if (op == OP_and)
                        a64_and_rr(c, 0, A64_X10, lr, rr);
                    else if (op == OP_or)
                        a64_orr_rr(c, 0, A64_X10, lr, rr);
                    else if (op == OP_xor)
                        a64_eor_rr(c, 0, A64_X10, lr, rr);
                    else if (op == OP_shl)
                        a64_lslv_rr(c, 0, A64_X10, lr, rr);
                    else
                        a64_asrv_rr(c, 0, A64_X10, lr, rr);
                }
                a64_t2_release_vslot_reg(cu, &lhs);
                a64_t2_release_vslot_reg(cu, &rhs);
                cu->vs_depth -= 2u;
                uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
                a64_mov_rr(c, 0, dr, A64_X10);
                a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
                break;
            }
        }

        /* 1b) Unboxed Float64 -> Int32 Bitwise Fast Path (e.g. `x | 0` in NavierStokes advect) */
        if ((op == OP_or || op == OP_and || op == OP_xor || op == OP_shl || op == OP_sar) &&
            a64_t2_vs_is_f64(&lhs) && a64_t2_vs_is_i32_spec(cu, pos, &rhs) &&
            (cu->used_gpr_mask & 0x3Fu) != 0x3Fu) {
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int ld = a64_t2_load_vs_f64_reg(c, &lhs, A64_D0, A64_X8);
            if (a64_has_jscvt()) {
                a64_fjcvtzs(c, A64_X10, ld);
            } else {
                a64_fcvtzs_xd64(c, A64_X10, ld);
                a64_cmp_sxtw(c, A64_X10, A64_X10);
                a64_b_cond_lbl(c, A64_CC_NE, deopt_lbl);
            }
            if (!(op == OP_or && rhs.kind == A64_VS_IMM_I32 && rhs.imm32 == 0)) {
                int rr = a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
                if (op == OP_and)
                    a64_and_rr(c, 0, A64_X10, A64_X10, rr);
                else if (op == OP_or)
                    a64_orr_rr(c, 0, A64_X10, A64_X10, rr);
                else if (op == OP_xor)
                    a64_eor_rr(c, 0, A64_X10, A64_X10, rr);
                else if (op == OP_shl)
                    a64_lslv_rr(c, 0, A64_X10, A64_X10, rr);
                else
                    a64_asrv_rr(c, 0, A64_X10, A64_X10, rr);
            }
            a64_t2_release_vslot_reg(cu, &lhs);
            a64_t2_release_vslot_reg(cu, &rhs);
            cu->vs_depth -= 2u;
            uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, dr, A64_X10);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
            break;
        }

        /* 2) Unboxed Float64 (or Mixed Int32 + Float64, or OP_div, including BORROW in F64 loops) */
        if ((op == OP_add || op == OP_sub || op == OP_mul || op == OP_div) &&
            (a64_t2_vs_is_num(&lhs) ||
             (lhs.kind == A64_VS_BORROW &&
              (a64_t2_vs_is_f64(&rhs) ||
               (cu->cur_lp1 > 0 && cu->loops[cu->cur_lp1 - 1u].pure_f64_arr)))) &&
            (a64_t2_vs_is_num(&rhs) ||
             (rhs.kind == A64_VS_BORROW &&
              (a64_t2_vs_is_f64(&lhs) ||
               (cu->cur_lp1 > 0 && cu->loops[cu->cur_lp1 - 1u].pure_f64_arr))))) {
            int need_d = (lhs.kind == A64_VS_BORROW || rhs.kind == A64_VS_BORROW);
            int32_t deopt_lbl = need_d ? a64_t2_add_deopt(cu, pos) : -1;
            int ld;
            if (lhs.kind == A64_VS_BORROW) {
                int breg = lhs.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                int32_t is_f = tb_new_label(c), ldone = tb_new_label(c);
                a64_ldp_jsval(c, A64_X8, A64_X10, breg, (int32_t)(lhs.idx * 16u));
                a64_cmp_ri(c, 0, A64_X10, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_EQ, is_f);
                a64_cbnz_lbl(c, 0, A64_X10, deopt_lbl);
                a64_scvtf_dx32(c, A64_D0, A64_X8);
                a64_b_lbl(c, ldone);
                tb_bind_label(c, is_f);
                a64_fmov_dx(c, A64_D0, A64_X8);
                tb_bind_label(c, ldone);
                ld = A64_D0;
            } else {
                ld = a64_t2_load_vs_f64_reg(c, &lhs, A64_D0, A64_X8);
            }
            int rd;
            if (rhs.kind == A64_VS_BORROW) {
                int breg = rhs.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                int32_t is_f = tb_new_label(c), rdone = tb_new_label(c);
                a64_ldp_jsval(c, A64_X9, A64_X10, breg, (int32_t)(rhs.idx * 16u));
                a64_cmp_ri(c, 0, A64_X10, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_EQ, is_f);
                a64_cbnz_lbl(c, 0, A64_X10, deopt_lbl);
                a64_scvtf_dx32(c, A64_D1, A64_X9);
                a64_b_lbl(c, rdone);
                tb_bind_label(c, is_f);
                a64_fmov_dx(c, A64_D1, A64_X9);
                tb_bind_label(c, rdone);
                rd = A64_D1;
            } else {
                rd = a64_t2_load_vs_f64_reg(c, &rhs, A64_D1, A64_X9);
            }
            if (op == OP_add)
                a64_fadd_d(c, A64_D0, ld, rd);
            else if (op == OP_sub)
                a64_fsub_d(c, A64_D0, ld, rd);
            else if (op == OP_mul)
                a64_fmul_d(c, A64_D0, ld, rd);
            else
                a64_fdiv_d(c, A64_D0, ld, rd);
            a64_t2_release_vslot_reg(cu, &lhs);
            a64_t2_release_vslot_reg(cu, &rhs);
            cu->vs_depth -= 2u;
            uint8_t dd = a64_t2_alloc_tmp_fpr(cu, pos);
            a64_fmov_dd(c, dd, A64_D0);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_F64, dd);
            break;
        }
    }

    /* Generic boxed numeric/bitwise path */
    a64_t2_flush_vs(cu, pos);
    int32_t cont_lbl = tb_new_label(c);
    void *fn = (op == OP_add)   ? (void *)(uintptr_t)tjit_slow_add
               : (op == OP_sub) ? (void *)(uintptr_t)tjit_slow_sub
               : (op == OP_mul) ? (void *)(uintptr_t)tjit_slow_mul
               : (op == OP_mod) ? (void *)(uintptr_t)tjit_slow_mod
                                : (void *)(uintptr_t)tjit_slow_binop;
    uint8_t ck =
        (fn == (void *)(uintptr_t)tjit_slow_binop) ? A64_T2_COLD_HELPER0_U32 : A64_T2_COLD_HELPER0;
    int32_t slow_lbl = a64_t2_add_cold(cu, ck, pos, next_pos, cont_lbl, fn, (uint32_t)op, 0, NULL);

    a64_ldp_jsval(c, A64_X0, A64_X8, A64_TJIT_SP, -32);
    a64_ldp_jsval(c, A64_X1, A64_X9, A64_TJIT_SP, -16);
    if (op == OP_add || op == OP_sub || op == OP_mul || op == OP_div) {
        int32_t try_f64 = tb_new_label(c), do_f64 = tb_new_label(c), rhs_f64 = tb_new_label(c);
        if (op != OP_div) {
            int32_t ovf = tb_new_label(c);
            a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
            a64_cbnz_lbl(c, 0, A64_X10, try_f64);
            if (op == OP_add) {
                a64_adds_rr32(c, A64_X10, A64_X0, A64_X1);
                a64_b_cond_lbl(c, A64_CC_VS, ovf);
            } else if (op == OP_sub) {
                a64_subs_rr32(c, A64_X10, A64_X0, A64_X1);
                a64_b_cond_lbl(c, A64_CC_VS, ovf);
            } else {
                int32_t st_i = tb_new_label(c);
                a64_smull_rr(c, A64_X10, A64_X0, A64_X1);
                a64_cmp_sxtw(c, A64_X10, A64_X10);
                a64_b_cond_lbl(c, A64_CC_NE, ovf);
                a64_cbnz_lbl(c, 0, A64_X10, st_i);
                a64_orr_rr(c, 0, A64_X11, A64_X0, A64_X1);
                a64_tbnz_lbl(c, A64_X11, 31, ovf);
                tb_bind_label(c, st_i);
                a64_mov_rr(c, 0, A64_X10, A64_X10);
            }
            a64_stp_jsval(c, A64_X10, A64_XZR, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_b_lbl(c, cont_lbl);
            tb_bind_label(c, ovf);
            a64_scvtf_dx32(c, A64_D0, A64_X0);
            a64_scvtf_dx32(c, A64_D1, A64_X1);
            a64_b_lbl(c, do_f64);
        }
        tb_bind_label(c, try_f64);
        {
            int32_t l_nf = tb_new_label(c), chk_r = tb_new_label(c);
            int32_t try_sbi =
                (op == OP_add || op == OP_sub || op == OP_mul) ? tb_new_label(c) : slow_lbl;
            a64_cbnz_lbl(c, 0, A64_X8, l_nf);
            a64_scvtf_dx32(c, A64_D0, A64_X0);
            a64_b_lbl(c, chk_r);
            tb_bind_label(c, l_nf);
            a64_cmp_ri(c, 0, A64_X8, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, try_sbi);
            a64_fmov_dx(c, A64_D0, A64_X0);
            tb_bind_label(c, chk_r);
            a64_cbnz_lbl(c, 0, A64_X9, rhs_f64);
            a64_scvtf_dx32(c, A64_D1, A64_X1);
            a64_b_lbl(c, do_f64);
            tb_bind_label(c, rhs_f64);
            a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_fmov_dx(c, A64_D1, A64_X1);
            a64_b_lbl(c, do_f64);

            if (op == OP_add || op == OP_sub || op == OP_mul) {
                tb_bind_label(c, try_sbi);
                a64_cmp_ri(c, 0, A64_X8, JS_TAG_SHORT_BIG_INT);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_cmp_ri(c, 0, A64_X9, JS_TAG_SHORT_BIG_INT);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                if (op == OP_add || op == OP_sub) {
                    if (op == OP_add)
                        a64_adds_rr32(c, A64_X10, A64_X0, A64_X1);
                    else
                        a64_subs_rr32(c, A64_X10, A64_X0, A64_X1);
                    a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
                    a64_mov_rr(c, 0, A64_X10, A64_X10);
                    a64_mov_ri64(c, A64_X11, JS_TAG_SHORT_BIG_INT);
                    a64_stp_jsval(c, A64_X10, A64_X11, A64_TJIT_SP, -32);
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_b_lbl(c, cont_lbl);
                } else {
                    /* ShortBigInt * ShortBigInt: fuse with immediately following
                             * OP_add_loc or OP_add + OP_put_loc* into 2/3-limb BigInt in-place! */
                    int fuse_mode = 0; /* 1=OP_add_loc, 2=OP_add+OP_put_loc */
                    uint32_t fuse_lidx = 0, fuse_join_pc = 0;
                    if (next_pos < bc_len && cu->pc_labels[next_pos] < 0 &&
                        !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                        (!cu->cur_lp1 || next_pos < cu->loops[cu->cur_lp1 - 1u].end_pc)) {
                        if (bc[next_pos] == OP_add_loc && next_pos + 2u <= bc_len) {
                            uint32_t li = bc[next_pos + 1];
                            uint32_t jp = next_pos + 2u;
                            if (li < (uint32_t)b->var_count && !a64_t2_find_pin(cu, 0, li) &&
                                jp < bc_len &&
                                (!cu->cur_lp1 || jp < cu->loops[cu->cur_lp1 - 1u].end_pc)) {
                                fuse_mode = 1;
                                fuse_lidx = li;
                                fuse_join_pc = jp;
                            }
                        } else if (bc[next_pos] == OP_add && next_pos + 2u <= bc_len &&
                                   cu->pc_labels[next_pos + 1u] < 0 &&
                                   !(cu->boundaries[(next_pos + 1u) >> 3] &
                                     (1u << ((next_pos + 1u) & 7u)))) {
                            uint8_t pop = bc[next_pos + 1u];
                            uint32_t li = UINT32_MAX, jp = 0;
                            if (pop >= OP_put_loc0 && pop <= OP_put_loc3) {
                                li = (uint32_t)(pop - OP_put_loc0);
                                jp = next_pos + 2u;
                            } else if (pop == OP_put_loc8 && next_pos + 3u <= bc_len) {
                                li = bc[next_pos + 2u];
                                jp = next_pos + 3u;
                            } else if (pop == OP_put_loc && next_pos + 4u <= bc_len) {
                                li = get_u16(bc + next_pos + 2u);
                                jp = next_pos + 4u;
                            }
                            if (li < (uint32_t)b->var_count && !a64_t2_find_pin(cu, 0, li) &&
                                jp < bc_len &&
                                (!cu->cur_lp1 || jp < cu->loops[cu->cur_lp1 - 1u].end_pc)) {
                                fuse_mode = 2;
                                fuse_lidx = li;
                                fuse_join_pc = jp;
                            }
                        }
                    }
                    a64_smull_rr(c, A64_X14, A64_X0, A64_X1);
                    if (fuse_mode != 0) {
                        if (cu->pc_labels[fuse_join_pc] < 0)
                            cu->pc_labels[fuse_join_pc] = tb_new_label(c);
                        cu->boundaries[fuse_join_pc >> 3] |= (uint8_t)(1u << (fuse_join_pc & 7u));
                        int32_t fuse_lbl = cu->pc_labels[fuse_join_pc];
                        int32_t acc_big = tb_new_label(c), chk_l3 = tb_new_label(c);
                        int32_t l3_nc = tb_new_label(c);
                        int32_t ldisp = (int32_t)(fuse_lidx * 16u);
                        if (fuse_mode == 1) {
                            a64_ldp_jsval(c, A64_X10, A64_X11, A64_TJIT_LOC, ldisp);
                            a64_cmp_ri(c, 0, A64_X11, JS_TAG_SHORT_BIG_INT);
                            a64_b_cond_lbl(c, A64_CC_NE, acc_big);
                            a64_sxtw(c, A64_X15, A64_X10);
                            a64_addsub_sreg(c, 1, 0, 1, A64_X15, A64_X15, A64_X14, 0, 0);
                            a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
                            a64_cmp_sxtw(c, A64_X15, A64_X15);
                            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                            a64_mov_rr(c, 0, A64_X15, A64_X15);
                            a64_str64(c, A64_X15, A64_TJIT_LOC, ldisp);
                            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                            a64_b_lbl(c, fuse_lbl);

                            tb_bind_label(c, acc_big);
                            a64_cmn_ri(c, 0, A64_X11, -JS_TAG_BIG_INT);
                            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                            a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
                            a64_cmp_ri(c, 0, A64_X12, 1);
                            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                        } else {
                            a64_ldp_jsval(c, A64_X10, A64_X11, A64_TJIT_SP, -48);
                            a64_ldp_jsval(c, A64_X12, A64_X13, A64_TJIT_LOC, ldisp);
                            a64_cmp_ri(c, 0, A64_X11, JS_TAG_SHORT_BIG_INT);
                            a64_b_cond_lbl(c, A64_CC_NE, acc_big);
                            a64_cmp_ri(c, 0, A64_X13, 0);
                            a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                            a64_sxtw(c, A64_X15, A64_X10);
                            a64_addsub_sreg(c, 1, 0, 1, A64_X15, A64_X15, A64_X14, 0, 0);
                            a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
                            a64_cmp_sxtw(c, A64_X15, A64_X15);
                            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                            a64_mov_rr(c, 0, A64_X15, A64_X15);
                            a64_mov_ri64(c, A64_X11, JS_TAG_SHORT_BIG_INT);
                            a64_stp_jsval(c, A64_X15, A64_X11, A64_TJIT_LOC, ldisp);
                            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
                            a64_b_lbl(c, fuse_lbl);

                            tb_bind_label(c, acc_big);
                            a64_cmn_ri(c, 0, A64_X11, -JS_TAG_BIG_INT);
                            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                            a64_cmp_rr(c, 1, A64_X10, A64_X12);
                            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                            a64_cmp_rr(c, 0, A64_X11, A64_X13);
                            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                            a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
                            a64_cmp_ri(c, 0, A64_X12, 2);
                            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                        }
                        a64_ldr32(c, A64_X12, A64_X10, (int64_t)offsetof(JSBigInt, len));
                        a64_cmp_ri(c, 0, A64_X12, 2);
                        a64_b_cond_lbl(c, A64_CC_NE, chk_l3);
                        a64_ldr64(c, A64_X15, A64_X10, (int64_t)offsetof(JSBigInt, tab));
                        a64_addsub_sreg(c, 1, 0, 1, A64_X15, A64_X15, A64_X14, 0, 0);
                        a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
                        a64_cmp_sxtw(c, A64_X15, A64_X15);
                        a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                        if (fuse_mode == 2) {
                            a64_movz(c, 0, A64_X12, 1, 0);
                            a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
                        }
                        a64_str64(c, A64_X15, A64_X10, (int64_t)offsetof(JSBigInt, tab));
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, (fuse_mode == 2) ? 48 : 32);
                        a64_b_lbl(c, fuse_lbl);

                        tb_bind_label(c, chk_l3);
                        a64_cmp_ri(c, 0, A64_X12, 3);
                        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                        a64_cmp_ri(c, 1, A64_X14, 0);
                        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                        a64_ldr32(c, A64_X13, A64_X10, (int64_t)(offsetof(JSBigInt, tab) + 8));
                        a64_cmp_ri(c, 0, A64_X13, 0);
                        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                        a64_ldr64(c, A64_X15, A64_X10, (int64_t)offsetof(JSBigInt, tab));
                        a64_addsub_sreg(c, 1, 0, 1, A64_X15, A64_X15, A64_X14, 0, 0);
                        a64_b_cond_lbl(c, A64_CC_CC, l3_nc);
                        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
                        a64_cmp_ri(c, 0, A64_X13, 0);
                        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                        tb_bind_label(c, l3_nc);
                        if (fuse_mode == 2) {
                            a64_movz(c, 0, A64_X12, 1, 0);
                            a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
                        }
                        a64_str64(c, A64_X15, A64_X10, (int64_t)offsetof(JSBigInt, tab));
                        a64_str32(c, A64_X13, A64_X10, (int64_t)(offsetof(JSBigInt, tab) + 8));
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, (fuse_mode == 2) ? 48 : 32);
                        a64_b_lbl(c, fuse_lbl);
                    } else {
                        a64_cmp_sxtw(c, A64_X14, A64_X14);
                        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                        a64_mov_rr(c, 0, A64_X14, A64_X14);
                        a64_mov_ri64(c, A64_X11, JS_TAG_SHORT_BIG_INT);
                        a64_stp_jsval(c, A64_X14, A64_X11, A64_TJIT_SP, -32);
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, cont_lbl);
                    }
                }
            }
        }
        tb_bind_label(c, do_f64);
        if (op == OP_add)
            a64_fadd_d(c, A64_D0, A64_D0, A64_D1);
        else if (op == OP_sub)
            a64_fsub_d(c, A64_D0, A64_D0, A64_D1);
        else if (op == OP_mul)
            a64_fmul_d(c, A64_D0, A64_D0, A64_D1);
        else
            a64_fdiv_d(c, A64_D0, A64_D0, A64_D1);
        a64_fmov_xd(c, A64_X0, A64_D0);
        a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        tb_bind_label(c, cont_lbl);
        break;
    }
    if (op == OP_mod) {
        a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
        a64_cbnz_lbl(c, 0, A64_X10, slow_lbl);
        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
        a64_cmp_ri(c, 0, A64_X1, 0);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_udiv_rr32(c, A64_X10, A64_X0, A64_X1);
        a64_msub(c, 0, A64_X10, A64_X10, A64_X1, A64_X0);
        a64_stp_jsval(c, A64_X10, A64_XZR, A64_TJIT_SP, -32);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        tb_bind_label(c, cont_lbl);
        break;
    }
    {
        int32_t bw_go = tb_new_label(c);
        a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
        a64_cbz_lbl(c, 0, A64_X10, bw_go);
        if (op == OP_or || op == OP_and || op == OP_xor || op == OP_shl || op == OP_sar) {
            a64_cbnz_lbl(c, 0, A64_X9, slow_lbl);
            a64_cmp_ri(c, 0, A64_X8, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_fcvtzs_xd64(c, A64_X0, A64_D0);
            a64_cmp_sxtw(c, A64_X0, A64_X0);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        } else {
            a64_b_lbl(c, slow_lbl);
        }
        tb_bind_label(c, bw_go);
    }
    if (op == OP_and)
        a64_and_rr(c, 0, A64_X10, A64_X0, A64_X1);
    else if (op == OP_or)
        a64_orr_rr(c, 0, A64_X10, A64_X0, A64_X1);
    else if (op == OP_xor)
        a64_eor_rr(c, 0, A64_X10, A64_X0, A64_X1);
    else if (op == OP_shl)
        a64_lslv_rr(c, 0, A64_X10, A64_X0, A64_X1);
    else if (op == OP_sar)
        a64_asrv_rr(c, 0, A64_X10, A64_X0, A64_X1);
    else {
        int32_t shr_i = tb_new_label(c);
        a64_lsrv_rr(c, 0, A64_X10, A64_X0, A64_X1);
        a64_tbz_lbl(c, A64_X10, 31, shr_i);
        a64_scvtf_dx64(c, A64_D0, A64_X10);
        a64_fmov_xd(c, A64_X10, A64_D0);
        a64_mov_ri64(c, A64_X11, JS_TAG_FLOAT64);
        a64_stp_jsval(c, A64_X10, A64_X11, A64_TJIT_SP, -32);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        a64_b_lbl(c, cont_lbl);
        tb_bind_label(c, shr_i);
    }
    a64_stp_jsval(c, A64_X10, A64_XZR, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_lt:
case OP_lte:
case OP_gt:
case OP_gte:
case OP_eq:
case OP_neq:
case OP_strict_eq:
case OP_strict_neq: {
    if (cu->vs_depth >= 2u) {
        A64T2VSlot lhs = cu->vs[cu->vs_depth - 2u];
        A64T2VSlot rhs = cu->vs[cu->vs_depth - 1u];
        if (a64_t2_vs_is_i32_spec(cu, pos, &lhs) && a64_t2_vs_is_i32_spec(cu, pos, &rhs)) {
            int need_d = !a64_t2_vs_is_i32(&lhs) || !a64_t2_vs_is_i32(&rhs);
            int32_t deopt_lbl = need_d ? a64_t2_add_deopt(cu, pos) : -1;
            int lr = a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
            int rr = a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
            a64_cmp_rr(c, 0, lr, rr);
            uint8_t cc = (op == OP_lt)                         ? A64_CC_LT
                         : (op == OP_lte)                      ? A64_CC_LE
                         : (op == OP_gt)                       ? A64_CC_GT
                         : (op == OP_gte)                      ? A64_CC_GE
                         : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                               : A64_CC_NE;
            if (cu->vs_depth == 2u && next_pos < bc_len && cu->pc_labels[next_pos] < 0 &&
                !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                (bc[next_pos] == OP_if_false8 || bc[next_pos] == OP_if_false ||
                 bc[next_pos] == OP_if_true8 || bc[next_pos] == OP_if_true)) {
                uint8_t bop = bc[next_pos];
                int is_false = (bop == OP_if_false8 || bop == OP_if_false);
                uint32_t tgt = (uint32_t)tc_branch_target(bc, next_pos, bop);
                int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, tgt);
                a64_b_cond_lbl(c, is_false ? (uint8_t)(cc ^ 1u) : cc, br_lbl);
                a64_t2_release_vslot_reg(cu, &lhs);
                a64_t2_release_vslot_reg(cu, &rhs);
                cu->vs_depth = 0;
                pos = next_pos + ((bop == OP_if_false8 || bop == OP_if_true8) ? 2u : 5u);
                continue;
            }
            a64_cset(c, 0, A64_X10, cc);
            a64_t2_release_vslot_reg(cu, &lhs);
            a64_t2_release_vslot_reg(cu, &rhs);
            cu->vs_depth -= 2u;
            uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, dr, A64_X10);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_BOOL, dr);
            break;
        }
        if (a64_t2_vs_is_num(&lhs) && a64_t2_vs_is_num(&rhs)) {
            int ld = a64_t2_load_vs_f64_reg(c, &lhs, A64_D0, A64_X8);
            int rd = a64_t2_load_vs_f64_reg(c, &rhs, A64_D1, A64_X9);
            a64_fcmp_dd(c, ld, rd);
            uint8_t cc = (op == OP_lt)                         ? A64_CC_MI
                         : (op == OP_lte)                      ? A64_CC_LS
                         : (op == OP_gt)                       ? A64_CC_GT
                         : (op == OP_gte)                      ? A64_CC_GE
                         : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                               : A64_CC_NE;
            a64_cset(c, 0, A64_X10, cc);
            a64_t2_release_vslot_reg(cu, &lhs);
            a64_t2_release_vslot_reg(cu, &rhs);
            cu->vs_depth -= 2u;
            uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, dr, A64_X10);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_BOOL, dr);
            break;
        }
    }
    a64_t2_flush_vs(cu, pos);
    uint8_t *cb_st_v = jrt ? tjit_a64_ensure_cmp_br_stub(jrt, op) : NULL;
    int32_t cont_lbl = tb_new_label(c), try_f = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_binop, (uint32_t)op, 0, NULL);
    a64_ldp_jsval(c, A64_X0, A64_X8, A64_TJIT_SP, -32);
    a64_ldp_jsval(c, A64_X1, A64_X9, A64_TJIT_SP, -16);
    a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
    a64_cbnz_lbl(c, 0, A64_X10, cb_st_v ? try_f : slow_lbl);
    a64_cmp_rr(c, 0, A64_X0, A64_X1);
    uint8_t icc = (op == OP_lt)                         ? A64_CC_LT
                  : (op == OP_lte)                      ? A64_CC_LE
                  : (op == OP_gt)                       ? A64_CC_GT
                  : (op == OP_gte)                      ? A64_CC_GE
                  : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                        : A64_CC_NE;
    a64_cset(c, 0, A64_X0, icc);
    a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    if (cb_st_v) {
        a64_b_lbl(c, cont_lbl);
        tb_bind_label(c, try_f);
        a64_mov_rr(c, 0, A64_X2, A64_X8);
        a64_mov_rr(c, 0, A64_X3, A64_X9);
        a64_call_stub_ptr(c, jrt, cb_st_v);
        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
        a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    }
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_neg: {
    if (cu->vs_depth >= 1u) {
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        if (a64_t2_vs_is_f64(&top)) {
            int sd = a64_t2_load_vs_f64_reg(c, &top, A64_D0, A64_X8);
            a64_fneg_d(c, A64_D0, sd);
            a64_t2_release_vslot_reg(cu, &top);
            cu->vs_depth--;
            uint8_t dd = a64_t2_alloc_tmp_fpr(cu, pos);
            a64_fmov_dd(c, dd, A64_D0);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_F64, dd);
            break;
        }
        if (a64_t2_vs_is_i32(&top)) {
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            int sr = a64_t2_load_vs_i32_reg(c, &top, A64_X8);
            a64_cbz_lbl(c, 0, sr, deopt_lbl); /* -0 -> -0.0 deopt */
            a64_negs_r32(c, A64_X10, sr);
            a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
            a64_t2_release_vslot_reg(cu, &top);
            cu->vs_depth--;
            uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, dr, A64_X10);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
            break;
        }
    }
    a64_t2_flush_vs(cu, pos);
    int32_t cont_lbl = tb_new_label(c), try_f = tb_new_label(c), neg_z = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_binop, OP_neg, 0, NULL);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    a64_cbnz_lbl(c, 0, A64_X1, try_f);
    a64_cbz_lbl(c, 0, A64_X0, neg_z);
    a64_negs_r32(c, A64_X8, A64_X0);
    a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
    a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, -16);
    a64_b_lbl(c, cont_lbl);
    tb_bind_label(c, neg_z);
    a64_mov_ri64(c, A64_X8, 0x8000000000000000ULL);
    a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
    a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
    a64_b_lbl(c, cont_lbl);
    tb_bind_label(c, try_f);
    a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
    a64_fmov_dx(c, A64_D0, A64_X0);
    a64_fneg_d(c, A64_D0, A64_D0);
    a64_fmov_xd(c, A64_X0, A64_D0);
    a64_str64(c, A64_X0, A64_TJIT_SP, -16);
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_not: {
    if (cu->vs_depth >= 1u && a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u])) {
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        int sr = a64_t2_load_vs_i32_reg(c, &top, A64_X8);
        a64_mvn_rr(c, 0, A64_X10, sr);
        a64_t2_release_vslot_reg(cu, &top);
        cu->vs_depth--;
        uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
        a64_mov_rr(c, 0, dr, A64_X10);
        a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
        break;
    }
    a64_t2_flush_vs(cu, pos);
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_binop, OP_not, 0, NULL);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
    a64_mvn_rr(c, 0, A64_X0, A64_X0);
    a64_str64(c, A64_X0, A64_TJIT_SP, -16);
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_inc:
case OP_dec: {
    if (cu->vs_depth >= 1u && a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u])) {
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        int sr = a64_t2_load_vs_i32_reg(c, &top, A64_X8);
        if (op == OP_dec)
            a64_subs_ri32(c, A64_X10, sr, 1);
        else
            a64_adds_ri32(c, A64_X10, sr, 1);
        a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
        a64_t2_release_vslot_reg(cu, &top);
        cu->vs_depth--;
        uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
        a64_mov_rr(c, 0, dr, A64_X10);
        a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
        break;
    }
    if (cu->vs_depth >= 1u && cu->vs[cu->vs_depth - 1u].kind == A64_VS_BORROW &&
        (cu->used_gpr_mask & 0x3Fu) != 0x3Fu) {
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        int breg = top.is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        a64_ldp_jsval(c, A64_X8, A64_X9, breg, (int32_t)(top.idx * 16u));
        a64_cbnz_lbl(c, 0, A64_X9, deopt_lbl);
        if (op == OP_dec)
            a64_subs_ri32(c, A64_X10, A64_X8, 1);
        else
            a64_adds_ri32(c, A64_X10, A64_X8, 1);
        a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
        cu->vs_depth--;
        uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
        a64_mov_rr(c, 0, dr, A64_X10);
        a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
        break;
    }
    a64_t2_flush_vs(cu, pos);
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_binop, (uint32_t)op, 0, NULL);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
    if (op == OP_dec)
        a64_subs_ri32(c, A64_X0, A64_X0, 1);
    else
        a64_adds_ri32(c, A64_X0, A64_X0, 1);
    a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
    a64_str64(c, A64_X0, A64_TJIT_SP, -16);
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_post_inc:
case OP_post_dec: {
    if (cu->vs_depth >= 1u && a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u])) {
        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        int sr = a64_t2_load_vs_i32_reg(c, &top, A64_X8);
        if (op == OP_post_dec)
            a64_subs_ri32(c, A64_X10, sr, 1);
        else
            a64_adds_ri32(c, A64_X10, sr, 1);
        a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
        uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
        a64_mov_rr(c, 0, dr, A64_X10);
        a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
        break;
    }
    if (cu->vs_depth >= 1u && cu->vs_depth < A64_T2_VS_MAX &&
        a64_t2_vs_is_i32_spec(cu, pos, &cu->vs[cu->vs_depth - 1u])) {
        uint8_t free_gprs = 0;
        for (uint8_t gi = 0; gi < 6u; gi++) {
            if (!(cu->used_gpr_mask & (1u << gi)))
                free_gprs++;
        }
        if (free_gprs >= 2u) {
            int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
            A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
            int sr = a64_t2_load_vs_i32_spec(cu, pos, c, &top, A64_X8, A64_X9, deopt_lbl);
            if (op == OP_post_dec)
                a64_subs_ri32(c, A64_X10, sr, 1);
            else
                a64_adds_ri32(c, A64_X10, sr, 1);
            a64_b_cond_lbl(c, A64_CC_VS, deopt_lbl);
            uint8_t old_r = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, old_r, sr);
            A64T2VSlot *ov = &cu->vs[cu->vs_depth - 1u];
            memset(ov, 0, sizeof(*ov));
            ov->kind = A64_VS_TMP_I32;
            ov->reg = old_r;
            ov->sid = 0xFFu;
            uint8_t new_r = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, new_r, A64_X10);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, new_r);
            break;
        }
    }
    a64_t2_flush_vs(cu, pos);
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl =
        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                        (void *)(uintptr_t)tjit_slow_post_inc_dec, (uint32_t)op, 0, NULL);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
    if (op == OP_post_dec)
        a64_subs_ri32(c, A64_X8, A64_X0, 1);
    else
        a64_adds_ri32(c, A64_X8, A64_X0, 1);
    a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
    a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    tb_bind_label(c, cont_lbl);
    break;
}

case OP_lnot: {
    if (cu->vs_depth >= 1u) {
        A64T2VSlot top = cu->vs[cu->vs_depth - 1u];
        if (a64_t2_vs_is_i32(&top) || top.kind == A64_VS_TMP_BOOL) {
            int sr =
                (top.kind == A64_VS_TMP_BOOL) ? top.reg : a64_t2_load_vs_i32_reg(c, &top, A64_X8);
            a64_cmp_ri(c, 0, sr, 0);
            a64_cset(c, 0, A64_X10, A64_CC_EQ);
            a64_t2_release_vslot_reg(cu, &top);
            cu->vs_depth--;
            uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, dr, A64_X10);
            a64_t2_push_tmp(cu, pos, A64_VS_TMP_BOOL, dr);
            break;
        }
    }
    a64_t2_flush_vs(cu, pos);
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_lnot, 0, 0, NULL);
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    a64_lsr_ri(c, 0, A64_X8, A64_X1, 1);
    a64_cbnz_lbl(c, 0, A64_X8, slow_lbl);
    a64_cmp_ri(c, 0, A64_X0, 0);
    a64_cset(c, 0, A64_X0, A64_CC_EQ);
    a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    tb_bind_label(c, cont_lbl);
    break;
}

/* ---- Branches & Control Flow ---- */
case OP_goto8:
case OP_goto16:
case OP_goto: {
    a64_t2_flush_vs(cu, pos);
    uint32_t tgt = (uint32_t)tc_branch_target(bc, pos, op);
    a64_b_lbl(c, a64_t2_get_branch_target_lbl(cu, tgt));
    prev_uncond = 1;
    break;
}
case OP_if_false8:
case OP_if_false:
case OP_if_true8:
case OP_if_true: {
    int is_false = (op == OP_if_false8 || op == OP_if_false);
    uint32_t tgt = (uint32_t)tc_branch_target(bc, pos, op);
    if (cu->vs_depth >= 1u) {
        while (cu->vs_depth > 1u)
            a64_t2_flush_vs_bottom(cu, pos);
        A64T2VSlot top = cu->vs[0];
        if (a64_t2_vs_is_i32(&top) || top.kind == A64_VS_TMP_BOOL) {
            int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, tgt);
            int sr =
                (top.kind == A64_VS_TMP_BOOL) ? top.reg : a64_t2_load_vs_i32_reg(c, &top, A64_X8);
            if (is_false)
                a64_cbz_lbl(c, 0, sr, br_lbl);
            else
                a64_cbnz_lbl(c, 0, sr, br_lbl);
            a64_t2_release_vslot_reg(cu, &top);
            cu->vs_depth = 0;
            break;
        }
        if (a64_t2_vs_is_f64(&top)) {
            int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, tgt);
            int sd = a64_t2_load_vs_f64_reg(c, &top, A64_D0, A64_X8);
            a64_fcmp_dz(c, sd);
            if (is_false) {
                a64_b_cond_lbl(c, A64_CC_EQ, br_lbl);
                a64_b_cond_lbl(c, A64_CC_VS, br_lbl);
            } else {
                int32_t skip_br = tb_new_label(c);
                a64_b_cond_lbl(c, A64_CC_EQ, skip_br);
                a64_b_cond_lbl(c, A64_CC_VS, skip_br);
                a64_b_lbl(c, br_lbl);
                tb_bind_label(c, skip_br);
            }
            a64_t2_release_vslot_reg(cu, &top);
            cu->vs_depth = 0;
            break;
        }
    }
    a64_t2_flush_vs(cu, pos);
    int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, tgt);
    int32_t fall_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_TO_BOOL_BR, pos, next_pos, fall_lbl,
                                       (void *)(uintptr_t)tjit_slow_to_bool, 0, 0, NULL);
    if (slow_lbl >= 0) {
        cu->stubs[cu->stub_cnt - 1u].branch_lbl = br_lbl;
        cu->stubs[cu->stub_cnt - 1u].branch_pc_off = (uint32_t)tgt;
        cu->stubs[cu->stub_cnt - 1u].is_false_br = (uint8_t)is_false;
    }
    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
    a64_lsr_ri(c, 0, A64_X8, A64_X1, 1);
    a64_cbnz_lbl(c, 0, A64_X8, slow_lbl);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    if (is_false)
        a64_cbz_lbl(c, 0, A64_X0, br_lbl);
    else
        a64_cbnz_lbl(c, 0, A64_X0, br_lbl);
    tb_bind_label(c, fall_lbl);
    break;
}

/* ---- Property IC + LICM-3 Hoisted Shape Fast Path ---- */
