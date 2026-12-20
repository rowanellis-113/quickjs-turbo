/* QuickJS-Turbo TJIT Submodule: Pass-1 Core Stack, Local/Arg Slots, Numeric/Bitwise ALU & Branch Emitters */

static inline void tc_emit_free_loc_if_ref(TJitBuf *c, int val_r, int tag_r, int is_arg, int32_t slow_lbl)
{
    if (is_arg) {
        x_free_if_ref(c, val_r, tag_r, TJIT_RC_OFF, slow_lbl);
        return;
    }
    const TJitBitfieldLayout *bf_l = tjit_bf_layout();
    int32_t done = tb_new_label(c), do_sub = tb_new_label(c);
    x_test32_rr(c, tag_r, tag_r);
    x_jcc(c, X_CC_NS, done);
    x_cmp32_mi(c, val_r, TJIT_RC_OFF, 2);
    x_jcc(c, X_CC_L, slow_lbl);
    x_jcc(c, X_CC_G, do_sub);
    x_cmp32_ri(c, tag_r, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, do_sub);
    x_test8_mi(c, val_r, (int32_t)bf_l->obj_tflags1_off, bf_l->obj_tflags1_mask);
    x_jcc(c, X_CC_NE, slow_lbl);
    tb_bind(c, do_sub);
    x_sub32_mi(c, val_r, TJIT_RC_OFF, 1);
    tb_bind(c, done);
}

static inline int tc_try_emit_core_opcode(TJitCompileCtx *cu, uint32_t *p_pos, int op, int sz, uint32_t *p_next_pos)
{
    JSContext *ctx = cu->ctx;
    JSRuntime *rt = cu->rt;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    uint32_t pos = *p_pos;
    uint32_t next_pos = *p_next_pos;
    (void)ctx; (void)rt; (void)jrt; (void)b; (void)bc; (void)bc_len; (void)c; (void)sz;
        switch (op) {
        case OP_nop:
#ifdef QJS_DEBUGGER
            if (qjs_debug_script_registry(ctx->rt) != NULL) {
                int32_t nop_cont = tb_new_label(c), nop_bo = tb_new_label(c);
                tc_flush_tos(&cu->tc);
                x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
                x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, debugger));
                x_test64_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_E, nop_cont);
                x_cmp64_mi32(c, X_RAX, offsetof(QJSDebugHostHead, active_session), 0);
                x_jcc(c, X_CC_E, nop_cont);
                x_cmp8_mi(c, X_RAX, offsetof(QJSDebugHostHead, debug_interp_enabled), 0);
                x_jcc(c, X_CC_NE, nop_bo);
                x_jmp(c, nop_cont);
                tb_bind(c, nop_bo);
                cu->has_bailout = 1;
                tc_emit_bailout(c, b, pos, cu->tc.exit_return_lbl);
                tb_bind(c, nop_cont);
            }
#endif
            break;

        /* G4-2: Zero-instruction compile-time immediate push into Dual-Slot Virtual TOS! */
        case OP_push_minus1: case OP_push_0: case OP_push_1: case OP_push_2:
        case OP_push_3: case OP_push_4: case OP_push_5: case OP_push_6: case OP_push_7:
            tc_vs_push_imm(&cu->tc, (op == OP_push_minus1) ? -1 : (op - OP_push_0), JS_TAG_INT);
            break;
        case OP_push_i8:
            tc_vs_push_imm(&cu->tc, (int8_t)bc[pos + 1], JS_TAG_INT);
            break;
        case OP_push_i16:
            tc_vs_push_imm(&cu->tc, (int16_t)get_u16(bc + pos + 1), JS_TAG_INT);
            break;
        case OP_push_i32:
            tc_vs_push_imm(&cu->tc, (int32_t)get_u32(bc + pos + 1), JS_TAG_INT);
            break;
        case OP_undefined:
            tc_vs_push_imm(&cu->tc, 0, JS_TAG_UNDEFINED);
            break;
        case OP_null:
            tc_vs_push_imm(&cu->tc, 0, JS_TAG_NULL);
            break;
        case OP_push_false:
            tc_vs_push_imm(&cu->tc, 0, JS_TAG_BOOL);
            break;
        case OP_push_true:
            tc_vs_push_imm(&cu->tc, 1, JS_TAG_BOOL);
            break;
        case OP_push_const8:
        case OP_push_const: {
            uint32_t idx = (op == OP_push_const8) ? bc[pos + 1] : get_u32(bc + pos + 1);
            if (b->cpool && idx < (uint32_t)b->cpool_count) {
                JSValue cv = b->cpool[idx];
                int ctag = JS_VALUE_GET_TAG(cv);
                if (ctag == JS_TAG_INT || ctag == JS_TAG_BOOL || ctag == JS_TAG_NULL ||
                    ctag == JS_TAG_UNDEFINED || ctag == JS_TAG_SHORT_BIG_INT) {
                    tc_vs_push_imm(&cu->tc, JS_VALUE_GET_INT(cv), ctag);
                    break;
                } else if (ctag == JS_TAG_FLOAT64) {
                    uint64_t fbits = 0;
                    double dv = JS_VALUE_GET_FLOAT64(cv);
                    memcpy(&fbits, &dv, 8);
                    tc_vs_prepare_push_xmm0(&cu->tc);
                    x_mov_ri64(c, X_RCX, fbits);
                    x_movq_xr(c, 0, X_RCX);
                    tc_vs_push_reg(&cu->tc, TJIT_VS_F64_XMM0);
                    break;
                }
            }
            if (tc_is_borrow_push_pc(cu, pos)) {
                tc_flush_tos(&cu->tc);
                x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, b));
                x_mov_rm(c, X_R9, X_R9, offsetof(JSFunctionBytecode, cpool));
                x_load_jsval(c, X_RAX, X_RDX, X_R9, (int32_t)(idx * 16));
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
                break;
            }
            tc_vs_prepare_push_rax(&cu->tc);
            x_mov_rm(c, X_R9, X_RBX, offsetof(TJitState, b));
            x_mov_rm(c, X_R9, X_R9, offsetof(JSFunctionBytecode, cpool));
            x_load_jsval(c, X_RAX, X_RDX, X_R9, (int32_t)(idx * 16));
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
            break;
        }
        case OP_push_this:
            if (b->is_strict_mode && tc_is_borrow_push_pc(cu, pos)) {
                tc_flush_tos(&cu->tc);
                x_load_jsval(c, X_RAX, X_RDX, X_RBX, offsetof(TJitState, this_obj));
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
            } else if (b->is_strict_mode || (cu->dfg.valid && cu->dfg.this_obj_known[pos])) {
                tc_vs_push_borrow(&cu->tc, X_RBX, (int32_t)offsetof(TJitState, this_obj));
            } else {
                tc_flush_tos(&cu->tc);
                int32_t cont = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_PUSH_THIS, pos, cont, -1, 0, 0);
                x_cmp32_mi(c, X_RBX, offsetof(TJitState, this_obj) + 8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, slow);
                x_load_jsval(c, X_RAX, X_RDX, X_RBX, offsetof(TJitState, this_obj));
                x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                x_add64_ri(c, X_R13, 16);
                tb_bind(c, cont);
            }
            break;

        /* Stack manipulation */
        case OP_drop: {
            int in_lp_drop = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
            if (cu->tc.vs_depth > 0) {
                int top_i = --cu->tc.vs_depth;
                if (cu->tc.vs[top_i].kind == TJIT_VS_VAL_REG) {
                    if (!tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_drop)) {
                        int32_t cont = tb_new_label(c);
                        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
                        x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                        tb_bind(c, cont);
                    }
                }
                tc_vs_normalize_single_xmm3(&cu->tc);
                break;
            }
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
            if (!tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_drop)) {
                int32_t cont = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                tb_bind(c, cont);
            }
            break;
        }
        case OP_dup:
            /* G8-2r: General non-integer `switch` arm fusion!
             * Pattern: OP_dup; (OP_get_var_ref* | OP_push_atom_value | OP_push_const*); OP_strict_eq; OP_if_true/false
             * Compares discriminant `[R13 - 16]` in place with ZERO rc++, ZERO rc--, and ZERO stack push/pop! */
            if (pos + 4u < cu->emit_range_hi && !tc_is_boundary(cu->tc.boundaries, pos + 1u)) {
                uint32_t p1 = pos + 1u;
                int op1 = bc[p1];
                int sz1 = tc_opcode_size(op1);
                uint32_t p2 = p1 + (uint32_t)sz1;
                if (sz1 > 0 && p2 + 2u <= cu->emit_range_hi &&
                    bc[p2] == OP_strict_eq && !tc_is_boundary(cu->tc.boundaries, p2)) {
                    uint32_t p3 = p2 + 1u;
                    int op3 = bc[p3];
                    int sz3 = tc_opcode_size(op3);
                    if ((op3 == OP_if_true8 || op3 == OP_if_true || op3 == OP_if_false8 || op3 == OP_if_false) &&
                        !tc_is_boundary(cu->tc.boundaries, p3) && p3 + (uint32_t)sz3 <= cu->emit_range_hi) {
                        int32_t btgt = tc_branch_target(bc, p3, op3);
                        int is_true_br = (op3 == OP_if_true8 || op3 == OP_if_true);
                        if (btgt >= 0 && (uint32_t)btgt < bc_len && cu->tc.pc_labels[btgt] >= 0) {
                            int32_t match_lbl = cu->tc.pc_labels[btgt];
                            if ((op1 >= OP_get_var_ref0 && op1 <= OP_get_var_ref3) ||
                                op1 == OP_get_var_ref || op1 == OP_get_var_ref_check) {
                                uint32_t vr = (op1 >= OP_get_var_ref0 && op1 <= OP_get_var_ref3)
                                                  ? (uint32_t)(op1 - OP_get_var_ref0) : get_u16(bc + p1 + 1u);
                                if (cu->live_var_refs && vr < (uint32_t)b->closure_var_count &&
                                    cu->live_var_refs[vr] && cu->live_var_refs[vr]->pvalue) {
                                    tc_flush_tos(&cu->tc);
                                    int32_t sw_next = tb_new_label(c), sw_fb = tb_new_label(c), sw_chk_ptr = tb_new_label(c);
                                    int32_t match_dest = is_true_br ? match_lbl : sw_next;
                                    int32_t miss_dest  = is_true_br ? sw_next   : match_lbl;
                                    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)cu->live_var_refs[vr]->pvalue);
                                    x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                                    /* Symbol (-8) and Object (-1): pure tag + pointer identity! */
                                    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                                    x_jcc(c, X_CC_E, sw_chk_ptr);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
                                    x_jcc(c, X_CC_NE, sw_fb);
                                    tb_bind(c, sw_chk_ptr);
                                    x_cmp32_rm(c, X_RDX, X_R13, -8);
                                    x_jcc(c, X_CC_NE, miss_dest);
                                    x_cmp64_mr(c, X_R13, -16, X_RAX);
                                    x_jcc(c, X_CC_E, match_dest);
                                    x_jmp(c, miss_dest);

                                    /* Non-Object/Symbol case value (e.g. TDZ uninit, Number, String) -> exact fallback */
                                    tb_bind(c, sw_fb);
                                    if (op1 == OP_get_var_ref_check) {
                                        int32_t vr_sl = tc_add_slow(&cu->tc, TJIT_SLOW_VAR_REF_TDZ, p1, sw_next, -1, vr, 0);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                                        x_jcc(c, X_CC_E, vr_sl);
                                    }
                                    x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
                                    x_dup_if_ref(c, X_RCX, X_R8, TJIT_RC_OFF);
                                    x_store_jsval(c, X_R13, 0, X_RCX, X_R8);
                                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                                    x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
                                    x_add64_ri(c, X_R13, 32);
                                    {
                                        int32_t eq_sl = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, p2, -1, -1, OP_strict_eq, 0);
                                        int32_t eq_cont = tb_new_label(c);
                                        cu->tc.stubs[cu->tc.stub_cnt - 1].resume_lbl = eq_cont;
                                        uint8_t *cv_st = jrt ? tjit_ensure_cmp_val_stub(jrt, OP_strict_eq) : NULL;
                                        if (cv_st) {
                                            x_mov32_rm(c, X_RDX, X_R13, -24);
                                            x_mov32_rm(c, X_R8,  X_R13, -8);
                                            x_call_stub(c, jrt, cv_st);
                                            x_test32_rr(c, X_RAX, X_RAX);
                                            x_jcc(c, X_CC_NE, eq_sl);
                                        } else {
                                            x_jmp(c, eq_sl);
                                        }
                                        tb_bind(c, eq_cont);
                                        x_sub64_ri(c, X_R13, 16);
                                        x_cmp32_mi(c, X_R13, 0, 0);
                                        x_jcc(c, is_true_br ? X_CC_NE : X_CC_E, match_lbl);
                                    }
                                    tb_bind(c, sw_next);
                                    pos = p3 + (uint32_t)sz3;
                                    { *p_pos = pos; return 2; }
                                }
                            } else if ((op1 == OP_get_var || op1 == OP_get_var_undef) && ctx == b->realm) {
                                uint32_t vatom = get_u32(bc + p1 + 1u);
                                JSObject *gvobj = JS_IsObject(ctx->global_var_obj) ? JS_VALUE_GET_OBJ(ctx->global_var_obj) : NULL;
                                JSProperty *gvpr = NULL;
                                JSShapeProperty *gvprs = (gvobj && !gvobj->is_exotic) ? find_own_property(&gvpr, gvobj, (JSAtom)vatom) : NULL;
                                if (gvprs && (gvprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL &&
                                    !(gvprs->flags & JS_PROP_WRITABLE) && !JS_IsUninitialized(gvpr->u.value)) {
                                    int gvtag = JS_VALUE_GET_TAG(gvpr->u.value);
                                    if (gvtag == JS_TAG_SYMBOL || gvtag == JS_TAG_OBJECT) {
                                        tc_flush_tos(&cu->tc);
                                        int32_t sw_next = tb_new_label(c);
                                        int32_t match_dest = is_true_br ? match_lbl : sw_next;
                                        int32_t miss_dest  = is_true_br ? sw_next   : match_lbl;
                                        x_cmp32_mi(c, X_R13, -8, gvtag);
                                        x_jcc(c, X_CC_NE, miss_dest);
                                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)JS_VALUE_GET_PTR(gvpr->u.value));
                                        x_cmp64_mr(c, X_R13, -16, X_RAX);
                                        x_jcc(c, X_CC_E, match_dest);
                                        if (!is_true_br)
                                            x_jmp(c, miss_dest);
                                        tb_bind(c, sw_next);
                                        pos = p3 + (uint32_t)sz3;
                                        { *p_pos = pos; return 2; }
                                    }
                                }
                            } else if (op1 == OP_push_atom_value || op1 == OP_push_const8 || op1 == OP_push_const) {
                                JSString *s_case = NULL;
                                if (op1 == OP_push_atom_value) {
                                    uint32_t catom = get_u32(bc + p1 + 1u);
                                    if (!__JS_AtomIsTaggedInt(catom) && catom < ctx->rt->atom_size && ctx->rt->atom_array[catom]) {
                                        JSString *ap = ctx->rt->atom_array[catom];
                                        if (ap->atom_type != JS_ATOM_TYPE_SYMBOL && ap->atom_type != JS_ATOM_TYPE_PRIVATE)
                                            s_case = ap;
                                    }
                                } else if (b->cpool) {
                                    uint32_t cidx = (op1 == OP_push_const8) ? bc[p1 + 1u] : get_u32(bc + p1 + 1u);
                                    if (cidx < (uint32_t)b->cpool_count && JS_VALUE_GET_TAG(b->cpool[cidx]) == JS_TAG_STRING)
                                        s_case = JS_VALUE_GET_STRING(b->cpool[cidx]);
                                }
                                if (s_case) {
                                    tc_flush_tos(&cu->tc);
                                    int32_t sw_next = tb_new_label(c), sw_rope = tb_new_label(c);
                                    int32_t match_dest = is_true_br ? match_lbl : sw_next;
                                    int32_t miss_dest  = is_true_br ? sw_next   : match_lbl;
                                    x_mov32_rm(c, X_RDX, X_R13, -8);
                                    x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
                                    if (1) {
                                        int32_t is_s = tb_new_label(c);
                                        x_jcc(c, X_CC_E, is_s);
                                        x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
                                        x_jcc(c, X_CC_E, sw_rope);
                                        x_jmp(c, miss_dest);
                                        tb_bind(c, is_s);
                                    }
                                    x_mov_rm(c, X_RDI, X_R13, -16);
                                    x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)s_case);
                                    x_cmp64_rr(c, X_RDI, X_RSI);
                                    x_jcc(c, X_CC_E, match_dest);
                                    x_cmp32_mi(c, X_RDI, 0, (int32_t)s_case->len);
                                    x_jcc(c, X_CC_NE, miss_dest);
                                    if (s_case->len == 0) {
                                        x_jmp(c, match_dest);
                                    } else {
                                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_str_eq_same_len);
                                        x_call_reg(c, X_RAX);
                    tc_sc_emit_reload_live_xmm(c, &cu->tc);
                                        tc_sc_emit_reload_live_xmm(c, &cu->tc);
                                        x_test32_rr(c, X_RAX, X_RAX);
                                        x_jcc(c, is_true_br ? X_CC_NE : X_CC_E, match_lbl);
                                        x_jmp(c, sw_next);
                                    }
                                    tb_bind(c, sw_rope);
                                    x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
                                    x_dup_if_ref(c, X_RCX, X_R8, TJIT_RC_OFF);
                                    x_store_jsval(c, X_R13, 0, X_RCX, X_R8);
                                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)s_case);
                                    x_add32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                                    x_mov_mr(c, X_R13, 16, X_RAX);
                                    x_mov_mi32(c, X_R13, 24, JS_TAG_STRING);
                                    x_add64_ri(c, X_R13, 32);
                                    {
                                        int32_t eq_sl = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, p2, -1, -1, OP_strict_eq, 0);
                                        int32_t eq_cont = tb_new_label(c);
                                        cu->tc.stubs[cu->tc.stub_cnt - 1].resume_lbl = eq_cont;
                                        x_jmp(c, eq_sl);
                                        tb_bind(c, eq_cont);
                                        x_sub64_ri(c, X_R13, 16);
                                        x_cmp32_mi(c, X_R13, 0, 0);
                                        x_jcc(c, is_true_br ? X_CC_NE : X_CC_E, match_lbl);
                                    }
                                    tb_bind(c, sw_next);
                                    pos = p3 + (uint32_t)sz3;
                                    { *p_pos = pos; return 2; }
                                }
                            }
                        }
                    }
                }
            }
            if (cu->tc.vs_depth > 0) {
                if (cu->tc.vs_depth == 2)
                    tc_vs_flush_bottom(&cu->tc);
                uint8_t dk = cu->tc.vs[0].kind;
                if (dk == TJIT_VS_CONST_IMM || dk == TJIT_VS_BORROW) {
                    cu->tc.vs[1] = cu->tc.vs[0];
                    cu->tc.vs_depth = 2;
                    break;
                }
                if (dk == TJIT_VS_INT_RAX || dk == TJIT_VS_BOOL_RAX) {
                    x_store_u32_payload(c, X_R13, 0, X_RAX);
                    x_mov_mi32(c, X_R13, 8, dk == TJIT_VS_BOOL_RAX ? JS_TAG_BOOL : JS_TAG_INT);
                    x_add64_ri(c, X_R13, 16);
                    break;
                }
                if (dk == TJIT_VS_F64_XMM0) {
                    x_movsd_mr(c, X_R13, 0, 0);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
                    x_add64_ri(c, X_R13, 16);
                    break;
                }
                if (dk == TJIT_VS_VAL_REG) {
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                    break;
                }
                tc_flush_tos(&cu->tc);
            }
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        case OP_swap:
            if (cu->tc.vs_depth == 2 && !tc_vs_uses_xmm3(cu->tc.vs[0].kind) && !tc_vs_uses_xmm3(cu->tc.vs[1].kind)) {
                uint8_t k0 = cu->tc.vs[0].kind, b0 = cu->tc.vs[0].base_reg;
                int32_t d0 = cu->tc.vs[0].disp, i0 = cu->tc.vs[0].imm, t0 = cu->tc.vs[0].tag;
                cu->tc.vs[0] = cu->tc.vs[1];
                cu->tc.vs[1].kind = k0; cu->tc.vs[1].base_reg = b0;
                cu->tc.vs[1].disp = d0; cu->tc.vs[1].imm = i0; cu->tc.vs[1].tag = t0;
                break;
            }
            tc_flush_tos(&cu->tc);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
            x_load_jsval(c, X_RCX, X_R8,  X_R13, -16);
            x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
            x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
            break;
        case OP_nip: {
            int in_lp_nip = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -32); /* old sp[-2] to free */
            x_load_jsval(c, X_RCX, X_R8,  X_R13, -16); /* sp[-1] moves to sp[-2] */
            x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
            x_sub64_ri(c, X_R13, 16);
            if (!tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_nip)) {
                int32_t cont = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_TOP, pos, cont, -1, 0, 0);
                x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                tb_bind(c, cont);
            }
            break;
        }
        case OP_dup1: /* a b -> a a b */
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        case OP_dup2: /* a b -> a b a b */
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -32);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 32);
            break;
        case OP_insert2: /* obj a -> a obj a */
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16); /* a */
            x_load_jsval(c, X_RCX, X_R8,  X_R13, -32); /* obj */
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_store_jsval(c, X_R13, -16, X_RCX, X_R8);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;
        case OP_insert3: /* obj prop a -> a obj prop a */
            /* G5-3: Zero-shuffle fused `OP_insert3 + OP_put_array_el` (`last = a[i] = val` in NavierStokes!) */
            if (next_pos < bc_len && !tc_is_boundary(cu->tc.boundaries, next_pos) && bc[next_pos] == OP_put_array_el) {
                if (cu->tc.vs_depth == 2)
                    tc_vs_flush_bottom(&cu->tc);
                if (cu->tc.vs_depth == 1 &&
                    (cu->tc.vs[0].kind == TJIT_VS_F64_XMM0 || cu->tc.vs[0].kind == TJIT_VS_INT_RAX ||
                     cu->tc.vs[0].kind == TJIT_VS_CONST_IMM || cu->tc.vs[0].kind == TJIT_VS_VAL_REG)) {
                    uint8_t vk = cu->tc.vs[0].kind;
                    int32_t i3_done = tb_new_label(c), i3_fb = tb_new_label(c), i3_el_ok = tb_new_label(c);
                    int32_t i3_slow = tc_add_slow(&cu->tc, TJIT_SLOW_PUT_EL, next_pos, i3_done, -1, 0, 0);
                    int32_t i3_sres = tb_new_label(c);
                    cu->tc.stubs[cu->tc.stub_cnt - 1].resume_lbl = i3_sres;
                    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off; uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;

                    /* [R13 - 32] = obj, [R13 - 16] = idx; use ONLY R8, R9, R10, R11, RCX before commit so RAX/RDX/XMM0 stay intact! */
                    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, i3_fb);
                    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, i3_fb);
                    x_mov_rm(c, X_R8, X_R13, -32);
                    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, i3_fb);
                    x_mov32_rm(c, X_RCX, X_R13, -16);
                    x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
                    x_cmp32_rr(c, X_RCX, X_R10);
                    x_jcc(c, X_CC_AE, i3_fb);
                    x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
                    x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
                    x_jcc(c, X_CC_NE, i3_fb);
                    x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
                    x_jcc(c, X_CC_E, i3_fb);

                    x_shl64_ri(c, X_RCX, 4);
                    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
                    x_add64_rr(c, X_R9, X_RCX);
                    x_mov32_rm(c, X_R11, X_R9, 8);
                    x_test32_rr(c, X_R11, X_R11);
                    x_jcc(c, X_CC_NS, i3_el_ok);
                    x_mov_rm(c, X_R10, X_R9, 0);
                    x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, i3_fb);
                    x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
                    tb_bind(c, i3_el_ok);

                    /* Committed! Store val into [R9] AND keep val in vs[0]! */
                    if (vk == TJIT_VS_F64_XMM0) {
                        x_movsd_mr(c, X_R9, 0, 0);
                        x_mov_mi32(c, X_R9, 8, JS_TAG_FLOAT64);
                    } else if (vk == TJIT_VS_INT_RAX) {
                        x_mov32_mr(c, X_R9, 0, X_RAX);
                        x_mov_mi32(c, X_R9, 8, JS_TAG_INT);
                    } else if (vk == TJIT_VS_CONST_IMM) {
                        x_mov_mi32(c, X_R9, 0, cu->tc.vs[0].imm);
                        x_mov_mi32(c, X_R9, 8, cu->tc.vs[0].tag);
                    } else {
                        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                        x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
                    }
                    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
                    x_sub64_ri(c, X_R13, 32);
                    x_jmp(c, i3_done);

                    tb_bind(c, i3_fb);
                    /* Materialize full `a obj prop a` on [R13] and run TJIT_SLOW_PUT_EL! */
                    tc_emit_push_vslot_code(c, vk, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, cu->tc.vs[0].imm, cu->tc.vs[0].tag);
                    x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
                    x_load_jsval(c, X_RCX, X_R8,  X_R13, -32);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_store_jsval(c, X_R13, -16, X_RCX, X_R8);
                    x_load_jsval(c, X_RCX, X_R8,  X_R13, -48);
                    x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R13, -48, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, i3_slow);

                    tb_bind(c, i3_sres);
                    if (vk == TJIT_VS_F64_XMM0) {
                        x_sub64_ri(c, X_R13, 16);
                        x_movsd_rm(c, 0, X_R13, 0);
                    } else if (vk == TJIT_VS_INT_RAX) {
                        x_sub64_ri(c, X_R13, 16);
                        x_mov32_rm(c, X_RAX, X_R13, 0);
                    } else if (vk == TJIT_VS_CONST_IMM) {
                        x_sub64_ri(c, X_R13, 16);
                    } else {
                        x_sub64_ri(c, X_R13, 16);
                        x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                    }
                    tb_bind(c, i3_done);
                    next_pos = pos + 2;
                    break;
                }
            }
            tc_flush_tos(&cu->tc);
            x_load_jsval(c, X_RAX, X_RDX, X_R13, -16); /* a */
            x_load_jsval(c, X_RCX, X_R8,  X_R13, -32); /* prop */
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_store_jsval(c, X_R13, -16, X_RCX, X_R8);
            x_load_jsval(c, X_RCX, X_R8,  X_R13, -48); /* obj */
            x_store_jsval(c, X_R13, -32, X_RCX, X_R8);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, -48, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 16);
            break;

        /* Locals & Args */
        case OP_get_loc0_loc1:
            x_load_jsval(c, X_RAX, X_RDX, X_R14, 0);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
            x_load_jsval(c, X_RAX, X_RDX, X_R14, 16);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_store_jsval(c, X_R13, 16, X_RAX, X_RDX);
            x_add64_ri(c, X_R13, 32);
            break;
        case OP_get_loc0: case OP_get_loc1: case OP_get_loc2: case OP_get_loc3:
        case OP_get_loc8: case OP_get_loc:
        case OP_get_arg0: case OP_get_arg1: case OP_get_arg2: case OP_get_arg3:
        case OP_get_arg: {
            int is_a = (op >= OP_get_arg0 && op <= OP_get_arg3) || op == OP_get_arg;
            int breg = is_a ? X_R15 : X_R14;
            uint32_t idx = is_a ? ((op == OP_get_arg) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_get_arg0))
                                : ((op == OP_get_loc8) ? bc[pos + 1] :
                                   (op == OP_get_loc)  ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_get_loc0));
            if (tc_can_borrow_slot(&cu->tc, is_a, idx)) {
                TJitSlotEntry *se = tc_sc_find(&cu->tc, is_a, idx);
                if (se && se->ktag == TJIT_KTAG_F64) {
                    tc_vs_prepare_push_xmm0(&cu->tc);
                    if (se->xmm >= 4) {
                        x_movapd_xx(c, 0, se->xmm);
                    } else {
                        x_movsd_rm(c, 0, breg, (int32_t)(idx * 16));
                        if (!se->pinned) {
                            int xr = tc_sc_assign_xmm(&cu->tc, se);
                            if (xr >= 4) x_movapd_xx(c, xr, 0);
                        }
                    }
                    tc_vs_push_reg(&cu->tc, TJIT_VS_F64_XMM0);
                    break;
                }
                if (se && se->ktag == TJIT_KTAG_INT) {
                    tc_vs_prepare_push_rax(&cu->tc);
                    if (se->xmm >= 4) {
                        x_movd_rx(c, X_RAX, se->xmm);
                    } else {
                        x_mov32_rm(c, X_RAX, breg, (int32_t)(idx * 16));
                        if (!se->pinned) {
                            int xr = tc_sc_assign_xmm(&cu->tc, se);
                            if (xr >= 4) x_movd_xr(c, xr, X_RAX);
                        }
                    }
                    tc_vs_push_reg(&cu->tc, TJIT_VS_INT_RAX);
                    break;
                }
                if (se && se->ktag == TJIT_KTAG_BOOL) {
                    tc_vs_prepare_push_rax(&cu->tc);
                    x_mov32_rm(c, X_RAX, breg, (int32_t)(idx * 16));
                    tc_vs_push_reg(&cu->tc, TJIT_VS_BOOL_RAX);
                    break;
                }
                if (tc_is_borrow_push_pc(cu, pos)) {
                    tc_flush_tos(&cu->tc);
                    x_load_jsval(c, X_RAX, X_RDX, breg, (int32_t)(idx * 16));
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                } else {
                    tc_vs_push_borrow(&cu->tc, (uint8_t)breg, (int32_t)(idx * 16));
                }
            } else {
                tc_vs_prepare_push_rax(&cu->tc);
                x_load_jsval(c, X_RAX, X_RDX, breg, (int32_t)(idx * 16));
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                tc_vs_push_reg(&cu->tc, TJIT_VS_VAL_REG);
            }
            break;
        }
        case OP_put_loc0: case OP_put_loc1: case OP_put_loc2: case OP_put_loc3:
        case OP_put_loc8: case OP_put_loc:
        case OP_put_arg0: case OP_put_arg1: case OP_put_arg2: case OP_put_arg3:
        case OP_put_arg: {
            int is_a = (op >= OP_put_arg0 && op <= OP_put_arg3) || op == OP_put_arg;
            int breg = is_a ? X_R15 : X_R14;
            TJitSlowKind fk = is_a ? TJIT_SLOW_FREE_ARG : TJIT_SLOW_FREE_LOC;
            uint32_t idx = is_a ? ((op == OP_put_arg) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_put_arg0))
                                : ((op == OP_put_loc8) ? bc[pos + 1] :
                                   (op == OP_put_loc)  ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_put_loc0));
            int32_t disp = (int32_t)(idx * 16);
            TJitSlotEntry *se = tc_sc_get_or_alloc(&cu->tc, is_a, idx);
            int old_nonref = (se && tc_sc_ktag_is_nonref(se->ktag));

            if (cu->tc.vs_depth > 0) {
                int ti = --cu->tc.vs_depth;
                uint8_t tk = cu->tc.vs[ti].kind, tb_r = cu->tc.vs[ti].base_reg;
                int32_t td = cu->tc.vs[ti].disp, tim = cu->tc.vs[ti].imm, ttg = cu->tc.vs[ti].tag;
                tc_vs_unborrow_slot(&cu->tc, (uint8_t)breg, disp);
                if (cu->tc.vs_depth == 1) {
                    if (cu->tc.vs[0].kind == TJIT_VS_INT_XMM3) { x_movd_rx(c, X_R11, 3); /* wait: RAX may hold tk! normalize AFTER consuming tk */ }
                }
                if (tk == TJIT_VS_BORROW && tb_r == (uint8_t)breg && td == disp) {
                    tc_vs_normalize_single_xmm3(&cu->tc);
                    break;
                }
                /* Pinned Gear-A fast store (0 old-val load, 0 tag write, 0 free_if_ref!) */
                if (se && se->pinned) {
                    if (se->ktag == TJIT_KTAG_INT) {
                        if (tk == TJIT_VS_INT_RAX) {
                            x_mov32_mr(c, breg, disp, X_RAX);
                            x_movd_xr(c, se->xmm, X_RAX);
                        } else if (tk == TJIT_VS_CONST_IMM && ttg == JS_TAG_INT) {
                            x_mov_mi32(c, breg, disp, tim);
                            x_mov_ri32(c, X_RCX, tim);
                            x_movd_xr(c, se->xmm, X_RCX);
                        } else {
                            goto generic_put_vs;
                        }
                    } else if (se->ktag == TJIT_KTAG_F64) {
                        if (tk == TJIT_VS_F64_XMM0) {
                            x_movsd_mr(c, breg, disp, 0);
                            x_movapd_xx(c, se->xmm, 0);
                        } else if (tk == TJIT_VS_INT_RAX) {
                            x_cvtsi2sd(c, se->xmm, X_RAX);
                            x_movsd_mr(c, breg, disp, se->xmm);
                        } else if (tk == TJIT_VS_CONST_IMM && ttg == JS_TAG_INT) {
                            x_mov_ri32(c, X_RCX, tim);
                            x_cvtsi2sd(c, se->xmm, X_RCX);
                            x_movsd_mr(c, breg, disp, se->xmm);
                        } else {
                            goto generic_put_vs;
                        }
                    }
                    tc_vs_normalize_single_xmm3(&cu->tc);
                    break;
                }
            generic_put_vs: ;
                int in_lp_put = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
                uint8_t new_kt = TJIT_KTAG_UNKNOWN;
                if (tk == TJIT_VS_CONST_IMM) {
                    if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
                    x_mov_mi32(c, breg, disp, tim);
                    new_kt = (ttg == JS_TAG_INT) ? TJIT_KTAG_INT : (ttg == JS_TAG_BOOL ? TJIT_KTAG_BOOL : TJIT_KTAG_NONREF);
                    if (!(se && se->ktag == new_kt && new_kt != TJIT_KTAG_NONREF))
                        x_mov_mi32(c, breg, disp + 8, ttg);
                    if (se && !se->pinned) {
                        se->ktag = new_kt;
                        if (new_kt == TJIT_KTAG_INT) {
                            int xr = tc_sc_assign_xmm(&cu->tc, se);
                            if (xr >= 4) { x_mov_ri32(c, X_RCX, tim); x_movd_xr(c, xr, X_RCX); }
                        } else {
                            se->xmm = -1;
                        }
                    }
                } else if (tk == TJIT_VS_INT_RAX || tk == TJIT_VS_BOOL_RAX) {
                    x_mov32_rr(c, X_RCX, X_RAX);
                    if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
                    x_mov_mr(c, breg, disp, X_RCX);
                    new_kt = (tk == TJIT_VS_BOOL_RAX) ? TJIT_KTAG_BOOL : TJIT_KTAG_INT;
                    if (!(se && se->ktag == new_kt))
                        x_mov_mi32(c, breg, disp + 8, tk == TJIT_VS_BOOL_RAX ? JS_TAG_BOOL : JS_TAG_INT);
                    if (se && !se->pinned) {
                        se->ktag = new_kt;
                        if (new_kt == TJIT_KTAG_INT) {
                            int xr = tc_sc_assign_xmm(&cu->tc, se);
                            if (xr >= 4) x_movd_xr(c, xr, X_RCX);
                        } else {
                            se->xmm = -1;
                        }
                    }
                } else if (tk == TJIT_VS_F64_XMM0) {
                    if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
                    x_movsd_mr(c, breg, disp, 0);
                    if (!(se && se->ktag == TJIT_KTAG_F64))
                        x_mov_mi32(c, breg, disp + 8, JS_TAG_FLOAT64);
                    if (se && !se->pinned) {
                        se->ktag = TJIT_KTAG_F64;
                        int xr = tc_sc_assign_xmm(&cu->tc, se);
                        if (xr >= 4) x_movapd_xx(c, xr, 0);
                    }
                } else if (tk == TJIT_VS_VAL_REG) {
                    x_mov_rr(c, X_RCX, X_RAX);
                    x_mov32_rr(c, X_R8, X_RDX);
                    if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
                    x_store_jsval(c, breg, disp, X_RCX, X_R8);
                    if (se && se->pinned == 2 && se->xmm >= 4) {
                        if (se->ktag == TJIT_KTAG_F64) x_movq_xr(c, se->xmm, X_RCX);
                        else                           x_movd_xr(c, se->xmm, X_RCX);
                    } else if (se && !se->pinned) { se->valid = 0; se->xmm = -1; }
                } else if (tk == TJIT_VS_VAL_XMM3) {
                    if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
                    x_movdqu_mr(c, breg, disp, 3);
                    if (se && se->pinned == 2 && se->xmm >= 4) {
                        if (se->ktag == TJIT_KTAG_F64) x_movsd_rm(c, se->xmm, breg, disp);
                        else { x_mov32_rm(c, X_RCX, breg, disp); x_movd_xr(c, se->xmm, X_RCX); }
                    } else if (se && !se->pinned) { se->valid = 0; se->xmm = -1; }
                } else {
                    x_load_jsval(c, X_RCX, X_R8, tb_r, td);
                    x_dup_if_ref(c, X_RCX, X_R8, TJIT_RC_OFF);
                    if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
                    x_store_jsval(c, breg, disp, X_RCX, X_R8);
                    if (se && se->pinned == 2 && se->xmm >= 4) {
                        if (se->ktag == TJIT_KTAG_F64) x_movq_xr(c, se->xmm, X_RCX);
                        else                           x_movd_xr(c, se->xmm, X_RCX);
                    } else if (se && !se->pinned) { se->valid = 0; se->xmm = -1; }
                }
                if (!old_nonref) {
                    if (!tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_put)) {
                        int32_t cont = tb_new_label(c);
                        int32_t slow = tc_add_slow(&cu->tc, fk, pos, cont, -1, idx, 0);
                        tc_emit_free_loc_if_ref(c, X_RAX, X_RDX, is_a, slow);
                        tb_bind(c, cont);
                    }
                }
                if (!is_a && idx < 64u && !cu->has_aliased_slots &&
                    (!b->vardefs || !b->vardefs[b->arg_count + idx].is_captured)) {
                    if (tk == TJIT_VS_INT_RAX || tk == TJIT_VS_BOOL_RAX || tk == TJIT_VS_F64_XMM0 ||
                        (tk == TJIT_VS_CONST_IMM && ttg != JS_TAG_UNINITIALIZED))
                        cu->tdz_checked_mask |= (UINT64_C(1) << idx);
                    else
                        cu->tdz_checked_mask &= ~(UINT64_C(1) << idx);
                }
                tc_vs_normalize_single_xmm3(&cu->tc);
                break;
            }
            int in_lp_put_st = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
            x_sub64_ri(c, X_R13, 16);
            x_load_jsval(c, X_RCX, X_R8,  X_R13, 0);
            if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
            x_store_jsval(c, breg, disp, X_RCX, X_R8);
            if (se && !se->pinned) {
                se->valid = 0;
                se->xmm = -1;
            }
            if (!old_nonref) {
                if ((!se || !se->pinned) && tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_put_st)) {
                    /* emitted 5B call dec_rc_rax_stub */
                } else {
                    int32_t cont = tb_new_label(c);
                    int32_t slow = tc_add_slow(&cu->tc, fk, pos, cont, -1, idx, 0);
                    tc_emit_free_loc_if_ref(c, X_RAX, X_RDX, is_a, slow);
                    tb_bind(c, cont);
                }
            }
            if (!is_a && idx < 64u && !cu->has_aliased_slots &&
                (!b->vardefs || !b->vardefs[b->arg_count + idx].is_captured))
                cu->tdz_checked_mask &= ~(UINT64_C(1) << idx);
            if (se && se->pinned == 2 && se->xmm >= 4) {
                if (se->ktag == TJIT_KTAG_F64) x_movq_xr(c, se->xmm, X_RCX);
                else                           x_movd_xr(c, se->xmm, X_RCX);
            }
            break;
        }
        case OP_set_loc0: case OP_set_loc1: case OP_set_loc2: case OP_set_loc3:
        case OP_set_loc8: case OP_set_loc:
        case OP_set_arg0: case OP_set_arg1: case OP_set_arg2: case OP_set_arg3:
        case OP_set_arg: {
            int is_a = (op >= OP_set_arg0 && op <= OP_set_arg3) || op == OP_set_arg;
            int breg = is_a ? X_R15 : X_R14;
            TJitSlowKind fk = is_a ? TJIT_SLOW_FREE_ARG : TJIT_SLOW_FREE_LOC;
            uint32_t idx = is_a ? ((op == OP_set_arg) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_set_arg0))
                                : ((op == OP_set_loc8) ? bc[pos + 1] :
                                   (op == OP_set_loc)  ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_set_loc0));
            int32_t disp = (int32_t)(idx * 16);
            TJitSlotEntry *se = tc_sc_get_or_alloc(&cu->tc, is_a, idx);
            int old_nonref = (se && tc_sc_ktag_is_nonref(se->ktag));
            if (cu->tc.vs_depth > 0) {
                int ti = cu->tc.vs_depth - 1;
                uint8_t tk = cu->tc.vs[ti].kind;
                if (tk == TJIT_VS_CONST_IMM || tk == TJIT_VS_INT_RAX || tk == TJIT_VS_F64_XMM0) {
                    int32_t tim = cu->tc.vs[ti].imm, ttg = cu->tc.vs[ti].tag;
                    tc_vs_unborrow_slot(&cu->tc, (uint8_t)breg, disp);
                    int32_t cont = tb_new_label(c);
                    int32_t slow = old_nonref ? -1 : tc_add_slow(&cu->tc, fk, pos, cont, -1, idx, 0);
                    if (tk == TJIT_VS_CONST_IMM) {
                        if (!old_nonref) x_load_jsval(c, X_RCX, X_RDX, breg, disp);
                        x_mov_mi32(c, breg, disp, tim);
                        x_mov_mi32(c, breg, disp + 8, ttg);
                        if (se && se->pinned == 2 && se->xmm >= 4) {
                            if (se->ktag == TJIT_KTAG_F64) { x_mov_ri32(c, X_R8, tim); x_cvtsi2sd(c, se->xmm, X_R8); }
                            else { x_mov_ri32(c, X_R8, tim); x_movd_xr(c, se->xmm, X_R8); }
                        } else if (se && !se->pinned) {
                            se->ktag = (ttg == JS_TAG_INT) ? TJIT_KTAG_INT : (ttg == JS_TAG_BOOL ? TJIT_KTAG_BOOL : TJIT_KTAG_NONREF);
                            se->xmm = -1;
                        }
                    } else if (tk == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_R8, X_RAX);
                        if (!old_nonref) x_load_jsval(c, X_RCX, X_RDX, breg, disp);
                        x_mov_mr(c, breg, disp, X_R8);
                        if (!(se && se->ktag == TJIT_KTAG_INT))
                            x_mov_mi32(c, breg, disp + 8, JS_TAG_INT);
                        x_mov32_rr(c, X_RAX, X_R8);
                        if (se && se->pinned == 2 && se->xmm >= 4) {
                            x_movd_xr(c, se->xmm, X_RAX);
                        } else if (se && !se->pinned) {
                            se->ktag = TJIT_KTAG_INT;
                            int xr = tc_sc_assign_xmm(&cu->tc, se);
                            if (xr >= 4) x_movd_xr(c, xr, X_RAX);
                        }
                    } else {
                        if (!old_nonref) x_load_jsval(c, X_RCX, X_RDX, breg, disp);
                        x_movsd_mr(c, breg, disp, 0);
                        if (!(se && se->ktag == TJIT_KTAG_F64))
                            x_mov_mi32(c, breg, disp + 8, JS_TAG_FLOAT64);
                        if (se && se->pinned == 2 && se->xmm >= 4) {
                            x_movapd_xx(c, se->xmm, 0);
                        } else if (se && !se->pinned) {
                            se->ktag = TJIT_KTAG_F64;
                            int xr = tc_sc_assign_xmm(&cu->tc, se);
                            if (xr >= 4) x_movapd_xx(c, xr, 0);
                        }
                    }
                    if (!old_nonref) {
                        if (tk == TJIT_VS_INT_RAX) {
                            /* preserve EAX across free_if_ref! */
                            x_mov32_rr(c, X_R8, X_RAX);
                            x_mov_rr(c, X_RAX, X_RCX);
                            int32_t fr_c = tb_new_label(c);
                            if (slow >= 0) cu->tc.stubs[cu->tc.stub_cnt - 1].resume_lbl = fr_c;
                            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                            tb_bind(c, fr_c);
                            x_mov32_rr(c, X_RAX, X_R8);
                        } else {
                            x_mov_rr(c, X_RAX, X_RCX);
                            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                        }
                    }
                    tb_bind(c, cont);
                    break;
                } else if (tk == TJIT_VS_VAL_REG && tc_can_borrow_slot(&cu->tc, is_a, idx) &&
                           !(ti == 1 && cu->tc.vs[0].kind == TJIT_VS_BORROW &&
                             cu->tc.vs[0].base_reg == (uint8_t)breg && cu->tc.vs[0].disp == disp)) {
                    int32_t cont = tb_new_label(c);
                    uint8_t sp_x3 = (ti == 1 && tc_vs_uses_xmm3(cu->tc.vs[0].kind)) ? cu->tc.vs[0].kind : 0;
                    int32_t slow_res_sl = tb_new_label(c);
                    int32_t slow = old_nonref ? -1 : tc_add_slow(&cu->tc, fk, pos, sp_x3 ? slow_res_sl : cont, -1, idx, 0);
                    x_mov_rr(c, X_RCX, X_RAX);
                    x_mov32_rr(c, X_R8, X_RDX);
                    if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
                    x_store_jsval(c, breg, disp, X_RCX, X_R8);
                    if (se && se->pinned == 2 && se->xmm >= 4) {
                        if (se->ktag == TJIT_KTAG_F64) x_movq_xr(c, se->xmm, X_RCX);
                        else                           x_movd_xr(c, se->xmm, X_RCX);
                    } else if (se && !se->pinned) { se->valid = 0; se->xmm = -1; }
                    if (!old_nonref) {
                        if (sp_x3) {
                            int32_t do_sl = tb_new_label(c);
                            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, do_sl);
                            x_jmp(c, cont);
                            tb_bind(c, do_sl);
                            /* Save RAX:RDX across 128-bit XMM3 push! */
                            x_mov_mr(c, X_R13, 16, X_RAX);
                            x_mov_ri32(c, X_RCX, X_RDX);
                            tc_emit_push_vslot_code(c, sp_x3, 0, 0, 0, 0);
                            x_mov_rm(c, X_RAX, X_R13, 0);
                            x_mov32_rr(c, X_RDX, X_RCX);
                            x_jmp(c, slow);
                            tb_bind(c, slow_res_sl);
                            x_sub64_ri(c, X_R13, 16);
                            tc_emit_reload_xmm3_from_r13(c, sp_x3);
                        } else {
                            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow);
                        }
                    }
                    tb_bind(c, cont);
                    cu->tc.vs[ti].kind = TJIT_VS_BORROW;
                    cu->tc.vs[ti].base_reg = (uint8_t)breg;
                    cu->tc.vs[ti].disp = disp;
                    break;
                }
            }
            tc_flush_tos(&cu->tc);
            int in_lp_set_st = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
            x_load_jsval(c, X_RCX, X_R8, X_R13, -16);
            if (!is_a && idx < 64u) cu->tdz_checked_mask &= ~(UINT64_C(1) << idx);
            x_dup_if_ref(c, X_RCX, X_R8, TJIT_RC_OFF);
            if (!old_nonref) x_load_jsval(c, X_RAX, X_RDX, breg, disp);
            x_store_jsval(c, breg, disp, X_RCX, X_R8);
            if (se && !se->pinned) {
                se->valid = 0;
                se->xmm = -1;
            }
            if (!old_nonref) {
                if ((!se || !se->pinned) && tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_set_st)) {
                    /* emitted 5B call dec_rc_rax_stub */
                } else {
                    int32_t cont = tb_new_label(c);
                    int32_t slow = tc_add_slow(&cu->tc, fk, pos, cont, -1, idx, 0);
                    tc_emit_free_loc_if_ref(c, X_RAX, X_RDX, is_a, slow);
                    tb_bind(c, cont);
                }
            }
            if (se && se->pinned == 2 && se->xmm >= 4) {
                if (se->ktag == TJIT_KTAG_F64) x_movq_xr(c, se->xmm, X_RCX);
                else                           x_movd_xr(c, se->xmm, X_RCX);
            }
            break;
        }
        case OP_get_loc_check:
        case OP_put_loc_check:
        case OP_put_loc_check_init: {
            uint32_t idx = get_u16(bc + pos + 1);
            int tdz_trackable = (!cu->has_aliased_slots && idx < 64u &&
                                 (!b->vardefs || !b->vardefs[b->arg_count + idx].is_captured));
            int known_init = (tdz_trackable && (cu->tdz_checked_mask & (UINT64_C(1) << idx)));
            if (op == OP_get_loc_check && known_init) {
                if (tc_can_borrow_slot(&cu->tc, 0, idx)) {
                    TJitSlotEntry *se = tc_sc_find(&cu->tc, 0, idx);
                    if (se && se->ktag == TJIT_KTAG_F64) {
                        tc_vs_prepare_push_xmm0(&cu->tc);
                        if (se->xmm >= 4) x_movapd_xx(c, 0, se->xmm);
                        else              x_movsd_rm(c, 0, X_R14, (int32_t)(idx * 16));
                        tc_vs_push_reg(&cu->tc, TJIT_VS_F64_XMM0);
                        break;
                    }
                    if (se && se->ktag == TJIT_KTAG_INT) {
                        tc_vs_prepare_push_rax(&cu->tc);
                        if (se->xmm >= 4) x_movd_rx(c, X_RAX, se->xmm);
                        else              x_mov32_rm(c, X_RAX, X_R14, (int32_t)(idx * 16));
                        tc_vs_push_reg(&cu->tc, TJIT_VS_INT_RAX);
                        break;
                    }
                    if (se && se->ktag == TJIT_KTAG_BOOL) {
                        tc_vs_prepare_push_rax(&cu->tc);
                        x_mov32_rm(c, X_RAX, X_R14, (int32_t)(idx * 16));
                        tc_vs_push_reg(&cu->tc, TJIT_VS_BOOL_RAX);
                        break;
                    }
                    tc_vs_push_borrow(&cu->tc, X_R14, (int32_t)(idx * 16));
                } else {
                    tc_flush_tos(&cu->tc);
                    x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                }
                break;
            }
            uint8_t incoming_vs_kt = TJIT_KTAG_UNKNOWN;
            if (op != OP_get_loc_check && cu->tc.vs_depth > 0) {
                int vti = cu->tc.vs_depth - 1;
                uint8_t vtk = cu->tc.vs[vti].kind;
                if (vtk == TJIT_VS_INT_RAX) incoming_vs_kt = TJIT_KTAG_INT;
                else if (vtk == TJIT_VS_BOOL_RAX) incoming_vs_kt = TJIT_KTAG_BOOL;
                else if (vtk == TJIT_VS_F64_XMM0) incoming_vs_kt = TJIT_KTAG_F64;
                else if (vtk == TJIT_VS_CONST_IMM) {
                    int vtg = cu->tc.vs[vti].tag;
                    incoming_vs_kt = (vtg == JS_TAG_INT) ? TJIT_KTAG_INT :
                                     (vtg == JS_TAG_BOOL ? TJIT_KTAG_BOOL : TJIT_KTAG_NONREF);
                }
            }
            if (op != OP_get_loc_check) {
                tc_vs_unborrow_slot(&cu->tc, X_R14, (int32_t)(idx * 16));
            }
            tc_flush_tos(&cu->tc);
            TJitSlotEntry *es_chk = (op != OP_get_loc_check) ? tc_sc_get_or_alloc(&cu->tc, 0, idx) : NULL;
            int chk_old_nonref = (es_chk && tc_sc_ktag_is_nonref(es_chk->ktag));
            if (es_chk && !es_chk->pinned) {
                if (incoming_vs_kt != TJIT_KTAG_UNKNOWN) {
                    es_chk->ktag = incoming_vs_kt;
                    es_chk->xmm = -1;
                } else {
                    es_chk->valid = 0;
                    es_chk->xmm = -1;
                }
            }
            uint32_t mode = (op == OP_get_loc_check) ? 0 : (op == OP_put_loc_check) ? 1 : 2;
            int32_t cont = tb_new_label(c);
            int in_lp_chk = ((cu->loop_body_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
            if (mode == 0) {
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_LOC_CHECK, pos, cont, -1, idx, 0);
                x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
                x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                x_jcc(c, X_CC_E, slow);
                if (tc_can_borrow_slot(&cu->tc, 0, idx)) {
                    tc_vs_push_borrow(&cu->tc, X_R14, (int32_t)(idx * 16));
                } else {
                    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                }
            } else if (mode == 1) {
                if (known_init && chk_old_nonref) {
                    x_sub64_ri(c, X_R13, 16);
                    x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
                    x_store_jsval(c, X_R14, (int32_t)(idx * 16), X_RCX, X_R8);
                } else {
                    x_load_jsval(c, X_RAX, X_RDX, X_R14, (int32_t)(idx * 16));
                    if (!known_init) {
                        int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_LOC_CHECK, pos, cont, -1, idx, 1);
                        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
                        x_jcc(c, X_CC_E, slow);
                    }
                    x_sub64_ri(c, X_R13, 16);
                    x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
                    x_store_jsval(c, X_R14, (int32_t)(idx * 16), X_RCX, X_R8);
                    if (!chk_old_nonref) {
                        if (!tc_try_emit_compact_free_rax(&cu->tc, jrt, !in_lp_chk)) {
                            int32_t slow_free = tc_add_slow(&cu->tc, TJIT_SLOW_FREE_LOC, pos, cont, -1, idx, 0);
                            x_free_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF, slow_free);
                        }
                    }
                }
            } else {
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_LOC_CHECK, pos, cont, -1, idx, 2);
                x_cmp32_mi(c, X_R14, (int32_t)(idx * 16 + 8), JS_TAG_UNINITIALIZED);
                x_jcc(c, X_CC_NE, slow);
                x_sub64_ri(c, X_R13, 16);
                x_load_jsval(c, X_RCX, X_R8, X_R13, 0);
                x_store_jsval(c, X_R14, (int32_t)(idx * 16), X_RCX, X_R8);
            }
            if (tdz_trackable) {
                if (op == OP_get_loc_check)
                    cu->tdz_checked_mask |= (UINT64_C(1) << idx);
                else
                    cu->tdz_checked_mask &= ~(UINT64_C(1) << idx);
            }
            tb_bind(c, cont);
            break;
        }
        case OP_inc_loc:
        case OP_dec_loc: {
            uint32_t idx = bc[pos + 1];
            int32_t disp = (int32_t)(idx * 16);
            tc_vs_unborrow_slot(&cu->tc, X_R14, disp);
            tc_flush_tos(&cu->tc);
            TJitSlotEntry *se = tc_sc_find(&cu->tc, 0, idx);
            uint8_t idl_sp = (cu->dfg.valid) ? cu->dfg.spec_int_pc[pos] : 0u;
            int32_t cont = tb_new_label(c);
            if (se && se->ktag == TJIT_KTAG_INT) {
                int32_t ovf_lbl;
                if (idl_sp == 1u) {
                    ovf_lbl = tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, pos, -1, -1,
                                          idx | ((op == OP_dec_loc ? 1u : 0u) << 16),
                                          (next_pos << 4) | 1u);
                } else {
                    ovf_lbl = tc_add_slow(&cu->tc, TJIT_SLOW_INC_DEC_LOC, pos, cont, -1, idx,
                                          (uint32_t)(op == OP_dec_loc));
                }
                if (se->xmm >= 4) x_movd_rx(c, X_RAX, se->xmm);
                else              x_mov32_rm(c, X_RAX, X_R14, disp);
                if (op == OP_inc_loc) x_add32_ri(c, X_RAX, 1);
                else                  x_sub32_ri(c, X_RAX, 1);
                if (idl_sp != 2u)
                    x_jcc(c, X_CC_O, ovf_lbl);
                x_mov_mr(c, X_R14, disp, X_RAX);
                if (se->pinned || idl_sp) {
                    int xr = tc_sc_assign_xmm(&cu->tc, se);
                    if (xr >= 4) x_movd_xr(c, xr, X_RAX);
                } else {
                    se->valid = 0;
                    se->xmm = -1;
                }
                tb_bind(c, cont);
                break;
            }
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_INC_DEC_LOC, pos, cont, -1, idx,
                                       (uint32_t)(op == OP_dec_loc));
            if (se && !se->pinned) { se->valid = 0; se->xmm = -1; }
            int32_t do_idl = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R14, disp + 8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_E, do_idl);
            x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
            x_jcc(c, X_CC_NE, slow);
            tb_bind(c, do_idl);
            x_mov32_rm(c, X_RAX, X_R14, disp);
            if (op == OP_inc_loc) x_add32_ri(c, X_RAX, 1);
            else                  x_sub32_ri(c, X_RAX, 1);
            x_jcc(c, X_CC_O, slow);
            x_mov_mr(c, X_R14, disp, X_RAX);
            tb_bind(c, cont);
            break;
        }
        case OP_add_loc: {
            uint32_t idx = bc[pos + 1];
            int32_t disp = (int32_t)(idx * 16);
            TJitSlotEntry *se = tc_sc_find(&cu->tc, 0, idx);
            if (cu->tc.vs_depth == 2)
                tc_vs_flush_bottom(&cu->tc);
            uint8_t addl_sp = (cu->dfg.valid) ? cu->dfg.spec_int_pc[pos] : 0u;
            int32_t cont = tb_new_label(c);
            int32_t f64_tail = (addl_sp == 1u)
                                   ? tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, pos, -1, -1, idx, (next_pos << 4) | 2u)
                                   : tc_add_slow(&cu->tc, TJIT_SLOW_ADD_LOC_F64, pos, cont, -1, idx, 0);

            /* G5-3: VS-native OP_add_loc (`sum += expr` without touching [R13]!) */
            if (cu->tc.vs_depth == 1) {
                uint8_t vk = cu->tc.vs[0].kind;
                if (se && se->pinned && se->ktag == TJIT_KTAG_F64 &&
                    (vk == TJIT_VS_F64_XMM0 || vk == TJIT_VS_INT_RAX ||
                     (vk == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT))) {
                    if (vk == TJIT_VS_F64_XMM0) {
                        x_addsd(c, se->xmm, 0);
                    } else if (vk == TJIT_VS_INT_RAX) {
                        x_cvtsi2sd(c, 1, X_RAX);
                        x_addsd(c, se->xmm, 1);
                    } else {
                        x_mov_ri32(c, X_RCX, cu->tc.vs[0].imm);
                        x_cvtsi2sd(c, 1, X_RCX);
                        x_addsd(c, se->xmm, 1);
                    }
                    x_movsd_mr(c, X_R14, disp, se->xmm);
                    cu->tc.vs_depth = 0;
                    tb_bind(c, cont);
                    break;
                }
                if ((vk == TJIT_VS_INT_RAX || (vk == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT) ||
                     vk == TJIT_VS_BORROW || vk == TJIT_VS_VAL_REG) &&
                    !(vk == TJIT_VS_BORROW && cu->tc.vs[0].base_reg == X_R14 && cu->tc.vs[0].disp == disp)) {
                    int32_t push_fb = tb_new_label(c);
                    if (vk == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_RCX, X_RAX);
                    } else if (vk == TJIT_VS_CONST_IMM) {
                        x_mov_ri32(c, X_RCX, cu->tc.vs[0].imm);
                    } else if (vk == TJIT_VS_VAL_REG) {
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, push_fb);
                        x_mov32_rr(c, X_RCX, X_RAX);
                    } else {
                        x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                        x_jcc(c, X_CC_NE, push_fb);
                        x_mov32_rm(c, X_RCX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    }
                    if (se && se->ktag == TJIT_KTAG_INT) {
                        if (se->xmm >= 4) x_movd_rx(c, X_R11, se->xmm);
                        else              x_mov32_rm(c, X_R11, X_R14, disp);
                    } else {
                        x_cmp32_mi(c, X_R14, disp + 8, JS_TAG_INT);
                        x_jcc(c, X_CC_NE, push_fb);
                        x_mov32_rm(c, X_R11, X_R14, disp);
                    }
                    x_add32_rr(c, X_R11, X_RCX);
                    x_jcc(c, X_CC_O, push_fb);
                    x_mov32_mr(c, X_R14, disp, X_R11);
                    if (se && (se->pinned || addl_sp == 1u) && se->ktag == TJIT_KTAG_INT) {
                        int xr = tc_sc_assign_xmm(&cu->tc, se);
                        if (xr >= 4) x_movd_xr(c, xr, X_R11);
                    }
                    x_jmp(c, cont);

                    tb_bind(c, push_fb);
                    tc_emit_push_vslot_code(c, vk, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, cu->tc.vs[0].imm, cu->tc.vs[0].tag);
                    x_jmp(c, f64_tail);
                    tb_bind(c, cont);
                    if (se && !se->pinned && addl_sp != 1u) { se->valid = 0; se->xmm = -1; }
                    cu->tc.vs_depth = 0;
                    break;
                }
            }
            tc_flush_tos(&cu->tc);
            if (se && !se->pinned && addl_sp != 1u) { se->valid = 0; se->xmm = -1; }
            x_mov32_rm(c, X_RDX, X_R14, disp + 8);
            x_or32_rm(c, X_RDX, X_R13, -8);
            x_jcc(c, X_CC_NE, f64_tail);
            x_mov32_rm(c, X_RAX, X_R14, disp);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_add32_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_O, f64_tail);
            x_mov32_mr(c, X_R14, disp, X_RAX);
            if (se && (se->pinned || addl_sp == 1u) && se->ktag == TJIT_KTAG_INT) {
                int xr = tc_sc_assign_xmm(&cu->tc, se);
                if (xr >= 4) x_movd_xr(c, xr, X_RAX);
            }
            x_sub64_ri(c, X_R13, 16);
            tb_bind(c, cont);
            break;
        }

        /* Int32 & Float64 Arithmetic */
        case OP_add:
        case OP_sub:
        case OP_mul: {
            int32_t cont = tb_new_label(c);
            int32_t slow;
            if (op == OP_add) {
                slow = tc_add_slow(&cu->tc, TJIT_SLOW_ADD, pos, cont, -1, 0, 0);
            } else if (op == OP_sub) {
                slow = tc_add_slow(&cu->tc, TJIT_SLOW_SUB, pos, cont, -1, 0, 0);
            } else {
                slow = tc_add_slow(&cu->tc, TJIT_SLOW_MUL, pos, cont, -1, 0, 0);
            }
            /* G4-2: Constant-fold when both virtual slots are Int32 constants! */
            if (cu->tc.vs_depth == 2 &&
                cu->tc.vs[0].kind == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT &&
                cu->tc.vs[1].kind == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT) {
                int64_t a64 = cu->tc.vs[0].imm, b64 = cu->tc.vs[1].imm;
                int64_t r64 = (op == OP_add) ? (a64 + b64) : (op == OP_sub) ? (a64 - b64) : (a64 * b64);
                if (r64 >= INT32_MIN && r64 <= INT32_MAX && !(op == OP_mul && r64 == 0 && (a64 < 0 || b64 < 0))) {
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].imm = (int32_t)r64;
                    cu->tc.vs[0].tag = JS_TAG_INT;
                    tb_bind(c, cont);
                    break;
                }
            }
            /* G5-1b: Zero-branch SSE2 Float64 Reg-Reg ALU when at least one operand is known Float64! */
            if (cu->tc.vs_depth == 2) {
                uint8_t k0 = cu->tc.vs[0].kind, k1 = cu->tc.vs[1].kind;
                int b0_f64 = 0, b0_int = 0, b1_f64 = 0, b1_int = 0;
                int x_b0 = -1, x_b1 = -1;
                if (k0 == TJIT_VS_BORROW && (cu->tc.vs[0].base_reg == X_R14 || cu->tc.vs[0].base_reg == X_R15)) {
                    TJitSlotEntry *e0 = tc_sc_find(&cu->tc, cu->tc.vs[0].base_reg == X_R15, (uint32_t)cu->tc.vs[0].disp >> 4);
                    if (e0 && e0->ktag == TJIT_KTAG_F64) { b0_f64 = 1; x_b0 = e0->xmm; }
                    else if (e0 && e0->ktag == TJIT_KTAG_INT) { b0_int = 1; x_b0 = e0->xmm; }
                }
                if (k1 == TJIT_VS_BORROW && (cu->tc.vs[1].base_reg == X_R14 || cu->tc.vs[1].base_reg == X_R15)) {
                    TJitSlotEntry *e1 = tc_sc_find(&cu->tc, cu->tc.vs[1].base_reg == X_R15, (uint32_t)cu->tc.vs[1].disp >> 4);
                    if (e1 && e1->ktag == TJIT_KTAG_F64) { b1_f64 = 1; x_b1 = e1->xmm; }
                    else if (e1 && e1->ktag == TJIT_KTAG_INT) { b1_int = 1; x_b1 = e1->xmm; }
                }
                int lhs_known_num = (k0 == TJIT_VS_F64_XMM3 || k0 == TJIT_VS_F64_XMM0 || k0 == TJIT_VS_INT_XMM3 ||
                                     k0 == TJIT_VS_INT_RAX || (k0 == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT) ||
                                     b0_f64 || b0_int);
                int rhs_known_num = (k1 == TJIT_VS_F64_XMM0 || k1 == TJIT_VS_INT_RAX ||
                                     (k1 == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT) ||
                                     b1_f64 || b1_int);
                int any_f64 = (k0 == TJIT_VS_F64_XMM3 || k0 == TJIT_VS_F64_XMM0 || b0_f64 ||
                               k1 == TJIT_VS_F64_XMM0 || b1_f64);
                if (any_f64 && lhs_known_num && rhs_known_num) {
                    /* Load LHS into XMM1 (unless k1 != F64_XMM0 and k0 == F64_XMM0), RHS into XMM2, result into XMM0! */
                    if (k0 == TJIT_VS_F64_XMM3) x_movapd_xx(c, 1, 3);
                    else if (k0 == TJIT_VS_F64_XMM0) x_movapd_xx(c, 1, 0);
                    else if (b0_f64 && x_b0 >= 4) x_movapd_xx(c, 1, x_b0);
                    else if (b0_f64) x_movsd_rm(c, 1, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    else if (k0 == TJIT_VS_INT_XMM3) { x_movd_rx(c, X_RCX, 3); x_cvtsi2sd(c, 1, X_RCX); }
                    else if (k0 == TJIT_VS_INT_RAX) x_cvtsi2sd(c, 1, X_RAX);
                    else if (b0_int && x_b0 >= 4) { x_movd_rx(c, X_RCX, x_b0); x_cvtsi2sd(c, 1, X_RCX); }
                    else if (b0_int) x_cvtsi2sd_rm(c, 1, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    else { x_mov_ri32(c, X_RCX, cu->tc.vs[0].imm); x_cvtsi2sd(c, 1, X_RCX); }

                    int xr_rhs = 2;
                    if (k1 == TJIT_VS_F64_XMM0) xr_rhs = 0;
                    else if (b1_f64 && x_b1 >= 4) xr_rhs = x_b1;
                    else if (b1_f64) x_movsd_rm(c, 2, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                    else if (k1 == TJIT_VS_INT_RAX) x_cvtsi2sd(c, 2, X_RAX);
                    else if (b1_int && x_b1 >= 4) { x_movd_rx(c, X_RCX, x_b1); x_cvtsi2sd(c, 2, X_RCX); }
                    else if (b1_int) x_cvtsi2sd_rm(c, 2, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                    else { x_mov_ri32(c, X_RCX, cu->tc.vs[1].imm); x_cvtsi2sd(c, 2, X_RCX); }

                    if (op == OP_add)      x_addsd(c, 1, xr_rhs);
                    else if (op == OP_sub) x_subsd(c, 1, xr_rhs);
                    else                   x_mulsd(c, 1, xr_rhs);
                    x_movapd_xx(c, 0, 1);
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].kind = TJIT_VS_F64_XMM0;
                    tb_bind(c, cont);
                    break;
                }
                /* F64_XMM3 (+|-|*) VAL_REG (e.g. `lastX + x[++currentRow]` in NavierStokes!): zero [R13] stack! */
                if ((k0 == TJIT_VS_F64_XMM3 || b0_f64) && k1 == TJIT_VS_VAL_REG) {
                    int32_t vr_f = tb_new_label(c), vr_do = tb_new_label(c), vr_fb = tb_new_label(c), vr_sres = tb_new_label(c);
                    int32_t slow_vr = tc_add_slow(&cu->tc, (op == OP_add) ? TJIT_SLOW_ADD : (op == OP_sub ? TJIT_SLOW_SUB : TJIT_SLOW_MUL),
                                                  pos, vr_sres, -1, 1, 0);
                    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                    x_jcc(c, X_CC_E, vr_f);
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, vr_fb);
                    x_cvtsi2sd(c, 2, X_RAX);
                    x_jmp(c, vr_do);
                    tb_bind(c, vr_f);
                    x_movq_xr(c, 2, X_RAX);
                    tb_bind(c, vr_do);
                    if (k0 == TJIT_VS_F64_XMM3) x_movapd_xx(c, 0, 3);
                    else if (x_b0 >= 4)         x_movapd_xx(c, 0, x_b0);
                    else                        x_movsd_rm(c, 0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    if (op == OP_add)      x_addsd(c, 0, 2);
                    else if (op == OP_sub) x_subsd(c, 0, 2);
                    else                   x_mulsd(c, 0, 2);
                    /* Even better: if in Gear A AND op != OP_add (OP_sub / OP_mul ALWAYS produce Float64 in JS unless BigInt throws!),
                     * OR check RDX == JS_TAG_FLOAT64 on vr_sres -> F64_XMM0! Wait: only OP_add can return String; if vr_sres checks RDX == JS_TAG_FLOAT64 -> movq xmm0, rax! */
                    if (op != OP_add) {
                        x_jmp(c, cont);
                        tb_bind(c, vr_fb);
                        tc_emit_push_vslot_code(c, k0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, 0, 0);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                        x_jmp(c, slow_vr);
                        tb_bind(c, vr_sres);
                        x_sub64_ri(c, X_R13, 16);
                        x_movsd_rm(c, 0, X_R13, 0);
                        tb_bind(c, cont);
                        cu->tc.vs_depth = 1;
                        cu->tc.vs[0].kind = TJIT_VS_F64_XMM0;
                        break;
                    } else {
                        x_movq_rx(c, X_RAX, 0);
                        x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                        x_jmp(c, cont);
                        tb_bind(c, vr_fb);
                        tc_emit_push_vslot_code(c, k0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, 0, 0);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                        x_jmp(c, slow_vr);
                        tb_bind(c, vr_sres);
                        x_sub64_ri(c, X_R13, 16);
                        x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                        tb_bind(c, cont);
                        cu->tc.vs_depth = 1;
                        cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                        break;
                    }
                }
                /* VAL_REG (+|-|*) F64_XMM0 (e.g. `(lastX + x[row]) * invC` where LHS was VAL_REG and RHS is F64_XMM0!): */
                if (k0 == TJIT_VS_VAL_REG && (k1 == TJIT_VS_F64_XMM0 || b1_f64)) {
                    int32_t vr_f = tb_new_label(c), vr_do = tb_new_label(c), vr_fb = tb_new_label(c), vr_sres = tb_new_label(c);
                    int32_t slow_vr = tc_add_slow(&cu->tc, (op == OP_add) ? TJIT_SLOW_ADD : (op == OP_sub ? TJIT_SLOW_SUB : TJIT_SLOW_MUL),
                                                  pos, vr_sres, -1, 1, 0);
                    x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                    x_jcc(c, X_CC_E, vr_f);
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, vr_fb);
                    x_cvtsi2sd(c, 1, X_RAX);
                    x_jmp(c, vr_do);
                    tb_bind(c, vr_f);
                    x_movq_xr(c, 1, X_RAX);
                    tb_bind(c, vr_do);
                    int xr_r = (k1 == TJIT_VS_F64_XMM0) ? 0 : (x_b1 >= 4 ? x_b1 : 2);
                    if (xr_r == 2) x_movsd_rm(c, 2, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                    if (op == OP_add)      x_addsd(c, 1, xr_r);
                    else if (op == OP_sub) x_subsd(c, 1, xr_r);
                    else                   x_mulsd(c, 1, xr_r);
                    if (op != OP_add) {
                        x_movapd_xx(c, 0, 1);
                        x_jmp(c, cont);
                        tb_bind(c, vr_fb);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                        tc_emit_push_vslot_code(c, k1, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp, 0, 0);
                        x_jmp(c, slow_vr);
                        tb_bind(c, vr_sres);
                        x_sub64_ri(c, X_R13, 16);
                        x_movsd_rm(c, 0, X_R13, 0);
                        tb_bind(c, cont);
                        cu->tc.vs_depth = 1;
                        cu->tc.vs[0].kind = TJIT_VS_F64_XMM0;
                        break;
                    } else {
                        x_movq_rx(c, X_RAX, 1);
                        x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                        x_jmp(c, cont);
                        tb_bind(c, vr_fb);
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        x_add64_ri(c, X_R13, 16);
                        tc_emit_push_vslot_code(c, k1, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp, 0, 0);
                        x_jmp(c, slow_vr);
                        tb_bind(c, vr_sres);
                        x_sub64_ri(c, X_R13, 16);
                        x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                        tb_bind(c, cont);
                        cu->tc.vs_depth = 1;
                        cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                        break;
                    }
                }
                /* DFG-Lite v2 (2a): Compact Speculative INT32 ALU (zero vs2_f64 bloat + TJIT_VS_INT_RAX output!) */
                if (cu->dfg.valid && cu->dfg.spec_int_pc[pos] == 1u && (op == OP_add || op == OP_sub)) {
                    int l_i32 = (k0 == TJIT_VS_INT_XMM3 || k0 == TJIT_VS_INT_RAX ||
                                 (k0 == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT) || b0_int);
                    int r_i32 = (k1 == TJIT_VS_INT_RAX ||
                                 (k1 == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT) || b1_int);
                    if (l_i32 && r_i32) {
                        int32_t sp_ovf = tb_new_label(c);
                        int32_t sp_deopt = tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, pos, -1, -1,
                                                       (op == OP_sub) ? 1u : 0u, (next_pos << 4) | 3u);
                        if (k0 == TJIT_VS_INT_RAX || k1 == TJIT_VS_INT_RAX)
                            x_mov32_rr(c, X_R8, X_RAX);
                        if (k1 == TJIT_VS_INT_RAX) x_mov32_rr(c, X_RCX, X_R8);
                        else if (k1 == TJIT_VS_CONST_IMM) x_mov_ri32(c, X_RCX, cu->tc.vs[1].imm);
                        else if (x_b1 >= 4) x_movd_rx(c, X_RCX, x_b1);
                        else x_mov32_rm(c, X_RCX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                        if (k0 == TJIT_VS_INT_XMM3) x_movd_rx(c, X_RAX, 3);
                        else if (k0 == TJIT_VS_INT_RAX) x_mov32_rr(c, X_RAX, X_R8);
                        else if (k0 == TJIT_VS_CONST_IMM) x_mov_ri32(c, X_RAX, cu->tc.vs[0].imm);
                        else if (x_b0 >= 4) x_movd_rx(c, X_RAX, x_b0);
                        else x_mov32_rm(c, X_RAX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                        x_mov32_rr(c, X_R10, X_RAX);
                        if (op == OP_add) x_add32_rr(c, X_RAX, X_RCX);
                        else              x_sub32_rr(c, X_RAX, X_RCX);
                        x_jcc(c, X_CC_O, sp_ovf);
                        x_jmp(c, cont);
                        tb_bind(c, sp_ovf);
                        x_mov32_mr(c, X_R13, 0, X_R10);
                        x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                        x_mov32_mr(c, X_R13, 16, X_RCX);
                        x_mov_mi32(c, X_R13, 24, JS_TAG_INT);
                        x_add64_ri(c, X_R13, 32);
                        x_jmp(c, sp_deopt);
                        tb_bind(c, cont);
                        cu->tc.vs_depth = 1;
                        cu->tc.vs[0].kind = TJIT_VS_INT_RAX;
                        break;
                    }
                }
                /* Unified Int32 + SSE2 Float64 Reg-Reg / XMM3 ALU for ALL 2-slot VS combinations! */
                if ((k0 == TJIT_VS_INT_XMM3 || k0 == TJIT_VS_VAL_XMM3 || k0 == TJIT_VS_INT_RAX || k0 == TJIT_VS_VAL_REG || k0 == TJIT_VS_BORROW ||
                     (k0 == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT)) &&
                    (k1 == TJIT_VS_INT_RAX || k1 == TJIT_VS_VAL_REG || k1 == TJIT_VS_BORROW ||
                     (k1 == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT))) {
                    int32_t vs2_f64 = tb_new_label(c), cold_alu = tb_new_label(c), slow_res = tb_new_label(c);
                    int32_t slow2 = tc_add_slow(&cu->tc, (op == OP_add) ? TJIT_SLOW_ADD : (op == OP_sub ? TJIT_SLOW_SUB : TJIT_SLOW_MUL),
                                                pos, slow_res, -1, 1, 0);
                    /* Save RAX:RDX immutably into R8:R9 if either slot resides in RAX:RDX (at most one can!) */
                    if (k0 == TJIT_VS_INT_RAX || k0 == TJIT_VS_VAL_REG || k1 == TJIT_VS_INT_RAX || k1 == TJIT_VS_VAL_REG) {
                        x_mov_rr(c, X_R8, X_RAX);
                        if (k0 == TJIT_VS_VAL_REG || k1 == TJIT_VS_VAL_REG)
                            x_mov32_rr(c, X_R9, X_RDX);
                    }
                    /* 1) Fast Int32 path (uses RAX, RCX, R10; preserves R8:R9!) */
                    if (k1 == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_RCX, X_R8);
                    } else if (k1 == TJIT_VS_VAL_REG) {
                        x_test32_rr(c, X_R9, X_R9);
                        x_jcc(c, X_CC_NE, vs2_f64);
                        x_mov32_rr(c, X_RCX, X_R8);
                    } else if (k1 == TJIT_VS_CONST_IMM) {
                        x_mov_ri32(c, X_RCX, cu->tc.vs[1].imm);
                    } else {
                        if (b1_int && x_b1 >= 4) x_movd_rx(c, X_RCX, x_b1);
                        else if (b1_int)         x_mov32_rm(c, X_RCX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                        else {
                            x_cmp32_mi(c, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp + 8, JS_TAG_INT);
                            x_jcc(c, X_CC_NE, vs2_f64);
                            x_mov32_rm(c, X_RCX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                        }
                    }
                    if (k0 == TJIT_VS_INT_XMM3) {
                        x_movd_rx(c, X_RAX, 3);
                    } else if (k0 == TJIT_VS_VAL_XMM3) {
                        x_pshufd(c, 2, 3, 0xEE);
                        x_movd_rx(c, X_R10, 2);
                        x_test32_rr(c, X_R10, X_R10);
                        x_jcc(c, X_CC_NE, vs2_f64);
                        x_movd_rx(c, X_RAX, 3);
                    } else if (k0 == TJIT_VS_INT_RAX) {
                        x_mov32_rr(c, X_RAX, X_R8);
                    } else if (k0 == TJIT_VS_VAL_REG) {
                        x_test32_rr(c, X_R9, X_R9);
                        x_jcc(c, X_CC_NE, vs2_f64);
                        x_mov32_rr(c, X_RAX, X_R8);
                    } else if (k0 == TJIT_VS_CONST_IMM) {
                        x_mov_ri32(c, X_RAX, cu->tc.vs[0].imm);
                    } else {
                        if (b0_int && x_b0 >= 4) x_movd_rx(c, X_RAX, x_b0);
                        else if (b0_int)         x_mov32_rm(c, X_RAX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                        else {
                            x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                            x_jcc(c, X_CC_NE, vs2_f64);
                            x_mov32_rm(c, X_RAX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                        }
                    }
                    if (op == OP_add)      { x_add32_rr(c, X_RAX, X_RCX); x_jcc(c, X_CC_O, vs2_f64); }
                    else if (op == OP_sub) { x_sub32_rr(c, X_RAX, X_RCX); x_jcc(c, X_CC_O, vs2_f64); }
                    else {
                        x_mov32_rr(c, X_R10, X_RAX);
                        x_or32_rr(c, X_R10, X_RCX);
                        x_imul32_rr(c, X_RAX, X_RCX);
                        x_jcc(c, X_CC_O, vs2_f64);
                        int32_t mok = tb_new_label(c);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_NE, mok);
                        x_test32_rr(c, X_R10, X_R10);
                        x_jcc(c, X_CC_S, vs2_f64);
                        tb_bind(c, mok);
                    }
                    x_movsxd(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, cont);

                    tb_bind(c, vs2_f64);
                    if (k0 == TJIT_VS_INT_XMM3) {
                        x_movd_rx(c, X_RAX, 3);
                        x_cvtsi2sd(c, 1, X_RAX);
                    } else if (k0 == TJIT_VS_VAL_XMM3) {
                        int32_t lx_f = tb_new_label(c), lx_ok = tb_new_label(c);
                        x_pshufd(c, 2, 3, 0xEE);
                        x_movd_rx(c, X_R10, 2);
                        x_cmp32_ri(c, X_R10, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, lx_f);
                        x_test32_rr(c, X_R10, X_R10);
                        x_jcc(c, X_CC_NE, cold_alu);
                        x_movd_rx(c, X_RAX, 3);
                        x_cvtsi2sd(c, 1, X_RAX);
                        x_jmp(c, lx_ok);
                        tb_bind(c, lx_f);
                        x_movapd_xx(c, 1, 3);
                        tb_bind(c, lx_ok);
                    } else if (k0 == TJIT_VS_INT_RAX) {
                        x_cvtsi2sd(c, 1, X_R8);
                    } else if (k0 == TJIT_VS_VAL_REG) {
                        int32_t l_f = tb_new_label(c), l_ok = tb_new_label(c);
                        x_cmp32_ri(c, X_R9, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, l_f);
                        x_test32_rr(c, X_R9, X_R9);
                        x_jcc(c, X_CC_NE, cold_alu);
                        x_cvtsi2sd(c, 1, X_R8);
                        x_jmp(c, l_ok);
                        tb_bind(c, l_f);
                        x_movq_xr(c, 1, X_R8);
                        tb_bind(c, l_ok);
                    } else if (k0 == TJIT_VS_CONST_IMM) {
                        x_mov_ri32(c, X_RAX, cu->tc.vs[0].imm);
                        x_cvtsi2sd(c, 1, X_RAX);
                    } else if (b0_int) {
                        if (x_b0 >= 4) { x_movd_rx(c, X_RAX, x_b0); x_cvtsi2sd(c, 1, X_RAX); }
                        else           x_cvtsi2sd_rm(c, 1, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    } else {
                        int32_t l_f = tb_new_label(c), l_ok = tb_new_label(c);
                        x_mov32_rm(c, X_RAX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8);
                        x_cmp32_ri(c, X_RAX, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, l_f);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_NE, cold_alu);
                        x_cvtsi2sd_rm(c, 1, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                        x_jmp(c, l_ok);
                        tb_bind(c, l_f);
                        x_movsd_rm(c, 1, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                        tb_bind(c, l_ok);
                    }

                    if (k1 == TJIT_VS_INT_RAX) {
                        x_cvtsi2sd(c, 2, X_R8);
                    } else if (k1 == TJIT_VS_VAL_REG) {
                        int32_t r_f = tb_new_label(c), r_ok = tb_new_label(c);
                        x_cmp32_ri(c, X_R9, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, r_f);
                        x_test32_rr(c, X_R9, X_R9);
                        x_jcc(c, X_CC_NE, cold_alu);
                        x_cvtsi2sd(c, 2, X_R8);
                        x_jmp(c, r_ok);
                        tb_bind(c, r_f);
                        x_movq_xr(c, 2, X_R8);
                        tb_bind(c, r_ok);
                    } else if (k1 == TJIT_VS_CONST_IMM) {
                        x_mov_ri32(c, X_RCX, cu->tc.vs[1].imm);
                        x_cvtsi2sd(c, 2, X_RCX);
                    } else if (b1_int) {
                        if (x_b1 >= 4) { x_movd_rx(c, X_RCX, x_b1); x_cvtsi2sd(c, 2, X_RCX); }
                        else           x_cvtsi2sd_rm(c, 2, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                    } else {
                        int32_t r_f = tb_new_label(c), r_ok = tb_new_label(c);
                        x_mov32_rm(c, X_RCX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp + 8);
                        x_cmp32_ri(c, X_RCX, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_E, r_f);
                        x_test32_rr(c, X_RCX, X_RCX);
                        x_jcc(c, X_CC_NE, cold_alu);
                        x_cvtsi2sd_rm(c, 2, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                        x_jmp(c, r_ok);
                        tb_bind(c, r_f);
                        x_movsd_rm(c, 2, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                        tb_bind(c, r_ok);
                    }
                    if (op == OP_add)      x_addsd(c, 1, 2);
                    else if (op == OP_sub) x_subsd(c, 1, 2);
                    else                   x_mulsd(c, 1, 2);
                    x_movq_rx(c, X_RAX, 1);
                    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                    x_jmp(c, cont);

                    /* 3) Cold non-numeric path: write R8:R9 BEFORE tc_emit_push_vslot_code (which uses RCX/R8 as scratch)! */
                    tb_bind(c, cold_alu);
                    if (k1 == TJIT_VS_VAL_REG) {
                        x_store_jsval(c, X_R13, 16, X_R8, X_R9);
                        tc_emit_push_vslot_code(c, k0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, cu->tc.vs[0].imm, cu->tc.vs[0].tag);
                        x_add64_ri(c, X_R13, 16);
                    } else if (k1 == TJIT_VS_INT_RAX) {
                        x_mov32_mr(c, X_R13, 16, X_R8);
                        x_mov_mi32(c, X_R13, 24, JS_TAG_INT);
                        tc_emit_push_vslot_code(c, k0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, cu->tc.vs[0].imm, cu->tc.vs[0].tag);
                        x_add64_ri(c, X_R13, 16);
                    } else {
                        if (k0 == TJIT_VS_VAL_REG) {
                            x_store_jsval(c, X_R13, 0, X_R8, X_R9);
                            x_add64_ri(c, X_R13, 16);
                        } else if (k0 == TJIT_VS_INT_RAX) {
                            x_mov32_mr(c, X_R13, 0, X_R8);
                            x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                            x_add64_ri(c, X_R13, 16);
                        } else {
                            tc_emit_push_vslot_code(c, k0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, cu->tc.vs[0].imm, cu->tc.vs[0].tag);
                        }
                        tc_emit_push_vslot_code(c, k1, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp, cu->tc.vs[1].imm, cu->tc.vs[1].tag);
                    }
                    x_jmp(c, slow2);
                    tb_bind(c, slow_res);
                    x_sub64_ri(c, X_R13, 16);
                    x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                    tb_bind(c, cont);
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                    break;
                }
            }
            /* G4-2: Zero-stack register ALU when vs_depth == 2 (VAL_REG / INT_RAX / BORROW) + (CONST_IMM(INT) / BORROW)! */
            if (cu->tc.vs_depth == 2 &&
                (cu->tc.vs[0].kind == TJIT_VS_INT_RAX || cu->tc.vs[0].kind == TJIT_VS_VAL_REG || cu->tc.vs[0].kind == TJIT_VS_BORROW) &&
                ((cu->tc.vs[1].kind == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT) || cu->tc.vs[1].kind == TJIT_VS_BORROW)) {
                int32_t cold_alu = tb_new_label(c), slow_res = tb_new_label(c);
                int32_t slow2 = tc_add_slow(&cu->tc, (op == OP_add) ? TJIT_SLOW_ADD : (op == OP_sub ? TJIT_SLOW_SUB : TJIT_SLOW_MUL),
                                            pos, slow_res, -1, 1, 0);
                if (cu->tc.vs[0].kind == TJIT_VS_VAL_REG) {
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, cold_alu);
                    x_mov32_rr(c, X_R11, X_RAX);
                } else if (cu->tc.vs[0].kind == TJIT_VS_INT_RAX) {
                    x_mov32_rr(c, X_R11, X_RAX);
                } else {
                    x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, cold_alu);
                    x_mov32_rm(c, X_RAX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    x_mov32_rr(c, X_R11, X_RAX);
                }
                if (cu->tc.vs[1].kind == TJIT_VS_CONST_IMM) {
                    int32_t rim = cu->tc.vs[1].imm;
                    if (op == OP_add)      { x_add32_ri(c, X_RAX, rim); x_jcc(c, X_CC_O, cold_alu); }
                    else if (op == OP_sub) { x_sub32_ri(c, X_RAX, rim); x_jcc(c, X_CC_O, cold_alu); }
                    else {
                        x_mov_ri32(c, X_RCX, rim);
                        x_mov32_rr(c, X_R10, X_RAX);
                        x_or32_rr(c, X_R10, X_RCX);
                        x_imul32_rr(c, X_RAX, X_RCX);
                        x_jcc(c, X_CC_O, cold_alu);
                        int32_t mok = tb_new_label(c);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_NE, mok);
                        x_test32_rr(c, X_R10, X_R10);
                        x_jcc(c, X_CC_S, cold_alu);
                        tb_bind(c, mok);
                    }
                    x_movsxd(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, cont);
                    tb_bind(c, cold_alu);
                    if (cu->tc.vs[0].kind == TJIT_VS_VAL_REG) {
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        /* Note: if RDX == 0 overflowed add/sub/imul, R11 holds original int32! */
                        int32_t vreg_non_i32 = tb_new_label(c);
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, vreg_non_i32);
                        x_mov32_mr(c, X_R13, 0, X_R11);
                        tb_bind(c, vreg_non_i32);
                        x_add64_ri(c, X_R13, 16);
                    } else if (cu->tc.vs[0].kind == TJIT_VS_INT_RAX) {
                        x_mov32_mr(c, X_R13, 0, X_R11);
                        x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                        x_add64_ri(c, X_R13, 16);
                    } else {
                        tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, 0, 0);
                    }
                    x_mov_mi32(c, X_R13, 0, rim);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow2);
                } else {
                    x_cmp32_mi(c, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp + 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, cold_alu);
                    x_mov32_rm(c, X_RCX, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp);
                    if (op == OP_add)      { x_add32_rr(c, X_RAX, X_RCX); x_jcc(c, X_CC_O, cold_alu); }
                    else if (op == OP_sub) { x_sub32_rr(c, X_RAX, X_RCX); x_jcc(c, X_CC_O, cold_alu); }
                    else {
                        x_mov32_rr(c, X_R10, X_RAX);
                        x_or32_rr(c, X_R10, X_RCX);
                        x_imul32_rr(c, X_RAX, X_RCX);
                        x_jcc(c, X_CC_O, cold_alu);
                        int32_t mok = tb_new_label(c);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_NE, mok);
                        x_test32_rr(c, X_R10, X_R10);
                        x_jcc(c, X_CC_S, cold_alu);
                        tb_bind(c, mok);
                    }
                    x_movsxd(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, cont);
                    tb_bind(c, cold_alu);
                    if (cu->tc.vs[0].kind == TJIT_VS_VAL_REG) {
                        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                        int32_t vreg_non_i32 = tb_new_label(c);
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, vreg_non_i32);
                        x_mov32_mr(c, X_R13, 0, X_R11);
                        tb_bind(c, vreg_non_i32);
                        x_add64_ri(c, X_R13, 16);
                    } else if (cu->tc.vs[0].kind == TJIT_VS_INT_RAX) {
                        x_mov32_mr(c, X_R13, 0, X_R11);
                        x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                        x_add64_ri(c, X_R13, 16);
                    } else {
                        tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, 0, 0);
                    }
                    tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[1].base_reg, cu->tc.vs[1].disp, 0, 0);
                    x_jmp(c, slow2);
                }
                tb_bind(c, slow_res);
                x_sub64_ri(c, X_R13, 16);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                tb_bind(c, cont);
                cu->tc.vs_depth = 1;
                cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                break;
            }
            /* If vs_depth == 2, flush bottom so vs_depth == 1 with RHS in vs[0] */
            if (cu->tc.vs_depth == 2)
                tc_vs_flush_bottom(&cu->tc);
            if (cu->dfg.valid && cu->dfg.spec_int_pc[pos] == 1u && (op == OP_add || op == OP_sub)) {
                tc_flush_tos(&cu->tc);
                int32_t sp_deopt = tc_add_slow(&cu->tc, TJIT_SLOW_SPEC_DEOPT, pos, -1, -1,
                                               (op == OP_sub) ? 1u : 0u, (next_pos << 4) | 3u);
                x_cmp32_mi(c, X_R13, -24, JS_TAG_INT);
                x_jcc(c, X_CC_NE, sp_deopt);
                x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, sp_deopt);
                x_mov32_rm(c, X_RAX, X_R13, -32);
                x_mov32_rm(c, X_RCX, X_R13, -16);
                if (op == OP_add) x_add32_rr(c, X_RAX, X_RCX);
                else              x_sub32_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_O, sp_deopt);
                x_sub64_ri(c, X_R13, 32);
                cu->tc.vs_depth = 1;
                cu->tc.vs[0].kind = TJIT_VS_INT_RAX;
                tb_bind(c, cont);
                break;
            }
            if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT) {
                x_mov_ri32(c, X_RAX, cu->tc.vs[0].imm);
                cu->tc.vs[0].kind = TJIT_VS_INT_RAX;
            }
            if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_VAL_REG) {
                int32_t vr1_f64 = tb_new_label(c), vr1_cold = tb_new_label(c), vr1_sres = tb_new_label(c);
                int32_t vr1_sl = tc_add_slow(&cu->tc, (op == OP_add) ? TJIT_SLOW_ADD : (op == OP_sub ? TJIT_SLOW_SUB : TJIT_SLOW_MUL),
                                             pos, vr1_sres, -1, 1, 0);
                x_mov_rr(c, X_R11, X_RAX); /* full 64-bit save of RHS payload */
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, vr1_f64);
                x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
                x_jcc(c, X_CC_NE, vr1_f64);
                x_mov32_rm(c, X_RAX, X_R13, -16);
                if (op == OP_add)      { x_add32_rr(c, X_RAX, X_R11); x_jcc(c, X_CC_O, vr1_f64); }
                else if (op == OP_sub) { x_sub32_rr(c, X_RAX, X_R11); x_jcc(c, X_CC_O, vr1_f64); }
                else {
                    x_mov32_rr(c, X_R10, X_RAX);
                    x_or32_rr(c, X_R10, X_R11);
                    x_imul32_rr(c, X_RAX, X_R11);
                    x_jcc(c, X_CC_O, vr1_f64);
                    int32_t m_ok1 = tb_new_label(c);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, m_ok1);
                    x_test32_rr(c, X_R10, X_R10);
                    x_jcc(c, X_CC_S, vr1_f64);
                    tb_bind(c, m_ok1);
                }
                x_sub64_ri(c, X_R13, 16);
                x_movsxd(c, X_RAX, X_RAX);
                x_xor32_rr(c, X_RDX, X_RDX);
                x_jmp(c, cont);

                tb_bind(c, vr1_f64);
                int32_t r1_f = tb_new_label(c), r1_ok = tb_new_label(c);
                int32_t l1_f = tb_new_label(c), l1_ok = tb_new_label(c);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_E, r1_f);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, vr1_cold);
                x_cvtsi2sd(c, 2, X_R11);
                x_jmp(c, r1_ok);
                tb_bind(c, r1_f);
                x_movq_xr(c, 2, X_R11);
                tb_bind(c, r1_ok);

                x_mov32_rm(c, X_RCX, X_R13, -8);
                x_cmp32_ri(c, X_RCX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_E, l1_f);
                x_test32_rr(c, X_RCX, X_RCX);
                x_jcc(c, X_CC_NE, vr1_cold);
                x_cvtsi2sd_rm(c, 1, X_R13, -16);
                x_jmp(c, l1_ok);
                tb_bind(c, l1_f);
                x_movsd_rm(c, 1, X_R13, -16);
                tb_bind(c, l1_ok);

                if (op == OP_add)      x_addsd(c, 1, 2);
                else if (op == OP_sub) x_subsd(c, 1, 2);
                else                   x_mulsd(c, 1, 2);
                x_sub64_ri(c, X_R13, 16);
                x_movq_rx(c, X_RAX, 1);
                x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                x_jmp(c, cont);

                tb_bind(c, vr1_cold);
                x_store_jsval(c, X_R13, 0, X_R11, X_RDX);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, vr1_sl);
                tb_bind(c, vr1_sres);
                x_sub64_ri(c, X_R13, 16);
                x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                tb_bind(c, cont);
                cu->tc.vs_depth = 1;
                cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                break;
            }
            if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_INT_RAX) {
                int32_t f64_lbl = tb_new_label(c), tos_a_f64 = tb_new_label(c), tos_a_ok = tb_new_label(c);
                int32_t flush_slow = tb_new_label(c);
                x_mov32_rr(c, X_R11, X_RAX); /* preserve RHS int32 for flush_slow/f64 */
                x_mov32_rm(c, X_RDX, X_R13, -8);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, f64_lbl);
                x_mov32_rm(c, X_RAX, X_R13, -16);
                if (op == OP_add)      x_add32_rr(c, X_RAX, X_R11);
                else if (op == OP_sub) x_sub32_rr(c, X_RAX, X_R11);
                else {
                    x_mov32_rr(c, X_R10, X_RAX);
                    x_or32_rr(c, X_R10, X_R11);
                    x_imul32_rr(c, X_RAX, X_R11);
                    x_jcc(c, X_CC_O, f64_lbl);
                    int32_t mul_ok = tb_new_label(c);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, mul_ok);
                    x_test32_rr(c, X_R10, X_R10);
                    x_jcc(c, X_CC_S, f64_lbl);
                    tb_bind(c, mul_ok);
                }
                if (op != OP_mul)
                    x_jcc(c, X_CC_O, f64_lbl);
                x_mov32_mr(c, X_R13, -16, X_RAX);
                x_jmp(c, cont);

                tb_bind(c, f64_lbl);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_E, tos_a_f64);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, flush_slow);
                x_mov32_rm(c, X_RAX, X_R13, -16);
                x_cvtsi2sd(c, 1, X_RAX);
                x_jmp(c, tos_a_ok);
                tb_bind(c, tos_a_f64);
                x_mov_rm(c, X_RAX, X_R13, -16);
                x_movq_xr(c, 1, X_RAX);
                tb_bind(c, tos_a_ok);
                x_cvtsi2sd(c, 2, X_R11);
                if (op == OP_add)      x_addsd(c, 1, 2);
                else if (op == OP_sub) x_subsd(c, 1, 2);
                else                   x_mulsd(c, 1, 2);
                x_movq_rx(c, X_RAX, 1);
                x_mov_mr(c, X_R13, -16, X_RAX);
                x_mov_mi32(c, X_R13, -8, JS_TAG_FLOAT64);
                x_jmp(c, cont);

                tb_bind(c, flush_slow);
                x_mov32_mr(c, X_R13, 0, X_R11);
                x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, slow);

                tb_bind(c, cont);
                cu->tc.vs_depth = 0;
                break;
            } else if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_F64_XMM0) {
                int32_t a_f64 = tb_new_label(c), a_ok = tb_new_label(c);
                int32_t flush_slow = tb_new_label(c);
                x_mov32_rm(c, X_RDX, X_R13, -8);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_E, a_f64);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, flush_slow);
                x_mov32_rm(c, X_RAX, X_R13, -16);
                x_cvtsi2sd(c, 1, X_RAX);
                x_jmp(c, a_ok);
                tb_bind(c, a_f64);
                x_mov_rm(c, X_RAX, X_R13, -16);
                x_movq_xr(c, 1, X_RAX);
                tb_bind(c, a_ok);
                if (op == OP_add)      x_addsd(c, 1, 0);
                else if (op == OP_sub) x_subsd(c, 1, 0);
                else                   x_mulsd(c, 1, 0);
                x_sub64_ri(c, X_R13, 16);
                if (op != OP_add) {
                    int32_t sres_f = tb_new_label(c);
                    cu->tc.stubs[cu->tc.stub_cnt - 1].resume_lbl = sres_f;
                    x_movapd_xx(c, 0, 1);
                    x_jmp(c, cont);
                    tb_bind(c, flush_slow);
                    x_movsd_mr(c, X_R13, 0, 0);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow);
                    tb_bind(c, sres_f);
                    x_sub64_ri(c, X_R13, 16);
                    x_movsd_rm(c, 0, X_R13, 0);
                    tb_bind(c, cont);
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].kind = TJIT_VS_F64_XMM0;
                    break;
                } else {
                    int32_t sres_v = tb_new_label(c);
                    cu->tc.stubs[cu->tc.stub_cnt - 1].resume_lbl = sres_v;
                    x_movq_rx(c, X_RAX, 1);
                    x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
                    x_jmp(c, cont);
                    tb_bind(c, flush_slow);
                    x_movsd_mr(c, X_R13, 0, 0);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow);
                    tb_bind(c, sres_v);
                    x_sub64_ri(c, X_R13, 16);
                    x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                    tb_bind(c, cont);
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                    break;
                }
            }
            tc_flush_tos(&cu->tc);
            int32_t f64_lbl = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_mov32_rm(c, X_R8,  X_R13, -8);
            x_mov32_rr(c, X_R9, X_RDX);
            x_or32_rr(c, X_R9, X_R8);
            x_test32_rr(c, X_R9, X_R9);
            x_jcc(c, X_CC_NE, f64_lbl);
            /* Both int32 */
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            if (op == OP_add)      x_add32_rr(c, X_RAX, X_RCX);
            else if (op == OP_sub) x_sub32_rr(c, X_RAX, X_RCX);
            else {
                /* check -0 edge: if result==0 && (a<0 || b<0) -> slow */
                x_mov32_rr(c, X_R10, X_RAX);
                x_or32_rr(c, X_R10, X_RCX);
                x_imul32_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_O, f64_lbl);
                int32_t mul_ok = tb_new_label(c);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_NE, mul_ok);
                x_test32_rr(c, X_R10, X_R10);
                x_jcc(c, X_CC_S, f64_lbl);
                tb_bind(c, mul_ok);
            }
            if (op != OP_mul)
                x_jcc(c, X_CC_O, f64_lbl);
            x_mov32_mr(c, X_R13, -32, X_RAX);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);

            /* Float64 or Mixed Int32+Float64 fast path (SSE2) */
            tb_bind(c, f64_lbl);
            {
                int32_t a_f64 = tb_new_label(c), a_ok = tb_new_label(c);
                int32_t b_f64 = tb_new_label(c), b_ok = tb_new_label(c);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_E, a_f64);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, slow);
                x_mov32_rm(c, X_RAX, X_R13, -32);
                x_cvtsi2sd(c, 1, X_RAX);
                x_jmp(c, a_ok);
                tb_bind(c, a_f64);
                x_mov_rm(c, X_RAX, X_R13, -32);
                x_movq_xr(c, 1, X_RAX);
                tb_bind(c, a_ok);

                x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_E, b_f64);
                x_test32_rr(c, X_R8, X_R8);
                x_jcc(c, X_CC_NE, slow);
                x_mov32_rm(c, X_RCX, X_R13, -16);
                x_cvtsi2sd(c, 2, X_RCX);
                x_jmp(c, b_ok);
                tb_bind(c, b_f64);
                x_mov_rm(c, X_RCX, X_R13, -16);
                x_movq_xr(c, 2, X_RCX);
                tb_bind(c, b_ok);
            }
            if (op == OP_add)      x_addsd(c, 1, 2);
            else if (op == OP_sub) x_subsd(c, 1, 2);
            else                   x_mulsd(c, 1, 2);
            x_movq_rx(c, X_RAX, 1);
            x_mov_mr(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
            x_sub64_ri(c, X_R13, 16);
            tb_bind(c, cont);
            break;
        }
        case OP_div: {
            if (cu->tc.vs_depth == 2) {
                uint8_t k0 = cu->tc.vs[0].kind, k1 = cu->tc.vs[1].kind;
                int l_ok = (k0 == TJIT_VS_F64_XMM3 || k0 == TJIT_VS_F64_XMM0 || k0 == TJIT_VS_INT_XMM3 ||
                            k0 == TJIT_VS_INT_RAX || (k0 == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT));
                int r_ok = (k1 == TJIT_VS_F64_XMM0 || k1 == TJIT_VS_INT_RAX ||
                            (k1 == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT));
                if (l_ok && r_ok) {
                    if (k0 == TJIT_VS_F64_XMM3) x_movapd_xx(c, 1, 3);
                    else if (k0 == TJIT_VS_F64_XMM0) x_movapd_xx(c, 1, 0);
                    else if (k0 == TJIT_VS_INT_XMM3) { x_movd_rx(c, X_RCX, 3); x_cvtsi2sd(c, 1, X_RCX); }
                    else if (k0 == TJIT_VS_INT_RAX) x_cvtsi2sd(c, 1, X_RAX);
                    else { x_mov_ri32(c, X_RCX, cu->tc.vs[0].imm); x_cvtsi2sd(c, 1, X_RCX); }
                    if (k1 == TJIT_VS_F64_XMM0) x_divsd(c, 1, 0);
                    else if (k1 == TJIT_VS_INT_RAX) { x_cvtsi2sd(c, 2, X_RAX); x_divsd(c, 1, 2); }
                    else { x_mov_ri32(c, X_RCX, cu->tc.vs[1].imm); x_cvtsi2sd(c, 2, X_RCX); x_divsd(c, 1, 2); }
                    x_movapd_xx(c, 0, 1);
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].kind = TJIT_VS_F64_XMM0;
                    break;
                }
            }
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, cont, -1, OP_div, 0);
            if (cu->tc.vs_depth == 2)
                tc_vs_flush_bottom(&cu->tc);
            if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT) {
                x_mov_ri32(c, X_RAX, cu->tc.vs[0].imm);
                cu->tc.vs[0].kind = TJIT_VS_INT_RAX;
            }
            if (cu->tc.vs_depth == 1 && (cu->tc.vs[0].kind == TJIT_VS_INT_RAX || cu->tc.vs[0].kind == TJIT_VS_F64_XMM0)) {
                int is_int = (cu->tc.vs[0].kind == TJIT_VS_INT_RAX);
                int32_t a_f64 = tb_new_label(c), a_ok = tb_new_label(c);
                int32_t flush_slow = tb_new_label(c);
                if (is_int) {
                    x_mov32_rr(c, X_R11, X_RAX);
                    x_cvtsi2sd(c, 0, X_R11);
                }
                x_mov32_rm(c, X_RDX, X_R13, -8);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_E, a_f64);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, flush_slow);
                x_mov32_rm(c, X_RAX, X_R13, -16);
                x_cvtsi2sd(c, 1, X_RAX);
                x_jmp(c, a_ok);
                tb_bind(c, a_f64);
                x_mov_rm(c, X_RAX, X_R13, -16);
                x_movq_xr(c, 1, X_RAX);
                tb_bind(c, a_ok);
                x_divsd(c, 1, 0);
                x_movq_rx(c, X_RAX, 1);
                x_mov_mr(c, X_R13, -16, X_RAX);
                x_mov_mi32(c, X_R13, -8, JS_TAG_FLOAT64);
                x_jmp(c, cont);

                tb_bind(c, flush_slow);
                if (is_int) {
                    x_mov32_mr(c, X_R13, 0, X_R11);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                } else {
                    x_movq_rx(c, X_RAX, 0);
                    x_mov_mr(c, X_R13, 0, X_RAX);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
                }
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, slow);

                tb_bind(c, cont);
                cu->tc.vs_depth = 0;
                break;
            }
            tc_flush_tos(&cu->tc);
            int32_t a_f64 = tb_new_label(c), a_ok = tb_new_label(c);
            int32_t b_f64 = tb_new_label(c), b_ok = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_mov32_rm(c, X_R8,  X_R13, -8);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, a_f64);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, slow);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_cvtsi2sd(c, 1, X_RAX);
            x_jmp(c, a_ok);
            tb_bind(c, a_f64);
            x_mov_rm(c, X_RAX, X_R13, -32);
            x_movq_xr(c, 1, X_RAX);
            tb_bind(c, a_ok);

            x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, b_f64);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_NE, slow);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_cvtsi2sd(c, 2, X_RCX);
            x_jmp(c, b_ok);
            tb_bind(c, b_f64);
            x_mov_rm(c, X_RCX, X_R13, -16);
            x_movq_xr(c, 2, X_RCX);
            tb_bind(c, b_ok);

            x_divsd(c, 1, 2);
            x_movq_rx(c, X_RAX, 1);
            x_mov_mr(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
            x_sub64_ri(c, X_R13, 16);
            tb_bind(c, cont);
            break;
        }
        case OP_mod: {
            if (cu->tc.vs_depth == 2 && cu->tc.vs[1].kind == TJIT_VS_CONST_IMM &&
                cu->tc.vs[1].tag == JS_TAG_INT && cu->tc.vs[1].imm >= 2) {
                int32_t m_imm = cu->tc.vs[1].imm;
                uint8_t k0 = cu->tc.vs[0].kind;
                if (k0 == TJIT_VS_INT_RAX || k0 == TJIT_VS_BORROW) {
                    int32_t m_fb = tb_new_label(c), m_sres = tb_new_label(c), m_done = tb_new_label(c), m_nz = tb_new_label(c);
                    int32_t m_sl = tc_add_slow(&cu->tc, TJIT_SLOW_MOD, pos, m_sres, -1, 0, 0);
                    if (k0 == TJIT_VS_BORROW) {
                        x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                        x_jcc(c, X_CC_NE, m_fb);
                        x_mov32_rm(c, X_RAX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    }
                    if ((m_imm & (m_imm - 1)) == 0) {
                        /* Power-of-2 fast path: when dividend >= 0, x % 2^k == x & (2^k - 1) in 1 cycle! */
                        int32_t m_neg = tb_new_label(c);
                        x_test32_rr(c, X_RAX, X_RAX);
                        x_jcc(c, X_CC_S, m_neg);
                        x_and32_ri(c, X_RAX, m_imm - 1);
                        x_xor32_rr(c, X_RDX, X_RDX);
                        x_jmp(c, m_done);
                        tb_bind(c, m_neg);
                    }
                    x_mov32_rr(c, X_R8, X_RAX);
                    x_mov_ri32(c, X_RCX, m_imm);
                    x_cdq(c);
                    x_idiv32(c, X_RCX);
                    x_test32_rr(c, X_RDX, X_RDX);
                    x_jcc(c, X_CC_NE, m_nz);
                    x_test32_rr(c, X_R8, X_R8);
                    x_jcc(c, X_CC_S, m_fb);
                    tb_bind(c, m_nz);
                    x_mov32_rr(c, X_RAX, X_RDX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, m_done);

                    tb_bind(c, m_fb);
                    tc_emit_push_vslot_code(c, k0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, 0, 0);
                    x_mov_mi32(c, X_R13, 0, m_imm);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, m_sl);
                    tb_bind(c, m_sres);
                    x_sub64_ri(c, X_R13, 16);
                    x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                    tb_bind(c, m_done);
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                    break;
                }
            }
            tc_flush_tos(&cu->tc);
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_MOD, pos, cont, -1, 0, 0);
            uint8_t *bi_md = jrt ? tjit_ensure_bi_alu_stub(jrt, 3) : NULL;
            int32_t try_bi = bi_md ? tb_new_label(c) : slow;
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_mov32_rm(c, X_R8,  X_R13, -8);
            x_or32_rr(c, X_RDX, X_R8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, try_bi);
            x_mov32_rm(c, X_RCX, X_R13, -16); /* divisor */
            x_test32_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, slow); /* div by 0 -> NaN */
            x_cmp32_ri(c, X_RCX, -1);
            x_jcc(c, X_CC_E, slow); /* INT32_MIN % -1 traps / -0 */
            x_mov32_rm(c, X_RAX, X_R13, -32); /* dividend */
            x_mov32_rr(c, X_R8, X_RAX);       /* save sign of dividend */
            x_cdq(c);
            x_idiv32(c, X_RCX);               /* EDX = remainder */
            int32_t mod_ok = tb_new_label(c);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, mod_ok);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_S, slow);
            tb_bind(c, mod_ok);
            x_store_u32_payload(c, X_R13, -32, X_RDX);
            x_sub64_ri(c, X_R13, 16);
            if (bi_md) {
                x_jmp(c, cont);
                tb_bind(c, try_bi);
                x_call_stub(c, jrt, bi_md);
                tc_sc_emit_reload_live_xmm(c, &cu->tc);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_LE, slow);
            }
            tb_bind(c, cont);
            break;
        }

        /* Bitwise Int32 (+ Float64 | Int32 via SSE2 cvttsd2si for x | 0!) */
        case OP_shl: case OP_sar: case OP_shr:
        case OP_and: case OP_xor: case OP_or: {
            if (cu->tc.vs_depth == 2 &&
                cu->tc.vs[0].kind == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT &&
                cu->tc.vs[1].kind == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT) {
                int32_t a32 = cu->tc.vs[0].imm, b32 = cu->tc.vs[1].imm;
                if (op != OP_shr) {
                    int32_t r32 = (op == OP_and) ? (a32 & b32) : (op == OP_or) ? (a32 | b32) :
                                  (op == OP_xor) ? (a32 ^ b32) :
                                  (op == OP_shl) ? (int32_t)((uint32_t)a32 << (b32 & 31)) : (a32 >> (b32 & 31));
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].imm = r32;
                    cu->tc.vs[0].tag = JS_TAG_INT;
                    break;
                }
            }
            /* G5-1b: Zero-stack register Bitwise & Shifts -> TJIT_VS_INT_RAX! */
            if (cu->tc.vs_depth == 2) {
                uint8_t k0 = cu->tc.vs[0].kind, k1 = cu->tc.vs[1].kind;
                /* Case A0: BORROW op (INT_RAX | VAL_REG) -> VAL_REG (e.g. `hash ^= (data | 0)` & `b << codeSize`!) */
                if (k0 == TJIT_VS_BORROW && (k1 == TJIT_VS_INT_RAX || k1 == TJIT_VS_VAL_REG) && op != OP_shr) {
                    int32_t bw_fb = tb_new_label(c), bw_fb_vr = tb_new_label(c), bw_sres = tb_new_label(c), bw_done = tb_new_label(c);
                    int32_t bw_sl = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, bw_sres, -1, (uint32_t)op, 0);
                    if (k1 == TJIT_VS_VAL_REG) {
                        x_test32_rr(c, X_RDX, X_RDX);
                        x_jcc(c, X_CC_NE, bw_fb_vr);
                    }
                    x_mov32_rr(c, X_RCX, X_RAX);
                    x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                    x_jcc(c, X_CC_NE, bw_fb);
                    x_mov32_rm(c, X_RAX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                    if (op == OP_and)      x_and32_rr(c, X_RAX, X_RCX);
                    else if (op == OP_or)  x_or32_rr(c, X_RAX, X_RCX);
                    else if (op == OP_xor) x_xor32_rr(c, X_RAX, X_RCX);
                    else if (op == OP_shl) x_shl32_cl(c, X_RAX);
                    else                   x_sar32_cl(c, X_RAX);
                    x_mov32_rr(c, X_RAX, X_RAX);
                    x_xor32_rr(c, X_RDX, X_RDX);
                    x_jmp(c, bw_done);

                    if (k1 == TJIT_VS_VAL_REG) {
                        tb_bind(c, bw_fb_vr);
                        x_mov_rr(c, X_R9, X_RAX);
                        x_mov32_rr(c, X_R10, X_RDX);
                        tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, 0, 0);
                        x_store_jsval(c, X_R13, 0, X_R9, X_R10);
                        x_add64_ri(c, X_R13, 16);
                        x_jmp(c, bw_sl);
                    }
                    tb_bind(c, bw_fb);
                    x_mov32_rr(c, X_R9, X_RCX);
                    tc_emit_push_vslot_code(c, TJIT_VS_BORROW, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, 0, 0);
                    x_store_u32_payload_consume(c, X_R13, 0, X_R9);
                    x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, bw_sl);
                    tb_bind(c, bw_sres);
                    x_sub64_ri(c, X_R13, 16);
                    x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                    tb_bind(c, bw_done);
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                    break;
                }
                /* Case A: (INT_RAX | INT_XMM3) op (CONST_IMM(INT) | INT_RAX) (except OP_shr when shift == 0) */
                if ((k0 == TJIT_VS_INT_RAX || k0 == TJIT_VS_INT_XMM3) &&
                    ((k1 == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT && !(op == OP_shr && (cu->tc.vs[1].imm & 31) == 0)) ||
                     (k1 == TJIT_VS_INT_RAX && op != OP_shr))) {
                    if (k1 == TJIT_VS_INT_RAX) x_mov32_rr(c, X_RCX, X_RAX);
                    if (k0 == TJIT_VS_INT_XMM3) x_movd_rx(c, X_RAX, 3);
                    if (k1 == TJIT_VS_CONST_IMM) {
                        int32_t imm = cu->tc.vs[1].imm;
                        if (op == OP_and)      x_and32_ri(c, X_RAX, imm);
                        else if (op == OP_or)  x_or32_ri(c, X_RAX, imm);
                        else if (op == OP_xor) x_xor32_ri(c, X_RAX, imm);
                        else if (op == OP_shl) { if (imm & 31) x_shl32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                        else if (op == OP_sar) { if (imm & 31) x_sar32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                        else                   { x_mov32_rr(c, X_RAX, X_RAX); x_shr32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                    } else {
                        if (op == OP_and)      x_and32_rr(c, X_RAX, X_RCX);
                        else if (op == OP_or)  x_or32_rr(c, X_RAX, X_RCX);
                        else if (op == OP_xor) x_xor32_rr(c, X_RAX, X_RCX);
                        else if (op == OP_shl) x_shl32_cl(c, X_RAX);
                        else                   x_sar32_cl(c, X_RAX);
                    }
                    cu->tc.vs_depth = 1;
                    cu->tc.vs[0].kind = TJIT_VS_INT_RAX;
                    break;
                }
                /* Case B: (VAL_REG | BORROW | F64_XMM0) op CONST_IMM(INT) -> TJIT_VS_INT_RAX (when op != OP_shr || (imm&31)!=0)! */
                if ((k0 == TJIT_VS_VAL_REG || k0 == TJIT_VS_BORROW || k0 == TJIT_VS_F64_XMM0) &&
                    k1 == TJIT_VS_CONST_IMM && cu->tc.vs[1].tag == JS_TAG_INT &&
                    !(op == OP_shr && (cu->tc.vs[1].imm & 31) == 0)) {
                    int32_t imm = cu->tc.vs[1].imm;
                    if (k0 == TJIT_VS_F64_XMM0) {
                        int32_t f_oob = tb_new_label(c), f_done = tb_new_label(c);
                        x_cvttsd2si64(c, X_RAX, 0);
                        x_mov_rr(c, X_R9, X_RAX);
                        x_neg64(c, X_R9);
                        x_jcc(c, X_CC_O, f_oob);
                        x_jmp(c, f_done);
                        tb_bind(c, f_oob);
                        x_sub64_ri(c, X_RSP, 16);
                        x_movq_rx(c, X_RDI, 0);
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_f64_bits_to_int32);
                        x_call_reg(c, X_RAX);
                        x_add64_ri(c, X_RSP, 16);
                        tc_sc_emit_reload_live_xmm(c, &cu->tc);
                        tb_bind(c, f_done);
                        if (op == OP_and)      x_and32_ri(c, X_RAX, imm);
                        else if (op == OP_or)  x_or32_ri(c, X_RAX, imm);
                        else if (op == OP_xor) x_xor32_ri(c, X_RAX, imm);
                        else if (op == OP_shl) { if (imm & 31) x_shl32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                        else if (op == OP_sar) { if (imm & 31) x_sar32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                        else                   { x_mov32_rr(c, X_RAX, X_RAX); x_shr32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                        cu->tc.vs_depth = 1;
                        cu->tc.vs[0].kind = TJIT_VS_INT_RAX;
                        break;
                    } else {
                        /* VAL_REG or BORROW: fall-through JS_TAG_INT hot path + out-of-line Float64 ToInt32! */
                        int32_t b_fb = tb_new_label(c), b_try_f64 = tb_new_label(c), b_f_oob = tb_new_label(c);
                        int32_t b_do_alu = tb_new_label(c), b_sres = tb_new_label(c), b_done = tb_new_label(c);
                        int32_t b_slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, b_sres, -1, (uint32_t)op, 0);
                        if (k0 == TJIT_VS_VAL_REG) {
                            x_test32_rr(c, X_RDX, X_RDX);
                            x_jcc(c, X_CC_NE, b_try_f64);
                        } else {
                            x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_INT);
                            x_jcc(c, X_CC_NE, b_try_f64);
                            x_mov32_rm(c, X_RAX, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                        }
                        tb_bind(c, b_do_alu);
                        if (op == OP_and)      x_and32_ri(c, X_RAX, imm);
                        else if (op == OP_or)  x_or32_ri(c, X_RAX, imm);
                        else if (op == OP_xor) x_xor32_ri(c, X_RAX, imm);
                        else if (op == OP_shl) { if (imm & 31) x_shl32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                        else if (op == OP_sar) { if (imm & 31) x_sar32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                        else                   { x_mov32_rr(c, X_RAX, X_RAX); x_shr32_ri(c, X_RAX, (uint8_t)(imm & 31)); }
                        x_mov32_rr(c, X_RAX, X_RAX);
                        x_xor32_rr(c, X_RDX, X_RDX);
                        x_jmp(c, b_done);

                        tb_bind(c, b_try_f64);
                        if (k0 == TJIT_VS_VAL_REG)
                            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                        else
                            x_cmp32_mi(c, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp + 8, JS_TAG_FLOAT64);
                        x_jcc(c, X_CC_NE, b_fb);
                        if (k0 == TJIT_VS_VAL_REG)
                            x_movq_xr(c, 0, X_RAX);
                        else
                            x_movsd_rm(c, 0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp);
                        x_cvttsd2si64(c, X_RAX, 0);
                        x_mov_rr(c, X_R9, X_RAX);
                        x_neg64(c, X_R9);
                        x_jcc(c, X_CC_NO, b_do_alu);
                        tb_bind(c, b_f_oob);
                        x_sub64_ri(c, X_RSP, 16);
                        x_movq_rx(c, X_RDI, 0);
                        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_f64_bits_to_int32);
                        x_call_reg(c, X_RAX);
                        x_add64_ri(c, X_RSP, 16);
                        tc_sc_emit_reload_live_xmm(c, &cu->tc);
                        x_jmp(c, b_do_alu);

                        tb_bind(c, b_fb);
                        tc_emit_push_vslot_code(c, k0, cu->tc.vs[0].base_reg, cu->tc.vs[0].disp, 0, 0);
                        x_mov_mi32(c, X_R13, 0, imm);
                        x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                        x_add64_ri(c, X_R13, 16);
                        x_jmp(c, b_slow);
                        tb_bind(c, b_sres);
                        x_sub64_ri(c, X_R13, 16);
                        x_load_jsval(c, X_RAX, X_RDX, X_R13, 0);
                        tb_bind(c, b_done);
                        cu->tc.vs_depth = 1;
                        cu->tc.vs[0].kind = TJIT_VS_VAL_REG;
                        break;
                    }
                }
                tc_vs_flush_bottom(&cu->tc);
            }
            if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_CONST_IMM && cu->tc.vs[0].tag == JS_TAG_INT) {
                x_mov_ri32(c, X_RAX, cu->tc.vs[0].imm);
                cu->tc.vs[0].kind = TJIT_VS_INT_RAX;
            }
            if (cu->tc.vs_depth == 1 && cu->tc.vs[0].kind == TJIT_VS_INT_RAX) {
                int32_t cont = tb_new_label(c);
                int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, cont, -1, (uint32_t)op, 0);
                int32_t flush_slow = tb_new_label(c);
                int32_t bit_f64 = tb_new_label(c), do_alu = tb_new_label(c);
                int32_t tos_shr_f64 = (op == OP_shr) ? tb_new_label(c) : -1;
                x_mov32_rr(c, X_RCX, X_RAX); /* RHS int32 */
                x_mov32_rm(c, X_RDX, X_R13, -8);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, bit_f64);
                x_mov32_rm(c, X_RAX, X_R13, -16);
                tb_bind(c, do_alu);
                if (op == OP_and)      x_and32_rr(c, X_RAX, X_RCX);
                else if (op == OP_or)  x_or32_rr(c, X_RAX, X_RCX);
                else if (op == OP_xor) x_xor32_rr(c, X_RAX, X_RCX);
                else if (op == OP_shl) x_shl32_cl(c, X_RAX);
                else if (op == OP_sar) x_sar32_cl(c, X_RAX);
                else {
                    x_mov32_rr(c, X_RAX, X_RAX); /* zero-extend low 32 bits */
                    x_shr32_cl(c, X_RAX);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_S, tos_shr_f64);
                }
                x_store_u32_payload_consume(c, X_R13, -16, X_RAX);
                x_mov_mi32(c, X_R13, -8, JS_TAG_INT);
                x_jmp(c, cont);
                if (op == OP_shr) {
                    tb_bind(c, tos_shr_f64);
                    x_cvtsi2sd64(c, 1, X_RAX);
                    x_movq_rx(c, X_RAX, 1);
                    x_mov_mr(c, X_R13, -16, X_RAX);
                    x_mov_mi32(c, X_R13, -8, JS_TAG_FLOAT64);
                    x_jmp(c, cont);
                }
                tb_bind(c, bit_f64);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, flush_slow);
                x_mov_rm(c, X_RAX, X_R13, -16);
                x_movq_xr(c, 1, X_RAX);
                x_cvttsd2si64(c, X_RAX, 1);
                x_mov_rr(c, X_R9, X_RAX);
                x_neg64(c, X_R9);
                if (1) {
                    int32_t tos_f64_oob = tb_new_label(c);
                    x_jcc(c, X_CC_O, tos_f64_oob);
                    x_jmp(c, do_alu);
                    tb_bind(c, tos_f64_oob);
                    x_push(c, X_RCX);
                    x_sub64_ri(c, X_RSP, 8);
                    x_mov_rm(c, X_RDI, X_R13, -16);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_f64_bits_to_int32);
                    x_call_reg(c, X_RAX);
                    x_add64_ri(c, X_RSP, 8);
                    x_pop(c, X_RCX);
                    tc_sc_emit_reload_live_xmm(c, &cu->tc);
                    x_jmp(c, do_alu);
                }
                tb_bind(c, flush_slow);
                x_mov32_mr(c, X_R13, 0, X_RCX);
                x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
                x_add64_ri(c, X_R13, 16);
                x_jmp(c, slow);
                tb_bind(c, cont);
                cu->tc.vs_depth = 0;
                break;
            }
            tc_flush_tos(&cu->tc);
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, cont, -1, (uint32_t)op, 0);
            int32_t bit_f64 = tb_new_label(c);
            int32_t stack_do_alu = tb_new_label(c);
            int32_t stk_shr_f64 = (op == OP_shr) ? tb_new_label(c) : -1;
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_mov32_rm(c, X_R8,  X_R13, -8);
            x_mov32_rr(c, X_R9, X_RDX);
            x_or32_rr(c, X_R9, X_R8);
            x_test32_rr(c, X_R9, X_R9);
            x_jcc(c, X_CC_NE, bit_f64);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            tb_bind(c, stack_do_alu);
            if (op == OP_and)      x_and32_rr(c, X_RAX, X_RCX);
            else if (op == OP_or)  x_or32_rr(c, X_RAX, X_RCX);
            else if (op == OP_xor) x_xor32_rr(c, X_RAX, X_RCX);
            else if (op == OP_shl) x_shl32_cl(c, X_RAX);
            else if (op == OP_sar) x_sar32_cl(c, X_RAX);
            else {
                x_mov32_rr(c, X_RAX, X_RAX);
                x_shr32_cl(c, X_RAX);
                x_test32_rr(c, X_RAX, X_RAX);
                x_jcc(c, X_CC_S, stk_shr_f64);
            }
            x_mov32_mr(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_INT);
            x_sub64_ri(c, X_R13, 16);
            {
                int32_t rhs_chk = tb_new_label(c), rhs_f64 = tb_new_label(c);
                x_jmp(c, cont);
                if (op == OP_shr) {
                    tb_bind(c, stk_shr_f64);
                    x_cvtsi2sd64(c, 1, X_RAX);
                    x_movq_rx(c, X_RAX, 1);
                    x_mov_mr(c, X_R13, -32, X_RAX);
                    x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
                    x_sub64_ri(c, X_R13, 16);
                    x_jmp(c, cont);
                }
                tb_bind(c, bit_f64);
                if (op == OP_and) {
                    /* ED-2: Inline BIG_INT & SHORT_BIG_INT(>= 0) (covers n & mask and n & 1n in wNAF!) */
                    int32_t not_bi_and = tb_new_label(c), bi_and_s = tb_new_label(c);
                    x_cmp32_ri(c, X_R8, JS_TAG_SHORT_BIG_INT);
                    x_jcc(c, X_CC_NE, not_bi_and);
                    x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
                    x_jcc(c, X_CC_NE, bi_and_s);
                    x_mov32_rm(c, X_RCX, X_R13, -16);
                    x_test32_rr(c, X_RCX, X_RCX);
                    x_jcc(c, X_CC_S, slow);
                    x_mov_rm(c, X_RAX, X_R13, -32);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, slow);
                    x_and32_rm(c, X_RCX, X_RAX, offsetof(JSBigInt, tab));
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_mov32_mr(c, X_R13, -32, X_RCX);
                    x_mov_mi32(c, X_R13, -24, JS_TAG_SHORT_BIG_INT);
                    x_sub64_ri(c, X_R13, 16);
                    x_jmp(c, cont);
                    tb_bind(c, bi_and_s);
                    x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
                    x_jcc(c, X_CC_NE, not_bi_and);
                    x_mov32_rm(c, X_RAX, X_R13, -32);
                    x_and32_rm(c, X_RAX, X_R13, -16);
                    x_mov32_mr(c, X_R13, -32, X_RAX);
                    x_sub64_ri(c, X_R13, 16);
                    x_jmp(c, cont);
                    tb_bind(c, not_bi_and);
                }
                /* Fast path for Float64/Int32 bitwise (covers Uint32 >= 2^31 & 0xff in pdfjs & SHA-512!) */
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NE, rhs_f64);
                x_mov32_rm(c, X_RAX, X_R13, -32);
                x_jmp(c, rhs_chk);
                tb_bind(c, rhs_f64);
                x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, slow);
                x_mov_rm(c, X_RAX, X_R13, -32);
                x_movq_xr(c, 1, X_RAX);
                x_cvttsd2si64(c, X_RAX, 1);
                x_mov_rr(c, X_R9, X_RAX);
                x_neg64(c, X_R9);
                if (1) {
                    int32_t lhs_oob = tb_new_label(c);
                    x_jcc(c, X_CC_O, lhs_oob);
                    x_jmp(c, rhs_chk);
                    tb_bind(c, lhs_oob);
                    x_push(c, X_R8);
                    x_sub64_ri(c, X_RSP, 8);
                    x_mov_rm(c, X_RDI, X_R13, -32);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_f64_bits_to_int32);
                    x_call_reg(c, X_RAX);
                    x_add64_ri(c, X_RSP, 8);
                    x_pop(c, X_R8);
                    tc_sc_emit_reload_live_xmm(c, &cu->tc);
                }
                tb_bind(c, rhs_chk);
                int32_t rhs_is_f64 = tb_new_label(c);
                x_test32_rr(c, X_R8, X_R8);
                x_jcc(c, X_CC_NE, rhs_is_f64);
                x_mov32_rm(c, X_RCX, X_R13, -16);
                x_jmp(c, stack_do_alu);
                tb_bind(c, rhs_is_f64);
                x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
                x_jcc(c, X_CC_NE, slow);
                x_mov_rm(c, X_RCX, X_R13, -16);
                x_movq_xr(c, 1, X_RCX);
                x_cvttsd2si64(c, X_RCX, 1);
                x_mov_rr(c, X_R9, X_RCX);
                x_neg64(c, X_R9);
                if (1) {
                    int32_t rhs_oob = tb_new_label(c);
                    x_jcc(c, X_CC_O, rhs_oob);
                    x_jmp(c, stack_do_alu);
                    tb_bind(c, rhs_oob);
                    x_push(c, X_RAX);
                    x_sub64_ri(c, X_RSP, 8);
                    x_mov_rm(c, X_RDI, X_R13, -16);
                    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_f64_bits_to_int32);
                    x_call_reg(c, X_RAX);
                    x_mov32_rr(c, X_RCX, X_RAX);
                    x_add64_ri(c, X_RSP, 8);
                    x_pop(c, X_RAX);
                    tc_sc_emit_reload_live_xmm(c, &cu->tc);
                }
                x_jmp(c, stack_do_alu);
            }
            tb_bind(c, cont);
            break;
        }
        case OP_not: {
            if (cu->tc.vs_depth > 0) {
                int ti = cu->tc.vs_depth - 1;
                if (cu->tc.vs[ti].kind == TJIT_VS_CONST_IMM && cu->tc.vs[ti].tag == JS_TAG_INT) {
                    cu->tc.vs[ti].imm = ~cu->tc.vs[ti].imm;
                    break;
                }
                if (cu->tc.vs[ti].kind == TJIT_VS_INT_RAX) {
                    x_not32(c, X_RAX);
                    break;
                }
            }
            tc_flush_tos(&cu->tc);
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, cont, -1, OP_not, 0);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
            x_jcc(c, X_CC_NE, slow);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_not32(c, X_RAX);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            tb_bind(c, cont);
            break;
        }
        case OP_neg: {
            if (cu->tc.vs_depth > 0) {
                int ti = cu->tc.vs_depth - 1;
                if (cu->tc.vs[ti].kind == TJIT_VS_F64_XMM0) {
                    x_mov_ri64(c, X_RCX, 0x8000000000000000ULL);
                    x_movq_xr(c, 1, X_RCX);
                    /* XOR sign bit via GPR to stay 100% SSE2 without xorpd helper */
                    x_movq_rx(c, X_RAX, 0);
                    x_xor64_rr(c, X_RAX, X_RCX);
                    x_movq_xr(c, 0, X_RAX);
                    break;
                }
                tc_flush_tos(&cu->tc);
            }
            int32_t cont = tb_new_label(c);
            int32_t f64_neg = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, cont, -1, OP_neg, 0);
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NE, f64_neg);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, slow); /* -0 -> Float64 */
            x_neg32(c, X_RAX);
            x_jcc(c, X_CC_O, slow); /* INT32_MIN */
            x_mov32_mr(c, X_R13, -16, X_RAX);
            x_jmp(c, cont);
            tb_bind(c, f64_neg);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_NE, slow);
            x_mov_rm(c, X_RAX, X_R13, -16);
            x_mov_ri64(c, X_RCX, 0x8000000000000000ULL);
            x_xor64_rr(c, X_RAX, X_RCX);
            x_mov_mr(c, X_R13, -16, X_RAX);
            tb_bind(c, cont);
            break;
        }
        case OP_inc:
        case OP_dec: {
            int32_t cont = tb_new_label(c), do_id = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, cont, -1, (uint32_t)op, 0);
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_E, do_id);
            x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
            x_jcc(c, X_CC_NE, slow);
            tb_bind(c, do_id);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            if (op == OP_inc) x_add32_ri(c, X_RAX, 1);
            else              x_sub32_ri(c, X_RAX, 1);
            x_jcc(c, X_CC_O, slow);
            x_mov32_mr(c, X_R13, -16, X_RAX);
            tb_bind(c, cont);
            break;
        }

        /* Non-fused comparisons (Int32 + SSE2 Float64 + strict_eq/neq/eq/neq fast paths!) */
        case OP_lt: case OP_lte: case OP_gt: case OP_gte:
        case OP_eq: case OP_neq: case OP_strict_eq: case OP_strict_neq: {
            int32_t cont = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_BINOP, pos, cont, -1, (uint32_t)op, 0);
            int32_t nf_extra = tb_new_label(c);
            x_mov32_rm(c, X_RDX, X_R13, -24);
            x_mov32_rm(c, X_R8,  X_R13, -8);
            x_mov32_rr(c, X_R9, X_RDX);
            x_or32_rr(c, X_R9, X_R8);
            x_test32_rr(c, X_R9, X_R9);
            x_jcc(c, X_CC_NE, nf_extra);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_cmp32_rr(c, X_RAX, X_RCX);
            x_setcc(c, tc_cmp_to_x86_cc(op), X_RAX);
            x_movzx8_rr(c, X_RAX, X_RAX);
            x_mov32_mr(c, X_R13, -32, X_RAX);
            x_mov_mi32(c, X_R13, -24, JS_TAG_BOOL);
            x_sub64_ri(c, X_R13, 16);
            x_jmp(c, cont);
            tb_bind(c, nf_extra);
            {
                uint8_t *cv_st = jrt ? tjit_ensure_cmp_val_stub(jrt, op) : NULL;
                if (cv_st) {
                    x_call_stub(c, jrt, cv_st);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, X_CC_NE, slow);
                } else {
                    x_jmp(c, slow);
                }
            }
            tb_bind(c, cont);
            break;
        }

        /* Control Flow */
        case OP_goto8:
        case OP_goto16:
        case OP_goto: {
            int32_t tgt = tc_branch_target(bc, pos, op);
            x_jmp(c, cu->tc.pc_labels[tgt]);
            break;
        }
        case OP_if_false8:
        case OP_if_false:
        case OP_if_true8:
        case OP_if_true: {
            int32_t tgt = tc_branch_target(bc, pos, op);
            int32_t br_lbl = cu->tc.pc_labels[tgt];
            int is_false = (op == OP_if_false8 || op == OP_if_false);
            if (cu->tc.vs_depth == 2)
                tc_vs_flush_bottom(&cu->tc);
            if (cu->tc.vs_depth == 1) {
                uint8_t vk = cu->tc.vs[0].kind;
                if (vk == TJIT_VS_CONST_IMM) {
                    int truthy = (cu->tc.vs[0].tag == JS_TAG_INT || cu->tc.vs[0].tag == JS_TAG_BOOL ||
                                  cu->tc.vs[0].tag == JS_TAG_SHORT_BIG_INT) ? (cu->tc.vs[0].imm != 0) : 0;
                    if ((is_false && !truthy) || (!is_false && truthy))
                        x_jmp(c, br_lbl);
                    cu->tc.vs_depth = 0;
                    break;
                } else if (vk == TJIT_VS_INT_RAX || vk == TJIT_VS_BOOL_RAX) {
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, is_false ? X_CC_E : X_CC_NE, br_lbl);
                    cu->tc.vs_depth = 0;
                    break;
                } else if (vk == TJIT_VS_F64_XMM0) {
                    int32_t fall_lbl = tb_new_label(c);
                    x_pxor(c, 1, 1);
                    x_ucomisd(c, 0, 1);
                    x_jcc(c, TJIT_CC_FP_NAN, is_false ? br_lbl : fall_lbl);
                    x_jcc(c, X_CC_E, is_false ? br_lbl : fall_lbl);
                    if (!is_false)
                        x_jmp(c, br_lbl);
                    tb_bind(c, fall_lbl);
                    cu->tc.vs_depth = 0;
                    break;
                } else if (vk == TJIT_VS_BORROW) {
                    uint8_t breg = cu->tc.vs[0].base_reg;
                    int32_t bdisp = cu->tc.vs[0].disp;
                    int32_t fall_lbl = tb_new_label(c), not_ib = tb_new_label(c), cold_b = tb_new_label(c);
                    int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_TO_BOOL_BRANCH, pos, fall_lbl, br_lbl,
                                               (uint32_t)is_false, 0);
                    x_mov32_rm(c, X_RDX, breg, bdisp + 8);
                    x_mov32_rr(c, X_R8, X_RDX);
                    x_and32_ri(c, X_R8, ~1);
                    x_test32_rr(c, X_R8, X_R8);
                    x_jcc(c, X_CC_NE, not_ib);
                    x_cmp32_mi(c, breg, bdisp, 0);
                    x_jcc(c, is_false ? X_CC_E : X_CC_NE, br_lbl);
                    x_jmp(c, fall_lbl);

                    tb_bind(c, not_ib);
                    {
                        size_t hd_o = tjit_bf_layout()->obj_htmldda_off; uint8_t hd_m = tjit_bf_layout()->obj_htmldda_mask;
                        int32_t b_not_obj = tb_new_label(c);
                        x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                        x_jcc(c, X_CC_NE, b_not_obj);
                        x_mov_rm(c, X_R8, breg, bdisp);
                        x_test8_mi(c, X_R8, (int32_t)hd_o, hd_m);
                        x_jcc(c, X_CC_NE, cold_b);
                        x_jmp(c, !is_false ? br_lbl : fall_lbl);
                        tb_bind(c, b_not_obj);
                    }
                    x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                    x_jcc(c, X_CC_E, is_false ? br_lbl : fall_lbl);
                    x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                    x_jcc(c, X_CC_E, is_false ? br_lbl : fall_lbl);

                    tb_bind(c, cold_b);
                    tc_emit_push_vslot_code(c, TJIT_VS_BORROW, breg, bdisp, 0, 0);
                    x_jmp(c, slow);
                    tb_bind(c, fall_lbl);
                    cu->tc.vs_depth = 0;
                    break;
                } else if (vk == TJIT_VS_VAL_REG) {
                    /* G7-1: Zero-stack in-register branch on `if (obj.prop)` (`TJIT_VS_VAL_REG`)! */
                    size_t hd_o = tjit_bf_layout()->obj_htmldda_off; uint8_t hd_m = tjit_bf_layout()->obj_htmldda_mask;
                    int32_t fall_lbl = tb_new_label(c), vr_not_ib = tb_new_label(c);
                    int32_t vr_chk_nu = tb_new_label(c), vr_cold = tb_new_label(c);
                    int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_TO_BOOL_BRANCH, pos, fall_lbl, br_lbl,
                                               (uint32_t)is_false, 0);
                    x_mov32_rr(c, X_R8, X_RDX);
                    x_and32_ri(c, X_R8, ~1);
                    x_jcc(c, X_CC_NE, vr_not_ib);
                    x_test32_rr(c, X_RAX, X_RAX);
                    x_jcc(c, is_false ? X_CC_E : X_CC_NE, br_lbl);
                    x_jmp(c, fall_lbl);

                    tb_bind(c, vr_not_ib);
                    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, vr_chk_nu);
                    x_test8_mi(c, X_RAX, (int32_t)hd_o, hd_m);
                    x_jcc(c, X_CC_NE, vr_cold);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, vr_cold);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    if (!is_false)
                        x_jmp(c, br_lbl);
                    else
                        x_jmp(c, fall_lbl);

                    tb_bind(c, vr_chk_nu);
                    x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                    x_jcc(c, X_CC_E, is_false ? br_lbl : fall_lbl);
                    x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                    x_jcc(c, X_CC_E, is_false ? br_lbl : fall_lbl);

                    tb_bind(c, vr_cold);
                    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
                    x_add64_ri(c, X_R13, 16);
                    x_jmp(c, slow);

                    tb_bind(c, fall_lbl);
                    cu->tc.vs_depth = 0;
                    break;
                }
                tc_flush_tos(&cu->tc);
            }
            /* G7-1: Compact 26-byte Pass-1 INT/BOOL branch; non-INT/BOOL delegates to shared pure-ASM to_bool_stub in Pass-2! */
            int32_t fall_lbl = tb_new_label(c);
            int32_t slow = tc_add_slow(&cu->tc, TJIT_SLOW_TO_BOOL_BRANCH, pos, fall_lbl, br_lbl,
                                       (uint32_t)is_false, 0);
            x_mov32_rm(c, X_RDX, X_R13, -8);
            x_mov32_rr(c, X_R8, X_RDX);
            x_and32_ri(c, X_R8, ~1);
            x_jcc(c, X_CC_NE, slow);
            x_mov32_rm(c, X_RAX, X_R13, -16);
            x_sub64_ri(c, X_R13, 16);
            x_test32_rr(c, X_RAX, X_RAX);
            x_jcc(c, is_false ? X_CC_E : X_CC_NE, br_lbl);
            tb_bind(c, fall_lbl);
            break;
        }
        default:
            return 0;
        }
    *p_next_pos = next_pos;
    return 1;
}
