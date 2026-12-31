/* QuickJS-Turbo AArch64 Tier-2 Submodule: Small-Callee Inliner & Poly Call IC */
static JSVarRef **a64_t2_resolve_callee_vrefs(const A64T2Ctx *cu, uint32_t call_pos,
                                              const JSFunctionBytecode *want_cb)
{
    if (!cu || !want_cb || !cu->bc || call_pos == 0 || call_pos >= cu->bc_len)
        return NULL;
    const uint8_t *bc = cu->bc;
    for (uint32_t p = 0; p < call_pos;) {
        int op = bc[p], sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > call_pos)
            break;
        JSValue fv = JS_UNDEFINED;
        if (((op >= OP_get_var_ref0 && op <= OP_get_var_ref3) || op == OP_get_var_ref ||
             op == OP_get_var_ref_check) &&
            cu->live_var_refs) {
            uint32_t vri = (op >= OP_get_var_ref0 && op <= OP_get_var_ref3)
                               ? (uint32_t)(op - OP_get_var_ref0)
                               : (uint32_t)get_u16(bc + p + 1);
            if (vri < (uint32_t)cu->b->closure_var_count && cu->live_var_refs[vri] &&
                cu->live_var_refs[vri]->pvalue)
                fv = *cu->live_var_refs[vri]->pvalue;
        } else if ((op == OP_get_var || op == OP_get_var_undef) && cu->ctx &&
                   JS_VALUE_GET_TAG(cu->ctx->global_var_obj) == JS_TAG_OBJECT) {
            JSProperty *gpr = NULL;
            JSShapeProperty *gprs = find_own_property(
                &gpr, JS_VALUE_GET_OBJ(cu->ctx->global_var_obj), (JSAtom)get_u32(bc + p + 1));
            if (gprs && (gprs->flags & JS_PROP_TMASK) == JS_PROP_NORMAL)
                fv = gpr->u.value;
        }
        if (JS_VALUE_GET_TAG(fv) == JS_TAG_OBJECT) {
            JSObject *fo = JS_VALUE_GET_OBJ(fv);
            if (fo && fo->class_id == JS_CLASS_BYTECODE_FUNCTION &&
                fo->u.func.function_bytecode == want_cb && fo->u.func.var_refs)
                return fo->u.func.var_refs;
        }
        p += (uint32_t)sz;
    }
    return NULL;
}

static int a64_t2_is_inlineable_leaf_callee_ex(JSContext *ctx, JSFunctionBytecode *caller_b,
                                               JSFunctionBytecode *cb, JSVarRef **cb_vrefs,
                                               int is_method, int allow_fwd,
                                               uint32_t *out_fwd_gf2_pc,
                                               JSFunctionBytecode **out_fwd_m_cb);

/* Match 1-level forwarding tail-call wrapper:
 * `<leaf prefix pushing recv> + OP_get_field2(m) + [OP_get_arg0..3]*argc + OP_tail_call_method(argc)`
 * where `cb`'s warmed 1-way Call-IC points to an inlineable leaf `m_cb` (e.g. Plan.size/constraintAt). */
static int a64_t2_match_fwd_tail_method(JSContext *ctx, JSFunctionBytecode *caller_b,
                                        JSFunctionBytecode *cb, uint32_t *out_gf2_pc,
                                        uint32_t *out_argc, uint8_t out_arg_idx[2],
                                        JSFunctionBytecode **out_m_cb)
{
#ifdef QJS_PROPERTY_IC
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    if (!jrt || !cb || !cb->byte_code_buf || cb->byte_code_len < 9 || cb->byte_code_len > 64)
        return 0;
    if (!cb->tjit_code || cb->tjit_code->call_ic_cnt == 0 || !jrt->call_ic_pool)
        return 0;
    const uint8_t *cbc = cb->byte_code_buf;
    uint32_t clen = (uint32_t)cb->byte_code_len;
    uint32_t tc_pc = clen - 3u;
    if (cbc[tc_pc] != OP_tail_call_method)
        return 0;
    uint32_t argc = get_u16(cbc + tc_pc + 1u);
    if (argc > 2u || tc_pc < 5u + argc)
        return 0;
    uint32_t gf2_pc = tc_pc - argc - 5u;
    if (cbc[gf2_pc] != OP_get_field2)
        return 0;
    for (uint32_t ai = 0; ai < argc; ai++) {
        uint8_t aop = cbc[gf2_pc + 5u + ai];
        if (aop < OP_get_arg0 || aop > OP_get_arg3)
            return 0;
        uint8_t idx = (uint8_t)(aop - OP_get_arg0);
        if (idx >= (uint8_t)cb->arg_count)
            return 0;
        if (out_arg_idx)
            out_arg_idx[ai] = idx;
    }
    if (ctx->rt->property_ic_mode != 1 || cb->property_ic == JS_IC_DISABLED)
        return 0;
    JSPropertyICSite *gs = tc_compile_ic_site(ctx, cb, cbc + gf2_pc);
    if (!gs || gs->megamorphic || gs->count == 0 || !gs->primary.shape)
        return 0;
    const TJitCallICSite *pool = (const TJitCallICSite *)jrt->call_ic_pool;
    const TJitCallICSite *mcic = NULL;
    for (uint32_t ci = 0; ci < cb->tjit_code->call_ic_cnt; ci++) {
        if (pool[cb->tjit_code->call_ic_base + ci].pc_off == tc_pc) {
            mcic = &pool[cb->tjit_code->call_ic_base + ci];
            break;
        }
    }
    if (!mcic || mcic->megamorphic || mcic->count != 1u || mcic->epoch != jrt->bc_free_epoch)
        return 0;
    JSFunctionBytecode *m_cb = tjit_cic_target_bc(mcic->targets[0]);
    if (!m_cb || m_cb == cb || m_cb == caller_b || m_cb->var_count != 0 ||
        m_cb->closure_var_count != 0 || m_cb->stack_size > 4)
        return 0;
    if (!a64_t2_is_inlineable_leaf_callee_ex(ctx, caller_b, m_cb, NULL, 1, 0, NULL, NULL))
        return 0;
    if (out_gf2_pc)
        *out_gf2_pc = gf2_pc;
    if (out_argc)
        *out_argc = argc;
    if (out_m_cb)
        *out_m_cb = m_cb;
    return 1;
#else
    (void)ctx;
    (void)caller_b;
    (void)cb;
    (void)out_gf2_pc;
    (void)out_argc;
    (void)out_arg_idx;
    (void)out_m_cb;
    return 0;
#endif
}

static int a64_t2_is_inlineable_leaf_callee_ex(JSContext *ctx, JSFunctionBytecode *caller_b,
                                               JSFunctionBytecode *cb, JSVarRef **cb_vrefs,
                                               int is_method, int allow_fwd,
                                               uint32_t *out_fwd_gf2_pc,
                                               JSFunctionBytecode **out_fwd_m_cb)
{
    if (!cb || cb == caller_b || cb->realm != ctx || cb->func_kind != JS_FUNC_NORMAL)
        return 0;
    if (cb->is_derived_class_constructor || cb->need_home_object)
        return 0;
    if (!cb->byte_code_buf || cb->byte_code_len <= 0 || cb->byte_code_len > 96)
        return 0;
    if (cb->arg_count > 4 || cb->var_count > 4 || cb->stack_size > 8 || cb->var_ref_count != 0 ||
        cb->closure_var_count > 4)
        return 0;
#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_script_registry(ctx->rt) != NULL))
        return 0;
#endif

    const uint8_t *cbc = cb->byte_code_buf;
    uint32_t clen = (uint32_t)cb->byte_code_len;
    uint32_t fwd_gf2_pc = clen;
    JSFunctionBytecode *fwd_m_cb = NULL;
    if (allow_fwd && cb->var_count == 0 &&
        a64_t2_match_fwd_tail_method(ctx, caller_b, cb, &fwd_gf2_pc, NULL, NULL, &fwd_m_cb)) {
        clen = fwd_gf2_pc;
    }
    if (out_fwd_gf2_pc)
        *out_fwd_gf2_pc = fwd_gf2_pc;
    if (out_fwd_m_cb)
        *out_fwd_m_cb = fwd_m_cb;
    int8_t sp_at[97];
    for (uint32_t i = 0; i <= clen; i++)
        sp_at[i] = -2;
    sp_at[0] = 0;

    int seen_heap_write = 0;
    uint32_t max_fwd_tgt = 0;
    (void)cb_vrefs;

    for (uint32_t p = 0; p < clen;) {
        int op = cbc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > clen)
            return 0;
        if (sp_at[p] < 0)
            return 0;

        int npop = (op == OP_call1) ? 2
                   : (op == OP_call_method && p + 3u <= clen && get_u16(cbc + p + 1) == 1u)
                       ? 3
                       : tc_op_npop[op];
        int npush = tc_op_npush[op];
        int32_t cur_h = sp_at[p];
        if (cur_h < npop || cur_h - npop + npush > 8)
            return 0;
        int32_t next_h = cur_h - npop + npush;

        if (seen_heap_write) {
            /* After any committed heap write (OP_put_field), only infallible straight-line ops allowed! */
            switch (op) {
#ifndef QJS_DEBUGGER
            case OP_nop:
#endif
            case OP_undefined:
            case OP_null:
            case OP_push_false:
            case OP_push_true:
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
            case OP_dup:
            case OP_return:
            case OP_return_undef:
                break;
            case OP_push_this:
                if (!is_method && !cb->is_strict_mode)
                    return 0;
                break;
            case OP_get_arg0:
            case OP_get_arg1:
            case OP_get_arg2:
            case OP_get_arg3:
                if ((uint32_t)(op - OP_get_arg0) >= (uint32_t)cb->arg_count)
                    return 0;
                break;
            case OP_get_arg:
                if (get_u16(cbc + p + 1) >= (uint32_t)cb->arg_count)
                    return 0;
                break;
            case OP_get_loc0:
            case OP_get_loc1:
            case OP_get_loc2:
            case OP_get_loc3:
                if ((uint32_t)(op - OP_get_loc0) >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_get_loc8:
                if (cbc[p + 1] >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_get_loc:
                if (get_u16(cbc + p + 1) >= (uint32_t)cb->var_count)
                    return 0;
                break;
            default:
                return 0;
            }
        } else {
            switch (op) {
#ifndef QJS_DEBUGGER
            case OP_nop:
#endif
            case OP_drop:
            case OP_dup:
            case OP_swap:
            case OP_nip:
            case OP_undefined:
            case OP_null:
            case OP_push_false:
            case OP_push_true:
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
            case OP_push_empty_string:
            case OP_add:
            case OP_sub:
            case OP_mul:
            case OP_div:
            case OP_mod:
            case OP_shl:
            case OP_sar:
            case OP_shr:
            case OP_and:
            case OP_or:
            case OP_xor:
            case OP_neg:
            case OP_plus:
            case OP_not:
            case OP_lnot:
            case OP_inc:
            case OP_dec:
            case OP_lt:
            case OP_lte:
            case OP_gt:
            case OP_gte:
            case OP_eq:
            case OP_neq:
            case OP_strict_eq:
            case OP_strict_neq:
            case OP_is_undefined:
            case OP_is_null:
            case OP_is_undefined_or_null:
            case OP_push_atom_value:
            case OP_get_length:
            case OP_get_array_el:
            case OP_return:
            case OP_return_undef:
                break;
            case OP_typeof:
                if (!(p + 6u < clen && cbc[p + 1u] == OP_push_atom_value &&
                      (cbc[p + 6u] == OP_strict_eq || cbc[p + 6u] == OP_strict_neq ||
                       cbc[p + 6u] == OP_eq || cbc[p + 6u] == OP_neq)))
                    return 0;
                break;
            case OP_get_var_ref0:
            case OP_get_var_ref1:
            case OP_get_var_ref2:
            case OP_get_var_ref3:
                if (is_method || (int)(op - OP_get_var_ref0) >= cb->closure_var_count)
                    return 0;
                break;
            case OP_get_var_ref:
            case OP_get_var_ref_check:
                if (is_method || (int)get_u16(cbc + p + 1) >= cb->closure_var_count)
                    return 0;
                break;
            case OP_get_var:
            case OP_get_var_undef: {
#ifdef QJS_PROPERTY_IC
                if (ctx->rt->property_ic_mode != 1 || ctx != cb->realm ||
                    !ctx->rt->property_ic_epoch || !JS_IsObject(ctx->global_var_obj) ||
                    !JS_IsObject(ctx->global_obj))
                    return 0;
                JSObject *gvo = JS_VALUE_GET_OBJ(ctx->global_var_obj);
                JSObject *go = JS_VALUE_GET_OBJ(ctx->global_obj);
                if (gvo->class_id != JS_CLASS_OBJECT || gvo->is_exotic ||
                    go->class_id != JS_CLASS_OBJECT || go->is_exotic)
                    return 0;
                JSAtom gv_atom = (JSAtom)get_u32(cbc + p + 1);
                JSProperty *gpr = NULL;
                JSShapeProperty *gprs = find_own_property(&gpr, gvo, gv_atom);
                if (!gprs)
                    gprs = find_own_property(&gpr, go, gv_atom);
                if (!gprs || (gprs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL)
                    return 0;
                break;
#else
                return 0;
#endif
            }
            case OP_call_method:
                return 0;
            case OP_call1:
                return 0;
            case OP_push_this:
                if (!is_method && !cb->is_strict_mode)
                    return 0;
                break;
            case OP_push_const8:
            case OP_push_const: {
                uint32_t cidx = (op == OP_push_const8) ? cbc[p + 1] : get_u32(cbc + p + 1);
                if (!cb->cpool || cidx >= (uint32_t)cb->cpool_count)
                    return 0;
                int ctg = JS_VALUE_GET_TAG(cb->cpool[cidx]);
                if (ctg != JS_TAG_INT && ctg != JS_TAG_BOOL && ctg != JS_TAG_NULL &&
                    ctg != JS_TAG_UNDEFINED && ctg != JS_TAG_FLOAT64 && ctg != JS_TAG_STRING)
                    return 0;
                break;
            }
            case OP_get_arg0:
            case OP_get_arg1:
            case OP_get_arg2:
            case OP_get_arg3:
                if ((uint32_t)(op - OP_get_arg0) >= (uint32_t)cb->arg_count)
                    return 0;
                break;
            case OP_get_arg:
                if (get_u16(cbc + p + 1) >= (uint32_t)cb->arg_count)
                    return 0;
                break;
            case OP_get_loc0:
            case OP_get_loc1:
            case OP_get_loc2:
            case OP_get_loc3:
                if ((uint32_t)(op - OP_get_loc0) >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_get_loc8:
                if (cbc[p + 1] >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_get_loc:
                if (get_u16(cbc + p + 1) >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_get_loc0_loc1:
                if (cb->var_count < 2)
                    return 0;
                break;
            case OP_put_loc0:
            case OP_put_loc1:
            case OP_put_loc2:
            case OP_put_loc3:
                if ((uint32_t)(op - OP_put_loc0) >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_put_loc8:
                if (cbc[p + 1] >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_put_loc:
                if (get_u16(cbc + p + 1) >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_set_loc0:
            case OP_set_loc1:
            case OP_set_loc2:
            case OP_set_loc3:
                if ((uint32_t)(op - OP_set_loc0) >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_set_loc8:
                if (cbc[p + 1] >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_set_loc:
                if (get_u16(cbc + p + 1) >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_inc_loc:
            case OP_dec_loc:
            case OP_add_loc:
                if (cbc[p + 1] >= (uint32_t)cb->var_count)
                    return 0;
                break;
            case OP_get_field: {
#ifdef QJS_PROPERTY_IC
                if (ctx->rt->property_ic_mode != 1 || cb->property_ic == JS_IC_DISABLED)
                    return 0;
                JSPropertyICSite *gs = tc_compile_ic_site(ctx, cb, cbc + p);
                if (!gs || gs->megamorphic)
                    return 0;
                if (gs->count > 0 && gs->primary.shape && gs->primary.kind != JS_IC_OWN &&
                    gs->primary.kind != JS_IC_PROTO)
                    return 0;
                break;
#else
                return 0;
#endif
            }
            case OP_put_field: {
#ifdef QJS_PROPERTY_IC
                if (p < max_fwd_tgt || ctx->rt->property_ic_mode != 1 ||
                    cb->property_ic == JS_IC_DISABLED)
                    return 0;
                JSPropertyICSite *ps = tc_compile_ic_site(ctx, cb, cbc + p);
                if (!ps || ps->megamorphic || ps->count == 0 || !ps->primary.shape ||
                    ps->primary.kind != JS_IC_REPLACE)
                    return 0;
                seen_heap_write = 1;
                break;
#else
                return 0;
#endif
            }
            case OP_goto8:
            case OP_goto16:
            case OP_goto:
            case OP_if_false8:
            case OP_if_false:
            case OP_if_true8:
            case OP_if_true: {
                int32_t tgt = tc_branch_target(cbc, p, op);
                if (tgt <= (int32_t)p || (uint32_t)tgt >= clen)
                    return 0;
                if (sp_at[tgt] == -2)
                    sp_at[tgt] = (int8_t)next_h;
                else if (sp_at[tgt] != next_h)
                    return 0;
                if ((uint32_t)tgt > max_fwd_tgt)
                    max_fwd_tgt = (uint32_t)tgt;
                break;
            }
            default:
                return 0;
            }
        }

        uint32_t np = p + (uint32_t)sz;
        if (op != OP_goto8 && op != OP_goto16 && op != OP_goto && op != OP_return &&
            op != OP_return_undef && (np < clen || (fwd_m_cb != NULL && np == clen))) {
            if (sp_at[np] == -2)
                sp_at[np] = (int8_t)next_h;
            else if (sp_at[np] != next_h)
                return 0;
        }
        p = np;
    }
    if (fwd_m_cb != NULL && (seen_heap_write || max_fwd_tgt > 0 || sp_at[clen] != 1))
        return 0;
    return 1;
}

static int a64_t2_is_inlineable_leaf_callee(JSContext *ctx, JSFunctionBytecode *caller_b,
                                            JSFunctionBytecode *cb, JSVarRef **cb_vrefs,
                                            int is_method)
{
    return a64_t2_is_inlineable_leaf_callee_ex(ctx, caller_b, cb, cb_vrefs, is_method, 1, NULL,
                                               NULL);
}

/* Emit pure-ASM JSValue range decref [X12 .. X12 + count*16) with out-of-line tjit_asm_free_vals fallback */
static void a64_t2_emit_inl_free_range(TJitBuf *c, TJitRuntime *jrt, int ptr_reg, int cnt_reg)
{
    int32_t done_lbl = tb_new_label(c), lp_lbl = tb_new_label(c);
    int32_t nx_lbl = tb_new_label(c), cold_lbl = tb_new_label(c);
    a64_cbz_lbl(c, 0, cnt_reg, done_lbl);
    tb_bind_label(c, lp_lbl);
    a64_ldp_jsval(c, A64_X14, A64_X15, ptr_reg, 0);
    a64_cmn_ri(c, 0, A64_X15, 9);
    a64_b_cond_lbl(c, A64_CC_LO, nx_lbl);
    a64_ldr32(c, A64_X8, A64_X14, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X8, 1);
    a64_b_cond_lbl(c, A64_CC_LE, cold_lbl);
    a64_sub_ri(c, 0, A64_X8, A64_X8, 1);
    a64_str32(c, A64_X8, A64_X14, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, nx_lbl);
    a64_add_ri(c, 1, ptr_reg, ptr_reg, 16);
    a64_subs_ri32(c, cnt_reg, cnt_reg, 1);
    a64_b_cond_lbl(c, A64_CC_NE, lp_lbl);
    a64_b_lbl(c, done_lbl);

    tb_bind_label(c, cold_lbl);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_mov_rr(c, 1, A64_X1, ptr_reg);
    a64_mov_rr(c, 0, A64_X2, cnt_reg);
    a64_call_abs(c, a64_free_vals_fn_addr(jrt));
    tb_bind_label(c, done_lbl);
}

/* Emit inlined acyclic leaf callee body using native scratch [SP + 160 .. SP + 455].
 * Caller has already populated:
 *   [SP + A64_T2_INL_SAVED_SP] = caller_sp
 *   [SP + A64_T2_INL_THIS_OFF] = borrowed this_val (16B)
 *   [SP + A64_T2_INL_ARG_OFF + 0..63] = borrowed arg0..arg3 (padded with JS_UNDEFINED)
 * On commit: pops & frees `caller_pop_slots` from `[caller_sp - caller_pop_slots*16 .. caller_sp)`,
 *            pushes result (unless `fuse_drop`), and jumps to `done_lbl`.
 * On abort (guaranteed prior to any heap mutation): frees live `inl_stk_buf` & `inl_var_buf`,
 *            restores `X21 = caller_sp`, and jumps to `abort_target_lbl`! */
static void a64_t2_emit_inlined_ops(A64T2Ctx *cu, JSFunctionBytecode *cb, JSVarRef **cb_vrefs,
                                    uint32_t caller_pop_slots, uint32_t limit_len,
                                    int32_t inl_ret_lbl, int32_t inl_abort_lbl)
{
    JSContext *ctx = cu->ctx;
    TJitBuf *c = &cu->code;
    const uint8_t *cbc = cb->byte_code_buf;
    uint32_t clen = limit_len;

    int32_t lbls[97];
    for (uint32_t i = 0; i <= clen; i++)
        lbls[i] = -1;
    for (uint32_t p = 0; p < clen;) {
        int op = cbc[p], sz = tc_opcode_size(op);
        int32_t tgt = tc_branch_target(cbc, p, op);
        if (tgt >= 0 && (uint32_t)tgt < clen && lbls[tgt] < 0)
            lbls[tgt] = tb_new_label(c);
        p += (uint32_t)sz;
    }

    for (uint32_t p = 0; p < clen;) {
        if (lbls[p] >= 0)
            tb_bind_label(c, lbls[p]);
        int op = cbc[p];
        int sz = tc_opcode_size(op);

        switch (op) {
        case OP_nop:
            break;
        case OP_undefined:
            a64_emit_push_tag_val(c, JS_TAG_UNDEFINED, 0);
            break;
        case OP_null:
            a64_emit_push_tag_val(c, JS_TAG_NULL, 0);
            break;
        case OP_push_false:
        case OP_push_true:
            a64_emit_push_tag_val(c, JS_TAG_BOOL, (op == OP_push_true) ? 1u : 0u);
            break;
        case OP_push_minus1:
        case OP_push_0:
        case OP_push_1:
        case OP_push_2:
        case OP_push_3:
        case OP_push_4:
        case OP_push_5:
        case OP_push_6:
        case OP_push_7:
            a64_emit_push_i32(c, op - OP_push_0);
            break;
        case OP_push_i8:
            a64_emit_push_i32(c, (int8_t)cbc[p + 1]);
            break;
        case OP_push_i16:
            a64_emit_push_i32(c, (int16_t)get_u16(cbc + p + 1));
            break;
        case OP_push_i32:
            a64_emit_push_i32(c, (int32_t)get_u32(cbc + p + 1));
            break;
        case OP_push_empty_string: {
            JSValue es = js_empty_string(ctx->rt);
            void *sptr = JS_VALUE_GET_PTR(es);
            a64_mov_ri64(c, A64_X0, (uint64_t)(uintptr_t)sptr);
            a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X8, A64_X8, 1);
            a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_mov_ri64(c, A64_X1, JS_TAG_STRING);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            JS_FreeValue(ctx, es);
            break;
        }
        case OP_push_const8:
        case OP_push_const: {
            uint32_t cidx = (op == OP_push_const8) ? cbc[p + 1] : get_u32(cbc + p + 1);
            JSValue cv = cb->cpool[cidx];
            int ctg = JS_VALUE_GET_TAG(cv);
            if (ctg == JS_TAG_STRING) {
                void *sptr = JS_VALUE_GET_PTR(cv);
                a64_mov_ri64(c, A64_X0, (uint64_t)(uintptr_t)sptr);
                a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X8, A64_X8, 1);
                a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_mov_ri64(c, A64_X1, JS_TAG_STRING);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            } else if (ctg == JS_TAG_FLOAT64) {
                a64_emit_push_tag_val(c, JS_TAG_FLOAT64, cv.u.uint64);
            } else {
                a64_emit_push_tag_val(c, ctg, (uint64_t)(uint32_t)JS_VALUE_GET_INT(cv));
            }
            break;
        }
        case OP_push_this:
            if (cb->is_strict_mode || caller_pop_slots == 1u) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, A64_T2_INL_THIS_OFF);
            } else {
                /* Non-strict method call: coerce undefined/null this to global_obj, abort on primitive boxing */
                int32_t th_ok = tb_new_label(c), th_glob = tb_new_label(c);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, A64_T2_INL_THIS_OFF);
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_EQ, th_ok);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_EQ, th_glob);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_NULL);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                tb_bind_label(c, th_glob);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_CTX,
                              (int32_t)offsetof(JSContext, global_obj));
                tb_bind_label(c, th_ok);
            }
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;

        case OP_get_arg0:
        case OP_get_arg1:
        case OP_get_arg2:
        case OP_get_arg3:
        case OP_get_arg: {
            uint32_t idx = (op == OP_get_arg) ? get_u16(cbc + p + 1) : (uint32_t)(op - OP_get_arg0);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, A64_T2_INL_ARG_OFF + (int32_t)(idx * 16u));
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_get_loc0:
        case OP_get_loc1:
        case OP_get_loc2:
        case OP_get_loc3:
        case OP_get_loc8:
        case OP_get_loc: {
            uint32_t idx = (op == OP_get_loc)    ? get_u16(cbc + p + 1)
                           : (op == OP_get_loc8) ? cbc[p + 1]
                                                 : (uint32_t)(op - OP_get_loc0);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, A64_T2_INL_VAR_OFF + (int32_t)(idx * 16u));
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_get_loc0_loc1:
            for (int k = 0; k < 2; k++) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, A64_T2_INL_VAR_OFF + k * 16);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, k * 16);
            }
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            break;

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
        case OP_set_loc: {
            int is_set =
                (op >= OP_set_loc0 && op <= OP_set_loc3) || op == OP_set_loc8 || op == OP_set_loc;
            uint32_t idx = (op == OP_put_loc || op == OP_set_loc) ? get_u16(cbc + p + 1)
                           : (op == OP_put_loc8 || op == OP_set_loc8)
                               ? cbc[p + 1]
                               : (uint32_t)(op - (is_set ? OP_set_loc0 : OP_put_loc0));
            int32_t voff = A64_T2_INL_VAR_OFF + (int32_t)(idx * 16u);
            int32_t old_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_SP, voff);
            a64_cmn_ri(c, 0, A64_X9, 9);
            a64_b_cond_lbl(c, A64_CC_LO, old_ok);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
            a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, old_ok);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            if (is_set)
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            else
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_SP, voff);
            break;
        }
        case OP_inc_loc:
        case OP_dec_loc: {
            int32_t voff = A64_T2_INL_VAR_OFF + (int32_t)(cbc[p + 1] * 16u);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_SP, voff);
            a64_cbnz_lbl(c, 0, A64_X9, inl_abort_lbl);
            if (op == OP_inc_loc)
                a64_adds_ri32(c, A64_X8, A64_X8, 1);
            else
                a64_subs_ri32(c, A64_X8, A64_X8, 1);
            a64_b_cond_lbl(c, A64_CC_VS, inl_abort_lbl);
            a64_stp_jsval(c, A64_X8, A64_XZR, A64_SP, voff);
            break;
        }
        case OP_add_loc: {
            int32_t voff = A64_T2_INL_VAR_OFF + (int32_t)(cbc[p + 1] * 16u);
            int32_t try_f = tb_new_label(c), do_f = tb_new_label(c), done_al = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_SP, voff);
            a64_ldp_jsval(c, A64_X10, A64_X11, A64_TJIT_SP, -16);
            a64_orr_rr(c, 0, A64_X12, A64_X9, A64_X11);
            a64_cbnz_lbl(c, 0, A64_X12, try_f);
            a64_adds_rr32(c, A64_X12, A64_X8, A64_X10);
            a64_b_cond_lbl(c, A64_CC_VS, try_f);
            a64_stp_jsval(c, A64_X12, A64_XZR, A64_SP, voff);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_b_lbl(c, done_al);

            tb_bind_label(c, try_f);
            {
                int32_t l_nf = tb_new_label(c), chk_r = tb_new_label(c), r_nf = tb_new_label(c);
                a64_cbnz_lbl(c, 0, A64_X9, l_nf);
                a64_scvtf_dx32(c, A64_D0, A64_X8);
                a64_b_lbl(c, chk_r);
                tb_bind_label(c, l_nf);
                a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_fmov_dx(c, A64_D0, A64_X8);

                tb_bind_label(c, chk_r);
                a64_cbnz_lbl(c, 0, A64_X11, r_nf);
                a64_scvtf_dx32(c, A64_D1, A64_X10);
                a64_b_lbl(c, do_f);
                tb_bind_label(c, r_nf);
                a64_cmp_ri(c, 0, A64_X11, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_fmov_dx(c, A64_D1, A64_X10);
            }
            tb_bind_label(c, do_f);
            a64_fadd_d(c, A64_D0, A64_D0, A64_D1);
            a64_fmov_xd(c, A64_X12, A64_D0);
            a64_mov_ri64(c, A64_X13, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_SP, voff);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            tb_bind_label(c, done_al);
            break;
        }

        case OP_drop: {
            int32_t d_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X9, 9);
            a64_b_cond_lbl(c, A64_CC_LO, d_ok);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
            a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, d_ok);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_nip: {
            int32_t n_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
            a64_cmn_ri(c, 0, A64_X9, 9);
            a64_b_cond_lbl(c, A64_CC_LO, n_ok);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
            a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, n_ok);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_dup:
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        case OP_swap:
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            break;

        case OP_add:
        case OP_sub:
        case OP_mul:
        case OP_div:
        case OP_mod:
        case OP_shl:
        case OP_sar:
        case OP_shr:
        case OP_and:
        case OP_or:
        case OP_xor: {
            int32_t op_done = tb_new_label(c);
            a64_ldp_jsval(c, A64_X0, A64_X8, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X1, A64_X9, A64_TJIT_SP, -16);
            if (op == OP_add || op == OP_sub || op == OP_mul || op == OP_div) {
                int32_t try_f = tb_new_label(c), do_f = tb_new_label(c);
                if (op != OP_div) {
                    a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
                    a64_cbnz_lbl(c, 0, A64_X10, try_f);
                    if (op == OP_add) {
                        int32_t ovf = tb_new_label(c);
                        a64_adds_rr32(c, A64_X10, A64_X0, A64_X1);
                        a64_b_cond_lbl(c, A64_CC_VS, ovf);
                        a64_stp_jsval(c, A64_X10, A64_XZR, A64_TJIT_SP, -32);
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, op_done);
                        tb_bind_label(c, ovf);
                    } else if (op == OP_sub) {
                        int32_t ovf = tb_new_label(c);
                        a64_subs_rr32(c, A64_X10, A64_X0, A64_X1);
                        a64_b_cond_lbl(c, A64_CC_VS, ovf);
                        a64_stp_jsval(c, A64_X10, A64_XZR, A64_TJIT_SP, -32);
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, op_done);
                        tb_bind_label(c, ovf);
                    } else {
                        int32_t ovf = tb_new_label(c), st_i = tb_new_label(c);
                        a64_smull_rr(c, A64_X10, A64_X0, A64_X1);
                        a64_cmp_sxtw(c, A64_X10, A64_X10);
                        a64_b_cond_lbl(c, A64_CC_NE, ovf);
                        a64_cbnz_lbl(c, 0, A64_X10, st_i);
                        a64_orr_rr(c, 0, A64_X11, A64_X0, A64_X1);
                        a64_tbnz_lbl(c, A64_X11, 31, ovf);
                        tb_bind_label(c, st_i);
                        a64_mov_rr(c, 0, A64_X10, A64_X10);
                        a64_stp_jsval(c, A64_X10, A64_XZR, A64_TJIT_SP, -32);
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, op_done);
                        tb_bind_label(c, ovf);
                    }
                    a64_scvtf_dx32(c, A64_D0, A64_X0);
                    a64_scvtf_dx32(c, A64_D1, A64_X1);
                    a64_b_lbl(c, do_f);
                }
                tb_bind_label(c, try_f);
                {
                    int32_t l_nf = tb_new_label(c), chk_r = tb_new_label(c), r_nf = tb_new_label(c);
                    a64_cbnz_lbl(c, 0, A64_X8, l_nf);
                    a64_scvtf_dx32(c, A64_D0, A64_X0);
                    a64_b_lbl(c, chk_r);
                    tb_bind_label(c, l_nf);
                    a64_cmp_ri(c, 0, A64_X8, JS_TAG_FLOAT64);
                    a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                    a64_fmov_dx(c, A64_D0, A64_X0);

                    tb_bind_label(c, chk_r);
                    a64_cbnz_lbl(c, 0, A64_X9, r_nf);
                    a64_scvtf_dx32(c, A64_D1, A64_X1);
                    a64_b_lbl(c, do_f);
                    tb_bind_label(c, r_nf);
                    a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
                    a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                    a64_fmov_dx(c, A64_D1, A64_X1);
                }
                tb_bind_label(c, do_f);
                if (op == OP_add)
                    a64_fadd_d(c, A64_D0, A64_D0, A64_D1);
                else if (op == OP_sub)
                    a64_fsub_d(c, A64_D0, A64_D0, A64_D1);
                else if (op == OP_mul)
                    a64_fmul_d(c, A64_D0, A64_D0, A64_D1);
                else
                    a64_fdiv_d(c, A64_D0, A64_D0, A64_D1);
                a64_fmov_xd(c, A64_X10, A64_D0);
                a64_mov_ri64(c, A64_X11, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X10, A64_X11, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                tb_bind_label(c, op_done);
                break;
            }
            a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
            a64_cbnz_lbl(c, 0, A64_X10, inl_abort_lbl);
            if (op == OP_mod) {
                a64_cmp_ri(c, 0, A64_X0, 0);
                a64_b_cond_lbl(c, A64_CC_LT, inl_abort_lbl);
                a64_cmp_ri(c, 0, A64_X1, 0);
                a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
                a64_udiv_rr32(c, A64_X10, A64_X0, A64_X1);
                a64_msub(c, 0, A64_X10, A64_X10, A64_X1, A64_X0);
            } else if (op == OP_and) {
                a64_and_rr(c, 0, A64_X10, A64_X0, A64_X1);
            } else if (op == OP_or) {
                a64_orr_rr(c, 0, A64_X10, A64_X0, A64_X1);
            } else if (op == OP_xor) {
                a64_eor_rr(c, 0, A64_X10, A64_X0, A64_X1);
            } else if (op == OP_shl) {
                a64_lslv_rr(c, 0, A64_X10, A64_X0, A64_X1);
            } else if (op == OP_sar) {
                a64_asrv_rr(c, 0, A64_X10, A64_X0, A64_X1);
            } else { /* OP_shr */
                int32_t shr_i = tb_new_label(c);
                a64_lsrv_rr(c, 0, A64_X10, A64_X0, A64_X1);
                a64_tbz_lbl(c, A64_X10, 31, shr_i);
                a64_scvtf_dx64(c, A64_D0, A64_X10);
                a64_fmov_xd(c, A64_X10, A64_D0);
                a64_mov_ri64(c, A64_X11, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X10, A64_X11, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, op_done);
                tb_bind_label(c, shr_i);
            }
            a64_stp_jsval(c, A64_X10, A64_XZR, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            tb_bind_label(c, op_done);
            break;
        }

        case OP_neg: {
            int32_t neg_f = tb_new_label(c), neg_zero = tb_new_label(c), neg_done = tb_new_label(c);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_cbnz_lbl(c, 0, A64_X1, neg_f);
            a64_cbz_lbl(c, 0, A64_X0, neg_zero);
            a64_subs_rr32(c, A64_X8, A64_XZR, A64_X0);
            a64_b_cond_lbl(c, A64_CC_VS, inl_abort_lbl);
            a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, -16);
            a64_b_lbl(c, neg_done);
            tb_bind_label(c, neg_zero);
            a64_mov_ri64(c, A64_X8, 0x8000000000000000ULL);
            a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
            a64_b_lbl(c, neg_done);
            tb_bind_label(c, neg_f);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_fmov_dx(c, A64_D0, A64_X0);
            a64_fneg_d(c, A64_D0, A64_D0);
            a64_fmov_xd(c, A64_X8, A64_D0);
            a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
            tb_bind_label(c, neg_done);
            break;
        }
        case OP_plus: {
            int32_t pl_ok = tb_new_label(c);
            a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
            a64_cbz_lbl(c, 0, A64_X1, pl_ok);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            tb_bind_label(c, pl_ok);
            break;
        }
        case OP_not: {
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_cbnz_lbl(c, 0, A64_X1, inl_abort_lbl);
            a64_mvn_rr(c, 0, A64_X0, A64_X0);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
            break;
        }
        case OP_inc:
        case OP_dec: {
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_cbnz_lbl(c, 0, A64_X1, inl_abort_lbl);
            if (op == OP_inc)
                a64_adds_ri32(c, A64_X0, A64_X0, 1);
            else
                a64_subs_ri32(c, A64_X0, A64_X0, 1);
            a64_b_cond_lbl(c, A64_CC_VS, inl_abort_lbl);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
            break;
        }
        case OP_lnot: {
            int32_t ln_nu = tb_new_label(c), ln_chk = tb_new_label(c), ln_st = tb_new_label(c);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_BOOL);
            a64_b_cond_lbl(c, A64_CC_EQ, ln_chk);
            a64_cbz_lbl(c, 0, A64_X1, ln_chk);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_NULL);
            a64_b_cond_lbl(c, A64_CC_EQ, ln_nu);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            tb_bind_label(c, ln_nu);
            a64_mov_ri32(c, A64_X0, 1);
            a64_b_lbl(c, ln_st);
            tb_bind_label(c, ln_chk);
            a64_cmp_ri(c, 0, A64_X0, 0);
            a64_cset(c, 0, A64_X0, A64_CC_EQ);
            tb_bind_label(c, ln_st);
            a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            break;
        }
        case OP_push_atom_value: {
            uint32_t av = get_u32(cbc + p + 1);
            if (__JS_AtomIsTaggedInt((JSAtom)av))
                goto a64_inl_abort_op;
            JSString *astr = ctx->rt->atom_array[av];
            a64_mov_ri64(c, A64_X0, (uint64_t)(uintptr_t)astr);
            a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X8, A64_X8, 1);
            a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_mov_ri64(c, A64_X1, JS_TAG_STRING);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_typeof: {
            uint32_t t_atom = get_u32(cbc + p + 2u);
            int cop2 = cbc[p + 6u];
            int is_neq = (cop2 == OP_strict_neq || cop2 == OP_neq);
            size_t hdda_o = tjit_bf_layout()->obj_htmldda_off;
            uint8_t hdda_m = tjit_bf_layout()->obj_htmldda_mask;
            int32_t tf_t = tb_new_label(c), tf_f = tb_new_label(c), tf_c = tb_new_label(c),
                    tf_nr = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X9, 9);
            a64_b_cond_lbl(c, A64_CC_LO, tf_nr);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            tb_bind_label(c, tf_nr);
            if (t_atom == JS_ATOM_symbol) {
                a64_cmn_ri(c, 0, A64_X9, -JS_TAG_SYMBOL);
                a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                a64_b_lbl(c, tf_f);
            } else if (t_atom == JS_ATOM_string) {
                a64_add_ri(c, 0, A64_X11, A64_X9, 7);
                a64_cmp_ri(c, 0, A64_X11, 1);
                a64_b_cond_lbl(c, A64_CC_LS, tf_t);
                a64_b_lbl(c, tf_f);
            } else if (t_atom == JS_ATOM_number) {
                a64_cbz_lbl(c, 0, A64_X9, tf_t);
                a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                a64_b_lbl(c, tf_f);
            } else if (t_atom == JS_ATOM_boolean) {
                a64_cmp_ri(c, 0, A64_X9, JS_TAG_BOOL);
                a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                a64_b_lbl(c, tf_f);
            } else if (t_atom == JS_ATOM_undefined) {
                a64_cmp_ri(c, 0, A64_X9, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                if (hdda_m) {
                    a64_cmn_ri(c, 0, A64_X9, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, tf_f);
                    a64_ldrb(c, A64_X11, A64_X8, (int64_t)hdda_o);
                    a64_mov_ri32(c, A64_X12, hdda_m);
                    a64_tst_rr(c, 0, A64_X11, A64_X12);
                    a64_b_cond_lbl(c, A64_CC_NE, tf_t);
                }
                a64_b_lbl(c, tf_f);
            } else {
                goto a64_inl_abort_op;
            }
            tb_bind_label(c, tf_t);
            a64_mov_ri32(c, A64_X0, is_neq ? 0 : 1);
            a64_b_lbl(c, tf_c);
            tb_bind_label(c, tf_f);
            a64_mov_ri32(c, A64_X0, is_neq ? 1 : 0);
            tb_bind_label(c, tf_c);
            {
                int32_t tf_d = tb_new_label(c);
                a64_cmn_ri(c, 0, A64_X9, 9);
                a64_b_cond_lbl(c, A64_CC_LO, tf_d);
                a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
                a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, tf_d);
            }
            a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            sz += 6;
            break;
        }
        case OP_get_var_ref0:
        case OP_get_var_ref1:
        case OP_get_var_ref2:
        case OP_get_var_ref3:
        case OP_get_var_ref:
        case OP_get_var_ref_check: {
            uint32_t vri = (op == OP_get_var_ref || op == OP_get_var_ref_check)
                               ? get_u16(cbc + p + 1)
                               : (uint32_t)(op - OP_get_var_ref0);
            a64_ldr64(c, A64_X10, A64_SP, A64_T2_INL_SAVED_SP);
            a64_ldr64(c, A64_X10, A64_X10, -(int64_t)(caller_pop_slots * 16u));
            a64_ldr64(c, A64_X10, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
            a64_cbz_lbl(c, 1, A64_X10, inl_abort_lbl);
            a64_ldr64(c, A64_X10, A64_X10, (int64_t)(vri * 8u));
            a64_cbz_lbl(c, 1, A64_X10, inl_abort_lbl);
            a64_ldr64(c, A64_X10, A64_X10, (int64_t)offsetof(JSVarRef, pvalue));
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, inl_abort_lbl);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_get_var:
        case OP_get_var_undef: {
#ifdef QJS_PROPERTY_IC
            uint32_t gv_atom = get_u32(cbc + p + 1);
            TJitGlobalCell *gc = NULL;
            if (cu->ctx == cb->realm) {
                if (!cu->jrt->gcell_pool)
                    cu->jrt->gcell_pool = calloc(32768, sizeof(TJitGlobalCell));
                if (cu->jrt->gcell_pool && cu->jrt->gcell_pool_next < 32768u) {
                    gc = &((TJitGlobalCell *)cu->jrt->gcell_pool)[cu->jrt->gcell_pool_next++];
                    tjit_populate_global_cell(cu->ctx, (JSAtom)gv_atom, gc);
                }
            }
            if (!gc || !gc->slot || !gc->epoch)
                goto a64_inl_abort_op;
            {
                int32_t gv_hit = tb_new_label(c);
                a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)gc);
                a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)&cu->ctx->rt->property_ic_epoch);
                a64_ldr64(c, A64_X10, A64_X10, 0);
                a64_cbz_lbl(c, 1, A64_X10, inl_abort_lbl);
                a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(TJitGlobalCell, epoch));
                a64_cmp_rr(c, 1, A64_X12, A64_X10);
                a64_b_cond_lbl(c, A64_CC_EQ, gv_hit);
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                a64_mov_ri32(c, A64_X1, (int32_t)gv_atom);
                a64_mov_rr(c, 1, A64_X2, A64_X11);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_populate_global_cell);
                a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)gc);
                a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)&cu->ctx->rt->property_ic_epoch);
                a64_ldr64(c, A64_X10, A64_X10, 0);
                a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(TJitGlobalCell, epoch));
                a64_cmp_rr(c, 1, A64_X12, A64_X10);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                tb_bind_label(c, gv_hit);
            }
            a64_ldr64(c, A64_X9, A64_X11, (int64_t)offsetof(TJitGlobalCell, slot));
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, inl_abort_lbl);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
#else
            goto a64_inl_abort_op;
#endif
        }
        case OP_call_method:
            goto a64_inl_abort_op;
        case OP_call1:
            goto a64_inl_abort_op;
        case OP_is_undefined:
        case OP_is_null:
        case OP_is_undefined_or_null: {
            int want_tag = (op == OP_is_undefined) ? JS_TAG_UNDEFINED : JS_TAG_NULL;
            int32_t iu_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X9, 9);
            a64_b_cond_lbl(c, A64_CC_LO, iu_ok);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
            a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, iu_ok);
            if (op == OP_is_undefined_or_null) {
                a64_sub_ri(c, 0, A64_X0, A64_X9, JS_TAG_NULL);
                a64_cmp_ri(c, 0, A64_X0, 1);
                a64_cset(c, 0, A64_X0, A64_CC_LS);
            } else {
                a64_cmp_ri(c, 0, A64_X9, want_tag);
                a64_cset(c, 0, A64_X0, A64_CC_EQ);
            }
            a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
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
            int32_t try_f = tb_new_label(c), do_f = tb_new_label(c), st_b = tb_new_label(c);
            a64_ldp_jsval(c, A64_X0, A64_X8, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X1, A64_X9, A64_TJIT_SP, -16);
            a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
            a64_cbnz_lbl(c, 0, A64_X10, try_f);
            a64_cmp_rr(c, 0, A64_X0, A64_X1);
            uint8_t icc = (op == OP_lt)                         ? A64_CC_LT
                          : (op == OP_lte)                      ? A64_CC_LE
                          : (op == OP_gt)                       ? A64_CC_GT
                          : (op == OP_gte)                      ? A64_CC_GE
                          : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                                : A64_CC_NE;
            a64_cset(c, 0, A64_X0, icc);
            a64_b_lbl(c, st_b);

            tb_bind_label(c, try_f);
            {
                int32_t l_nf = tb_new_label(c), chk_r = tb_new_label(c), r_nf = tb_new_label(c);
                a64_cbnz_lbl(c, 0, A64_X8, l_nf);
                a64_scvtf_dx32(c, A64_D0, A64_X0);
                a64_b_lbl(c, chk_r);
                tb_bind_label(c, l_nf);
                a64_cmp_ri(c, 0, A64_X8, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_fmov_dx(c, A64_D0, A64_X0);

                tb_bind_label(c, chk_r);
                a64_cbnz_lbl(c, 0, A64_X9, r_nf);
                a64_scvtf_dx32(c, A64_D1, A64_X1);
                a64_b_lbl(c, do_f);
                tb_bind_label(c, r_nf);
                a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_fmov_dx(c, A64_D1, A64_X1);
            }
            tb_bind_label(c, do_f);
            a64_fcmp_dd(c, A64_D0, A64_D1);
            if (op == OP_lt)
                a64_cset(c, 0, A64_X0, A64_CC_MI);
            else if (op == OP_lte)
                a64_cset(c, 0, A64_X0, A64_CC_LS);
            else if (op == OP_gt)
                a64_cset(c, 0, A64_X0, A64_CC_GT);
            else if (op == OP_gte)
                a64_cset(c, 0, A64_X0, A64_CC_GE);
            else if (op == OP_eq || op == OP_strict_eq) {
                int32_t nf = tb_new_label(c);
                a64_movz(c, 0, A64_X0, 0, 0);
                a64_b_cond_lbl(c, A64_CC_VS, nf);
                a64_cset(c, 0, A64_X0, A64_CC_EQ);
                tb_bind_label(c, nf);
            } else {
                int32_t nt = tb_new_label(c);
                a64_mov_ri32(c, A64_X0, 1);
                a64_b_cond_lbl(c, A64_CC_VS, nt);
                a64_cset(c, 0, A64_X0, A64_CC_NE);
                tb_bind_label(c, nt);
            }
            tb_bind_label(c, st_b);
            a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }

        case OP_goto8:
        case OP_goto16:
        case OP_goto:
            a64_b_lbl(c, lbls[tc_branch_target(cbc, p, op)]);
            break;
        case OP_if_false8:
        case OP_if_false:
        case OP_if_true8:
        case OP_if_true: {
            int is_f = (op == OP_if_false8 || op == OP_if_false);
            int32_t btgt_lbl = lbls[tc_branch_target(cbc, p, op)];
            int32_t chk_val = tb_new_label(c), is_falsy = tb_new_label(c),
                    try_str_b = tb_new_label(c), br_done = tb_new_label(c);
            size_t hdda_off = tjit_bf_layout()->obj_htmldda_off;
            uint8_t hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_BOOL);
            a64_b_cond_lbl(c, A64_CC_EQ, chk_val);
            a64_cbz_lbl(c, 0, A64_X1, chk_val);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_NULL);
            a64_b_cond_lbl(c, A64_CC_EQ, is_falsy);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_EQ, is_falsy);
            a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, try_str_b);
            a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X8, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_ldrb(c, A64_X9, A64_X0, (int64_t)hdda_off);
            a64_mov_ri32(c, A64_X10, (int32_t)hdda_mask);
            a64_tst_rr(c, 0, A64_X9, A64_X10);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X8, A64_X8, 1);
            a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            if (!is_f)
                a64_b_lbl(c, btgt_lbl);
            a64_b_lbl(c, br_done);

            tb_bind_label(c, try_str_b);
            a64_add_ri(c, 0, A64_X9, A64_X1, 7); /* JS_TAG_STRING(-7) / JS_TAG_STRING_ROPE(-6) */
            a64_cmp_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_HI, inl_abort_lbl);
            a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X8, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X8, A64_X8, 1);
            a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_ldr32(c, A64_X0, A64_X0, 0);
            a64_ubfm(c, 0, A64_X0, A64_X0, 0, 30);
            a64_b_lbl(c, chk_val);

            tb_bind_label(c, is_falsy);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            if (is_f)
                a64_b_lbl(c, btgt_lbl);
            a64_b_lbl(c, br_done);
            tb_bind_label(c, chk_val);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            if (is_f)
                a64_cbz_lbl(c, 0, A64_X0, btgt_lbl);
            else
                a64_cbnz_lbl(c, 0, A64_X0, btgt_lbl);
            tb_bind_label(c, br_done);
            break;
        }

        case OP_get_length: {
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
            int inl_ta_armed = tjit_ta_proto_intact(cu->ctx, cu->jrt);
            int32_t inl_str_lbl = tb_new_label(c), inl_gl_done = tb_new_label(c);
            int32_t inl_ta_lbl = inl_ta_armed ? tb_new_label(c) : inl_abort_lbl;
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_NE, inl_str_lbl);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_ldrh(c, A64_X11, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X11, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, inl_ta_lbl);
            a64_ldrb(c, A64_X11, A64_X8, (int64_t)fa_o);
            a64_mov_ri32(c, A64_X12, fa_m);
            a64_tst_rr(c, 0, A64_X11, A64_X12);
            a64_b_cond_lbl(c, A64_CC_EQ, inl_abort_lbl);
            a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X13, 0);
            a64_cbnz_lbl(c, 0, A64_X1, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
            a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_mov_rr(c, 0, A64_X0, A64_X0);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
            a64_b_lbl(c, inl_gl_done);

            if (inl_ta_armed) {
                tb_bind_label(c, inl_ta_lbl);
                a64_sub_ri(c, 0, A64_X12, A64_X11, JS_CLASS_UINT8C_ARRAY);
                a64_cmp_ri(c, 0, A64_X12, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
                a64_b_cond_lbl(c, A64_CC_HI, inl_abort_lbl);
                a64_ldr64(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, shape));
                a64_cbz_lbl(c, 1, A64_X13, inl_abort_lbl);
                a64_ldr32(c, A64_X12, A64_X13, (int64_t)offsetof(JSShape, prop_count));
                a64_cbnz_lbl(c, 0, A64_X12, inl_abort_lbl);
                a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)&cu->ctx->rt->property_ic_epoch);
                a64_ldr64(c, A64_X14, A64_X14, 0);
                a64_mov_ri64(c, A64_X15, cu->jrt->ta_proto_epoch);
                a64_cmp_rr(c, 1, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_ldr64(c, A64_X14, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
                a64_add_ext64(c, A64_X14, A64_X14, A64_X11, 4);
                a64_ldr64(c, A64_X14, A64_X14, 0);
                a64_cbz_lbl(c, 1, A64_X14, inl_abort_lbl);
                a64_ldr64(c, A64_X15, A64_X13, (int64_t)offsetof(JSShape, proto));
                a64_cmp_rr(c, 1, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
                a64_cbz_lbl(c, 1, A64_X14, inl_abort_lbl);
                a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSTypedArray, track_rab));
                a64_cbnz_lbl(c, 0, A64_X15, inl_abort_lbl);
                a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSTypedArray, buffer));
                a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, u.array_buffer));
                a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSArrayBuffer, detached));
                a64_cbnz_lbl(c, 0, A64_X15, inl_abort_lbl);
                a64_ldr32(c, A64_X15, A64_X14, (int64_t)offsetof(JSArrayBuffer, max_byte_length));
                a64_cmp_ri(c, 0, A64_X15, 0);
                a64_b_cond_lbl(c, A64_CC_GE, inl_abort_lbl);
                a64_ldr32(c, A64_X0, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
                a64_cmp_ri(c, 0, A64_X0, 0);
                a64_b_cond_lbl(c, A64_CC_LT, inl_abort_lbl);
                a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
                a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
                a64_b_lbl(c, inl_gl_done);
            }

            tb_bind_label(c, inl_str_lbl);
            a64_add_ri(c, 0, A64_X10, A64_X9, 7); /* JS_TAG_STRING(-7) / JS_TAG_STRING_ROPE(-6) */
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_HI, inl_abort_lbl);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X10, A64_X10, 1);
            a64_str32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_ldr32(c, A64_X0, A64_X8, 0);
            a64_ubfm(c, 0, A64_X0, A64_X0, 0, 30);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
            tb_bind_label(c, inl_gl_done);
            break;
        }
        case OP_get_array_el: {
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
            int32_t ge_ta = tb_new_label(c), ge_i32 = tb_new_label(c), ge_u8 = tb_new_label(c),
                    ge_commit = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X9, A64_X11, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_cbnz_lbl(c, 0, A64_X11, inl_abort_lbl);
            a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_ldr32(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, A64_X9, A64_X13);
            a64_b_cond_lbl(c, A64_CC_HS, inl_abort_lbl);
            a64_uxtw(c, A64_X9, A64_X9);
            int32_t ge_fast_i = tb_new_label(c);
            a64_ldrh(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X13, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_EQ, ge_fast_i);
            a64_cmp_ri(c, 0, A64_X13, JS_CLASS_ARGUMENTS);
            a64_b_cond_lbl(c, A64_CC_NE, ge_ta);
            tb_bind_label(c, ge_fast_i);
            a64_ldrb(c, A64_X14, A64_X8, (int64_t)fa_o);
            a64_mov_ri32(c, A64_X15, fa_m);
            a64_tst_rr(c, 0, A64_X14, A64_X15);
            a64_b_cond_lbl(c, A64_CC_EQ, inl_abort_lbl);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X14);
            a64_b_lbl(c, ge_commit);

            tb_bind_label(c, ge_ta);
            a64_sub_ri(c, 0, A64_X14, A64_X13, JS_CLASS_UINT8C_ARRAY);
            a64_cmp_ri(c, 0, A64_X14, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
            a64_b_cond_lbl(c, A64_CC_HI, inl_abort_lbl);
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
            a64_cbz_lbl(c, 1, A64_X14, inl_abort_lbl);
            a64_ldrb(c, A64_X15, A64_X14, (int64_t)offsetof(JSTypedArray, track_rab));
            a64_cbnz_lbl(c, 0, A64_X15, inl_abort_lbl);
            {
                int32_t ge_f32_i = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X13, JS_CLASS_FLOAT64_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_f32_i);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
                a64_ldr64(c, A64_X0, A64_X10, 0);
                a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                a64_b_lbl(c, ge_commit);
                tb_bind_label(c, ge_f32_i);
                a64_cmp_ri(c, 0, A64_X13, JS_CLASS_FLOAT32_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_i32);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                a64_fldr32(c, A64_D0, A64_X10, 0);
                a64_fcvt_ds(c, A64_D0, A64_D0);
                a64_fmov_xd(c, A64_X0, A64_D0);
                a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                a64_b_lbl(c, ge_commit);
            }

            tb_bind_label(c, ge_i32);
            a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT32_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, ge_u8);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int32_ptr));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
            a64_ldr32(c, A64_X0, A64_X10, 0);
            a64_movz(c, 1, A64_X1, 0, 0);
            a64_b_lbl(c, ge_commit);

            tb_bind_label(c, ge_u8);
            {
                int32_t u8_ok = tb_new_label(c), ge_u32 = tb_new_label(c);
                int32_t u32_f64 = tb_new_label(c), ge_i8 = tb_new_label(c);
                int32_t ge_u16 = tb_new_label(c), ge_i16 = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, u8_ok);
                a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT8C_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_u32);
                tb_bind_label(c, u8_ok);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_ldrb(c, A64_X0, A64_X10, 0);
                a64_movz(c, 1, A64_X1, 0, 0);
                a64_b_lbl(c, ge_commit);
                tb_bind_label(c, ge_u32);
                a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT32_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_i8);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint32_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                a64_ldr32(c, A64_X0, A64_X10, 0);
                a64_cmp_ri(c, 0, A64_X0, 0);
                a64_b_cond_lbl(c, A64_CC_LT, u32_f64);
                a64_movz(c, 1, A64_X1, 0, 0);
                a64_b_lbl(c, ge_commit);
                tb_bind_label(c, u32_f64);
                a64_scvtf_dx64(c, A64_D0, A64_X0);
                a64_fmov_xd(c, A64_X0, A64_D0);
                a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                a64_b_lbl(c, ge_commit);
                tb_bind_label(c, ge_i8);
                a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_u16);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_ldrb(c, A64_X0, A64_X10, 0);
                a64_sxtb(c, 0, A64_X0, A64_X0);
                a64_movz(c, 1, A64_X1, 0, 0);
                a64_b_lbl(c, ge_commit);
                tb_bind_label(c, ge_u16);
                a64_cmp_ri(c, 0, A64_X13, JS_CLASS_UINT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_i16);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                a64_ldrh(c, A64_X0, A64_X10, 0);
                a64_movz(c, 1, A64_X1, 0, 0);
                a64_b_lbl(c, ge_commit);
                tb_bind_label(c, ge_i16);
                a64_cmp_ri(c, 0, A64_X13, JS_CLASS_INT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int16_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                a64_ldrh(c, A64_X0, A64_X10, 0);
                a64_sbfm(c, 0, A64_X0, A64_X0, 0, 15);
                a64_movz(c, 1, A64_X1, 0, 0);
            }

            tb_bind_label(c, ge_commit);
            a64_ldr32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
            a64_str32(c, A64_X12, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }

#ifdef QJS_PROPERTY_IC
        case OP_get_field: {
            JSPropertyICSite *gs = tc_compile_ic_site(ctx, cb, cbc + p);
            int32_t way_hit = tb_new_label(c), gf_proto = tb_new_label(c),
                    gf_commit = tb_new_label(c);
            int32_t sec_lp = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)gs);
            a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.shape));
            a64_cmp_rr(c, 1, A64_X10, A64_X12);
            a64_b_cond_lbl(c, A64_CC_EQ, way_hit);
            /* Polymorphic secondary[0..min(count-1, 4)] lookup before aborting */
            a64_ldrb(c, A64_X13, A64_X11, (int64_t)offsetof(JSPropertyICSite, count));
            a64_subs_ri32(c, A64_X13, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_mov_ri32(c, A64_X14, 4);
            a64_cmp_ri(c, 0, A64_X13, 4);
            a64_csel(c, 0, A64_X13, A64_X14, A64_X13, A64_CC_HI);
            a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSPropertyICSite, secondary));
            a64_cbz_lbl(c, 1, A64_X11, inl_abort_lbl);
            tb_bind_label(c, sec_lp);
            a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICWay, shape));
            a64_cmp_rr(c, 1, A64_X10, A64_X12);
            a64_b_cond_lbl(c, A64_CC_EQ, way_hit);
            a64_add_ri(c, 1, A64_X11, A64_X11, (int64_t)sizeof(JSPropertyICWay));
            a64_subs_ri32(c, A64_X13, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_NE, sec_lp);
            a64_b_lbl(c, inl_abort_lbl);

            tb_bind_label(c, way_hit);
            a64_ldr32(c, A64_X13, A64_X11, (int64_t)offsetof(JSPropertyICWay, kind));
            a64_cmp_ri(c, 0, A64_X13, JS_IC_OWN);
            a64_b_cond_lbl(c, A64_CC_NE, gf_proto);
            a64_ldr32(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICWay, slot));
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
            a64_b_lbl(c, gf_commit);

            tb_bind_label(c, gf_proto);
            {
                size_t exo_o = tjit_bf_layout()->obj_exotic_off;
                uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
                int32_t exo_ok = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X13, JS_IC_PROTO);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_ldrb(c, A64_X14, A64_X8, (int64_t)exo_o);
                a64_mov_ri32(c, A64_X15, exo_m);
                a64_tst_rr(c, 0, A64_X14, A64_X15);
                if (!__JS_AtomIsTaggedInt((JSAtom)get_u32(cbc + p + 1))) {
                    a64_b_cond_lbl(c, A64_CC_EQ, exo_ok);
                    a64_ldrh(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, class_id));
                    a64_cmp_ri(c, 0, A64_X14, JS_CLASS_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                    tb_bind_label(c, exo_ok);
                } else {
                    a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                }
                a64_ldr64(c, A64_X14, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSRuntime, property_ic_epoch));
                a64_cbz_lbl(c, 1, A64_X14, inl_abort_lbl);
                a64_ldr64(c, A64_X15, A64_X11, (int64_t)offsetof(JSPropertyICWay, epoch));
                a64_cmp_rr(c, 1, A64_X14, A64_X15);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(JSPropertyICWay, holder));
                a64_cbz_lbl(c, 1, A64_X14, inl_abort_lbl);
                a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, prop));
                a64_ldr32(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICWay, slot));
                a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
            }

            tb_bind_label(c, gf_commit);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X15);
            a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
            a64_str32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            break;
        }
        case OP_put_field: {
            JSPropertyICSite *ps = tc_compile_ic_site(ctx, cb, cbc + p);
            int32_t old_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
            a64_cmn_ri(c, 0, A64_X9, 1);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_ldr32(c, A64_X10, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X10, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
            a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)ps);
            a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.shape));
            a64_cmp_rr(c, 1, A64_X10, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_ldr32(c, A64_X13, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.kind));
            a64_cmp_ri(c, 0, A64_X13, JS_IC_REPLACE);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_ldr32(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.slot));
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
            a64_ldp_jsval(c, A64_X10, A64_X11, A64_X14, 0);
            a64_cmn_ri(c, 0, A64_X11, 9);
            a64_b_cond_lbl(c, A64_CC_LO, old_ok);
            a64_cmp_rr(c, 1, A64_X10, A64_X8);
            a64_b_cond_lbl(c, A64_CC_EQ, inl_abort_lbl);
            a64_ldr32(c, A64_X15, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X15, 1);
            a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
            a64_sub_ri(c, 0, A64_X15, A64_X15, 1);
            a64_str32(c, A64_X15, A64_X10, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, old_ok);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
            a64_ldr32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X9, A64_X9, 1);
            a64_str32(c, A64_X9, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            break;
        }
#endif

        case OP_return:
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_SP, A64_T2_INL_RES_OFF);
            a64_b_lbl(c, inl_ret_lbl);
            break;
        case OP_return_undef:
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X1, A64_SP, A64_T2_INL_RES_OFF);
            a64_b_lbl(c, inl_ret_lbl);
            break;
        default:
        a64_inl_abort_op:
            a64_b_lbl(c, inl_abort_lbl);
            break;
        }
        p += (uint32_t)sz;
    }
}

static void a64_t2_emit_inlined_leaf_body(A64T2Ctx *cu, JSFunctionBytecode *cb, JSVarRef **cb_vrefs,
                                          uint32_t caller_pop_slots, int fuse_drop,
                                          int32_t abort_target_lbl, int32_t done_lbl)
{
    TJitBuf *c = &cu->code;
    uint32_t vc = (uint32_t)cb->var_count;
    int32_t inl_ret_lbl = tb_new_label(c);
    int32_t inl_abort_lbl = tb_new_label(c);

    /* Initialize inl_var_buf[0 .. vc-1] to JS_UNDEFINED and point X21 at inl_stk_buf */
    if (vc > 0) {
        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
        for (uint32_t k = 0; k < vc; k++)
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, A64_T2_INL_VAR_OFF + (int32_t)(k * 16u));
    }
    a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, A64_T2_INL_STK_OFF);

    uint32_t fwd_gf2_pc = 0, fwd_argc = 0;
    uint8_t fwd_arg_idx[2] = {0, 0};
    JSFunctionBytecode *fwd_m_cb = NULL;
    if (vc == 0 && a64_t2_match_fwd_tail_method(cu->ctx, cu->b, cb, &fwd_gf2_pc, &fwd_argc,
                                                fwd_arg_idx, &fwd_m_cb)) {
#ifdef QJS_PROPERTY_IC
        /* Emit wrapper prefix [0 .. fwd_gf2_pc), leaving owned receiver at [X21 - 16] */
        a64_t2_emit_inlined_ops(cu, cb, cb_vrefs, caller_pop_slots, fwd_gf2_pc, inl_ret_lbl,
                                inl_abort_lbl);
        /* Resolve method via OP_get_field2 PIC (leaving owned receiver on inline stack!) */
        JSPropertyICSite *gs = tc_compile_ic_site(cu->ctx, cb, cb->byte_code_buf + fwd_gf2_pc);
        int32_t way_hit = tb_new_label(c), gf_proto = tb_new_label(c), gf_got = tb_new_label(c);
        int32_t sec_lp = tb_new_label(c);
        a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
        a64_cmn_ri(c, 0, A64_X9, 1);
        a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
        a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)gs);
        a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICSite, primary.shape));
        a64_cmp_rr(c, 1, A64_X10, A64_X12);
        a64_b_cond_lbl(c, A64_CC_EQ, way_hit);
        a64_ldrb(c, A64_X13, A64_X11, (int64_t)offsetof(JSPropertyICSite, count));
        a64_subs_ri32(c, A64_X13, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_LE, inl_abort_lbl);
        a64_mov_ri32(c, A64_X14, 4);
        a64_cmp_ri(c, 0, A64_X13, 4);
        a64_csel(c, 0, A64_X13, A64_X14, A64_X13, A64_CC_HI);
        a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSPropertyICSite, secondary));
        a64_cbz_lbl(c, 1, A64_X11, inl_abort_lbl);
        tb_bind_label(c, sec_lp);
        a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICWay, shape));
        a64_cmp_rr(c, 1, A64_X10, A64_X12);
        a64_b_cond_lbl(c, A64_CC_EQ, way_hit);
        a64_add_ri(c, 1, A64_X11, A64_X11, (int64_t)sizeof(JSPropertyICWay));
        a64_subs_ri32(c, A64_X13, A64_X13, 1);
        a64_b_cond_lbl(c, A64_CC_NE, sec_lp);
        a64_b_lbl(c, inl_abort_lbl);

        tb_bind_label(c, way_hit);
        a64_ldr32(c, A64_X13, A64_X11, (int64_t)offsetof(JSPropertyICWay, kind));
        a64_cmp_ri(c, 0, A64_X13, JS_IC_OWN);
        a64_b_cond_lbl(c, A64_CC_NE, gf_proto);
        a64_ldr32(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICWay, slot));
        a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
        a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
        a64_b_lbl(c, gf_got);

        tb_bind_label(c, gf_proto);
        {
            size_t exo_o = tjit_bf_layout()->obj_exotic_off;
            uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
            int32_t exo_ok = tb_new_label(c);
            a64_cmp_ri(c, 0, A64_X13, JS_IC_PROTO);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_ldrb(c, A64_X14, A64_X8, (int64_t)exo_o);
            a64_mov_ri32(c, A64_X15, exo_m);
            a64_tst_rr(c, 0, A64_X14, A64_X15);
            if (!__JS_AtomIsTaggedInt((JSAtom)get_u32(cb->byte_code_buf + fwd_gf2_pc + 1))) {
                a64_b_cond_lbl(c, A64_CC_EQ, exo_ok);
                a64_ldrh(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X14, JS_CLASS_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
                tb_bind_label(c, exo_ok);
            } else {
                a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            }
            a64_ldr64(c, A64_X14, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSRuntime, property_ic_epoch));
            a64_cbz_lbl(c, 1, A64_X14, inl_abort_lbl);
            a64_ldr64(c, A64_X15, A64_X11, (int64_t)offsetof(JSPropertyICWay, epoch));
            a64_cmp_rr(c, 1, A64_X14, A64_X15);
            a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
            a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(JSPropertyICWay, holder));
            a64_cbz_lbl(c, 1, A64_X14, inl_abort_lbl);
            a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, prop));
            a64_ldr32(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyICWay, slot));
            a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
        }

        tb_bind_label(c, gf_got);
        /* Verify method object is JS_CLASS_BYTECODE_FUNCTION targeting fwd_m_cb */
        a64_cmn_ri(c, 0, A64_X1, 1);
        a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
        a64_ldrh(c, A64_X12, A64_X0, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X12, JS_CLASS_BYTECODE_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);
        a64_ldr64(c, A64_X12, A64_X0, (int64_t)offsetof(JSObject, u.func.function_bytecode));
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)fwd_m_cb);
        a64_cmp_rr(c, 1, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, inl_abort_lbl);

        /* Rebind INL_THIS_OFF to borrowed receiver (owned copy stays on INL_STK_OFF for free!) */
        a64_stp_jsval(c, A64_X8, A64_X9, A64_SP, A64_T2_INL_THIS_OFF);
        /* Rebind INL_ARG_OFF[0..m_ac-1] from wrapper's borrowed args (0..2 args, via X0..X3) */
        if (fwd_argc >= 1u)
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP,
                          A64_T2_INL_ARG_OFF + (int32_t)(fwd_arg_idx[0] * 16u));
        if (fwd_argc >= 2u)
            a64_ldp_jsval(c, A64_X10, A64_X11, A64_SP,
                          A64_T2_INL_ARG_OFF + (int32_t)(fwd_arg_idx[1] * 16u));
        uint32_t m_ac = (uint32_t)fwd_m_cb->arg_count;
        a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
        for (uint32_t ai = 0; ai < m_ac; ai++) {
            int32_t aoff = A64_T2_INL_ARG_OFF + (int32_t)(ai * 16u);
            if (ai == 0 && fwd_argc >= 1u)
                a64_stp_jsval(c, A64_X0, A64_X1, A64_SP, aoff);
            else if (ai == 1 && fwd_argc >= 2u)
                a64_stp_jsval(c, A64_X10, A64_X11, A64_SP, aoff);
            else
                a64_stp_jsval(c, A64_XZR, A64_X14, A64_SP, aoff);
        }
        /* Emit inner leaf callee body directly! */
        a64_t2_emit_inlined_ops(cu, fwd_m_cb, NULL, caller_pop_slots,
                                (uint32_t)fwd_m_cb->byte_code_len, inl_ret_lbl, inl_abort_lbl);
#endif
    } else {
        a64_t2_emit_inlined_ops(cu, cb, cb_vrefs, caller_pop_slots, (uint32_t)cb->byte_code_len,
                                inl_ret_lbl, inl_abort_lbl);
    }

    /* Normal Inline Return Epilogue */
    tb_bind_label(c, inl_ret_lbl);
    a64_add_ri(c, 1, A64_X12, A64_SP, A64_T2_INL_STK_OFF);
    a64_sub_rr(c, 1, A64_X13, A64_TJIT_SP, A64_X12);
    a64_lsr_ri(c, 1, A64_X13, A64_X13, 4);
    a64_t2_emit_inl_free_range(c, cu->jrt, A64_X12, A64_X13);
    if (vc > 0) {
        a64_add_ri(c, 1, A64_X12, A64_SP, A64_T2_INL_VAR_OFF);
        a64_mov_ri32(c, A64_X13, (int32_t)vc);
        a64_t2_emit_inl_free_range(c, cu->jrt, A64_X12, A64_X13);
    }
    a64_ldr64(c, A64_TJIT_SP, A64_SP, A64_T2_INL_SAVED_SP);
    if (caller_pop_slots > 0) {
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, (int64_t)(caller_pop_slots * 16u));
        a64_mov_rr(c, 1, A64_X12, A64_TJIT_SP);
        a64_mov_ri32(c, A64_X13, (int32_t)caller_pop_slots);
        a64_t2_emit_inl_free_range(c, cu->jrt, A64_X12, A64_X13);
    }
    if (fuse_drop) {
        a64_add_ri(c, 1, A64_X12, A64_SP, A64_T2_INL_RES_OFF);
        a64_mov_ri32(c, A64_X13, 1);
        a64_t2_emit_inl_free_range(c, cu->jrt, A64_X12, A64_X13);
    } else {
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_SP, A64_T2_INL_RES_OFF);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    }
    a64_b_lbl(c, done_lbl);

    /* Lossless Pre-Commit Rollback -> restores caller X21 and delegates to full direct_call_stub / IC */
    tb_bind_label(c, inl_abort_lbl);
    a64_add_ri(c, 1, A64_X12, A64_SP, A64_T2_INL_STK_OFF);
    a64_sub_rr(c, 1, A64_X13, A64_TJIT_SP, A64_X12);
    a64_lsr_ri(c, 1, A64_X13, A64_X13, 4);
    a64_t2_emit_inl_free_range(c, cu->jrt, A64_X12, A64_X13);
    if (vc > 0) {
        a64_add_ri(c, 1, A64_X12, A64_SP, A64_T2_INL_VAR_OFF);
        a64_mov_ri32(c, A64_X13, (int32_t)vc);
        a64_t2_emit_inl_free_range(c, cu->jrt, A64_X12, A64_X13);
    }
    a64_ldr64(c, A64_TJIT_SP, A64_SP, A64_T2_INL_SAVED_SP);
    a64_b_lbl(c, abort_target_lbl);
}

/* Lookup warmed Tier-1 TJitCallICSite for a caller bytecode offset pos */
static TJitCallICSite *a64_t2_find_prev_call_ic(const A64T2Ctx *cu, uint32_t pos)
{
    if (cu->prev_jc && cu->prev_jc->call_ic_cnt > 0 && cu->jrt->call_ic_pool) {
        TJitCallICSite *pool = (TJitCallICSite *)cu->jrt->call_ic_pool;
        for (uint32_t ci = 0; ci < cu->prev_jc->call_ic_cnt; ci++) {
            if (pool[cu->prev_jc->call_ic_base + ci].pc_off == pos)
                return &pool[cu->prev_jc->call_ic_base + ci];
        }
    }
    return NULL;
}

static int a64_t2_will_inline_call_site(const A64T2Ctx *cu, uint32_t pos, uint32_t argc,
                                        int is_method)
{
    if (!cu->has_inline_sites)
        return 0;
    const TJitCallICSite *cic = a64_t2_find_prev_call_ic(cu, pos);
    if (!cic || cic->megamorphic || cic->count == 0 || cic->count > 4 || argc > 6u)
        return 0;
    if (cic->epoch != cu->jrt->bc_free_epoch)
        return 0;
    for (uint32_t wi = 0; wi < cic->count; wi++) {
        JSFunctionBytecode *cb = tjit_cic_target_bc(cic->targets[wi]);
        JSVarRef **cvr = is_method ? NULL : a64_t2_resolve_callee_vrefs(cu, pos, cb);
        if (!a64_t2_is_inlineable_leaf_callee(cu->ctx, cu->b, cb, cvr, is_method))
            return 0;
    }
    return 1;
}

/* Classify whether opcode at p is a single-value pure borrowable push across a subsequent call */
static int a64_t2_is_borrowable_push_op(const A64T2Ctx *cu, uint32_t p)
{
    const uint8_t *bc = cu->bc;
    const JSFunctionBytecode *b = cu->b;
    int op = bc[p];
    if ((op >= OP_push_minus1 && op <= OP_push_7) || op == OP_push_i8 || op == OP_push_i16 ||
        op == OP_push_i32 || op == OP_push_false || op == OP_push_true || op == OP_undefined ||
        op == OP_null || op == OP_push_empty_string)
        return 1;
    if (op == OP_push_this)
        return b->is_strict_mode ? 1 : 0;
    if (op == OP_push_const8 || op == OP_push_const) {
        uint32_t cidx = (op == OP_push_const8) ? bc[p + 1] : get_u32(bc + p + 1);
        if (!b->cpool || cidx >= (uint32_t)b->cpool_count)
            return 0;
        int32_t ctg = JS_VALUE_GET_TAG(b->cpool[cidx]);
        return (ctg != JS_TAG_FUNCTION_BYTECODE && ctg != JS_TAG_MODULE);
    }
    if ((op >= OP_get_var_ref0 && op <= OP_get_var_ref3) || op == OP_get_var_ref ||
        op == OP_get_var_ref_check) {
        uint32_t vidx = (op == OP_get_var_ref || op == OP_get_var_ref_check)
                            ? get_u16(bc + p + 1)
                            : (uint32_t)(op - OP_get_var_ref0);
        if (b->closure_var && vidx < (uint32_t)b->closure_var_count &&
            b->closure_var[vidx].is_const)
            return 1;
        return 0;
    }
    int sk_k = 0, sk_a = 0;
    uint32_t sk_i = 0;
    if (a64_t2_decode_slot_op(bc, p, &sk_k, &sk_a, &sk_i) && sk_k == 0 && op != OP_get_loc0_loc1) {
        if (!b->vardefs && cu->has_fclosure)
            return 0;
        if (sk_a) {
            if (cu->has_mapped_args || cu->has_op_rest || sk_i >= (uint32_t)b->arg_count)
                return 0;
            if (sk_i < 64u ? ((cu->aliased_arg_mask >> sk_i) & 1u) : cu->has_high_arg_alias)
                return 0;
            if (b->vardefs && b->vardefs[sk_i].is_captured)
                return 0;
            return 1;
        } else {
            if (sk_i >= (uint32_t)b->var_count)
                return 0;
            if (sk_i < 64u ? ((cu->aliased_loc_mask >> sk_i) & 1u) : cu->has_high_loc_alias)
                return 0;
            if (b->vardefs && b->vardefs[b->arg_count + sk_i].is_captured)
                return 0;
            return 1;
        }
    }
    return 0;
}

/* Pre-scan contiguous boundary-free pure-push sequences immediately preceding non-inlined calls */
static void a64_t2_prescan_call_borrows(A64T2Ctx *cu)
{
    const JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    cu->borrow_push_pcs = (uint8_t *)calloc(bc_len, 1);
    cu->borrow_call_modes = (uint8_t *)calloc(bc_len, 1);
    if (!cu->borrow_push_pcs || !cu->borrow_call_modes)
        return;

    uint32_t run_pcs[16];
    uint32_t run_len = 0;

    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            break;
        if ((cu->boundaries[p >> 3] & (1u << (p & 7u))) || cu->pc_labels[p] >= 0)
            run_len = 0;

        if ((op >= OP_call0 && op <= OP_call3) || op == OP_call || op == OP_call_method ||
            op == OP_tail_call || op == OP_tail_call_method) {
            int is_m = (op == OP_call_method || op == OP_tail_call_method);
            uint32_t argc = (op >= OP_call0 && op <= OP_call3) ? (uint32_t)(op - OP_call0)
                                                               : get_u16(bc + p + 1);
            int site_bor_ok = 1;
            if (site_bor_ok && argc <= 8u && run_len >= argc) {
                const TJitCallICSite *bcic = a64_t2_find_prev_call_ic(cu, p);
                if (bcic && bcic->epoch == cu->jrt->bc_free_epoch && bcic->count >= 1u) {
                    for (uint32_t tk = 0; tk < bcic->count; tk++) {
                        JSFunctionBytecode *tcb = tjit_cic_target_bc(bcic->targets[tk]);
                        if (tcb && (!tcb->tjit_code || tcb->tjit_code->disabled ||
                                    !(tcb->tjit_code->flags & TJIT_FLAG_BORROW_DCS))) {
                            site_bor_ok = 0;
                            break;
                        }
                    }
                }
            }
            if (site_bor_ok && argc <= 8u && run_len >= argc &&
                !a64_t2_will_inline_call_site(cu, p, argc, is_m)) {
                uint8_t mode = (uint8_t)(is_m ? 1u : 0u);
                uint32_t mark_cnt = 0;
                if (argc > 0) {
                    mode |= 2u; /* BORROW_ARGV */
                    mark_cnt = argc;
                }
                if (run_len >= argc + 1u) {
                    mode |= (2u | 4u); /* BORROW_ARGV | BORROW_FUNC */
                    mark_cnt = argc + 1u;
                    if (is_m && run_len >= argc + 2u) {
                        mode |= 8u; /* BORROW_THIS */
                        mark_cnt = argc + 2u;
                    }
                }
                if (mode > (uint8_t)(is_m ? 1u : 0u)) {
                    cu->borrow_call_modes[p] = mode;
                    for (uint32_t k = 0; k < mark_cnt; k++)
                        cu->borrow_push_pcs[run_pcs[run_len - 1u - k]] = 1u;
                }
            }
            run_len = 0;
        } else if (a64_t2_is_borrowable_push_op(cu, p)) {
            if (run_len < 16u) {
                run_pcs[run_len++] = p;
            } else {
                memmove(&run_pcs[0], &run_pcs[1], 15u * sizeof(uint32_t));
                run_pcs[15] = p;
            }
        } else {
            run_len = 0;
        }
        p += (uint32_t)sz;
    }
    /* Pre-scan self-recursive call sites & allocate direct self_fast_entry_lbl before Pass-1 */
    cu->fast_ret_dispatch_lbl = tb_new_label(&cu->code);
    cu->self_fast_entry_lbl = -1;
    cu->self_tco_lbl = -1;
    cu->thin_mat_lbl = -1;
    if (cu->has_js_call && !cu->uses_this && !cu->has_arg_mut && !cu->has_fclosure &&
        !cu->has_special_obj && cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0 &&
        b->arg_count <= 4 && b->var_count <= 8 && b->stack_size <= 16 &&
        tjit_a64_ensure_direct_call_stub(cu->jrt) != NULL &&
        tjit_a64_ensure_folded_ret_tail_stub(cu->jrt) != NULL &&
        tjit_a64_ensure_folded_shared_epilogue_stub(cu->jrt) != NULL &&
        cu->jrt->dcs_lanes[5] != NULL) {
        int any_inl = 0;
        for (uint32_t p = 0; p < bc_len;) {
            int op = bc[p];
            int sz = tc_opcode_size(op);
            if (sz <= 0 || p + (uint32_t)sz > bc_len)
                break;
            if ((op >= OP_call0 && op <= OP_call3) || op == OP_call || op == OP_call_method ||
                op == OP_tail_call || op == OP_tail_call_method) {
                int is_m = (op == OP_call_method || op == OP_tail_call_method);
                uint32_t argc = (op >= OP_call0 && op <= OP_call3) ? (uint32_t)(op - OP_call0)
                                                                   : get_u16(bc + p + 1);
                if (a64_t2_will_inline_call_site(cu, p, argc, is_m)) {
                    any_inl = 1;
                    break;
                }
            }
            p += (uint32_t)sz;
        }
        if (!any_inl) {
            int all_nb = 0, thin_ok = 0;
            const TJitCallICSite *sc_pool =
                (cu->prev_jc && cu->prev_jc->call_ic_cnt > 0 && cu->jrt->call_ic_pool)
                    ? (const TJitCallICSite *)cu->jrt->call_ic_pool
                    : NULL;
            uint8_t *sp_bits = (uint8_t *)calloc((bc_len + 7u) >> 3, 1);
            uint8_t *sc_modes = (uint8_t *)calloc(bc_len, 1);
            uint32_t n_sc = tjit_prescan_self_call_sites(
                b, bc, bc_len, cu->boundaries, cu->pc_labels, sc_pool, cu->prev_jc,
                cu->jrt->bc_free_epoch, NULL, sp_bits, sc_modes, &all_nb, &thin_ok);
            if (n_sc > 0u && all_nb && sp_bits && sc_modes) {
                if (cu->borrow_push_pcs) {
                    for (uint32_t p = 0; p < bc_len; p++) {
                        if ((sp_bits[p >> 3] >> (p & 7u)) & 1u)
                            cu->borrow_push_pcs[p] = 0u;
                    }
                }
                cu->self_push_pcs = sp_bits;
                cu->self_call_modes = sc_modes;
                cu->has_self_fast_entry = 1;
                cu->use_thin_self_st = thin_ok ? 1 : 0;
                cu->self_fast_entry_lbl = tb_new_label(&cu->code);
                if (b->var_count == 0 && cu->loop_cnt == 0)
                    cu->self_tco_lbl = tb_new_label(&cu->code);
                if (cu->use_thin_self_st)
                    cu->thin_mat_lbl = tb_new_label(&cu->code);
            } else {
                free(sp_bits);
                free(sc_modes);
            }
        }
    }
}

static inline int a64_t2_is_self_callee_push_pc(const A64T2Ctx *cu, uint32_t pos)
{
    return cu->self_push_pcs != NULL && ((cu->self_push_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
}

static inline void a64_t2_emit_self_callee_push_x0_x1(A64T2Ctx *cu)
{
    TJitBuf *c = &cu->code;
    int32_t not_self = tb_new_label(c), push_done = tb_new_label(c);
    a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
    a64_b_cond_lbl(c, A64_CC_NE, not_self);
    a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, func_obj));
    a64_cmp_rr(c, 1, A64_X0, A64_X8);
    a64_b_cond_lbl(c, A64_CC_NE, not_self);
    a64_mov_ri32(c, A64_X8, TJIT_TAG_BORROWED_SELF);
    a64_stp_jsval(c, A64_X0, A64_X8, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_b_lbl(c, push_done);
    tb_bind_label(c, not_self);
    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    tb_bind_label(c, push_done);
}

typedef struct A64T2PolyCallWay {
    uint8_t is_cfunc;
    uint8_t use_direct_ptr;
    uint8_t dcs_lane;
    JSFunctionBytecode *cb;
    uint8_t *js_target;
    uint64_t raw_cfunc;
    const TJitCFuncDispSlot *cslot;
} A64T2PolyCallWay;

/* Emit Tier-2 1..4-Way JS + Tagged-CFunc Call IC + Dynamic 2-Way Call Site (`TJitT2DynCallSite`) */
static int a64_t2_try_emit_poly_call_ic(A64T2Ctx *cu, uint32_t pos, const TJitCallICSite *cic,
                                        uint32_t argc, int call_mode, int32_t fallback_lbl,
                                        int32_t done_lbl)
{
    TJitRuntime *jrt = cu->jrt;
    if (argc > 8u || !jrt || !tjit_a64_ensure_light_call_stub(jrt))
        return 0;

    A64T2PolyCallWay ways[4];
    uint32_t n_js = 0, n_cf = 0, n_ways = 0;

    if (cic && !cic->megamorphic && cic->count >= 1u && cic->count <= 4u &&
        cic->epoch == jrt->bc_free_epoch) {
        uint32_t ord[4] = {0, 1, 2, 3};
        for (uint32_t i = 0; i + 1u < cic->count; i++) {
            for (uint32_t j = i + 1u; j < cic->count; j++) {
                if (cic->hits[ord[j]] > cic->hits[ord[i]]) {
                    uint32_t t = ord[i];
                    ord[i] = ord[j];
                    ord[j] = t;
                }
            }
        }
        for (uint32_t a = 0; a < cic->count; a++) {
            JSFunctionBytecode *raw_t = cic->targets[ord[a]];
            if (tjit_cic_target_is_cfunc(raw_t)) {
                uint64_t cf = tjit_cic_target_cfunc(raw_t);
                const TJitCFuncDispSlot *cslot = tjit_lookup_dcs_cfunc_slot(jrt, cf);
                if (cslot && cslot->target) {
                    ways[n_ways].is_cfunc = 1;
                    ways[n_ways].use_direct_ptr = 0;
                    ways[n_ways].dcs_lane = 0;
                    ways[n_ways].cb = NULL;
                    ways[n_ways].js_target = NULL;
                    ways[n_ways].raw_cfunc = cf;
                    ways[n_ways].cslot = cslot;
                    n_ways++;
                    n_cf++;
                } else if (jrt->dcs_cf_reentrant_c != NULL) {
                    ways[n_ways].is_cfunc = 2;
                    ways[n_ways].use_direct_ptr = 0;
                    ways[n_ways].dcs_lane = 0;
                    ways[n_ways].cb = NULL;
                    ways[n_ways].js_target = NULL;
                    ways[n_ways].raw_cfunc = cf;
                    ways[n_ways].cslot = NULL;
                    n_ways++;
                    n_cf++;
                }
                continue;
            }
            JSFunctionBytecode *wcb = tjit_cic_target_bc(raw_t);
            if (!wcb || wcb->realm != cu->ctx || !wcb->tjit_code || wcb->tjit_code->disabled)
                continue;
            TJitCode *wjc = wcb->tjit_code;
            int need_bmat = (call_mode > 1 && !(wjc->flags & TJIT_FLAG_BORROW_DCS));
            if (need_bmat && !jrt->dcs_bmat_tramp)
                continue;
            if (need_bmat || wjc->folded_entry_off > 0u || wjc->folded_bkt > 0u ||
                argc >= (uint32_t)wcb->arg_count) {
                ways[n_ways].is_cfunc = 0;
                ways[n_ways].use_direct_ptr = 1;
                ways[n_ways].dcs_lane = 0;
                ways[n_ways].cb = wcb;
                ways[n_ways].js_target = NULL;
                ways[n_ways].raw_cfunc = 0;
                ways[n_ways].cslot = NULL;
                n_ways++;
                n_js++;
                continue;
            }
            int lc = tjit_code_lc_lane_idx(wcb, wjc);
            if (lc < 0)
                continue;
            uint8_t *jtgt = NULL;
            if (lc == 8) {
                jtgt = jrt->light_call_lanes[8];
            } else if ((uint32_t)wcb->arg_count + (uint32_t)wcb->var_count <= 64u) {
                jtgt = jrt->light_call_lanes[7];
            }
            if (!jtgt)
                continue;
            ways[n_ways].is_cfunc = 0;
            ways[n_ways].use_direct_ptr = 0;
            ways[n_ways].dcs_lane = wjc->dcs_lane_idx;
            ways[n_ways].cb = wcb;
            ways[n_ways].js_target = jtgt;
            ways[n_ways].raw_cfunc = 0;
            ways[n_ways].cslot = NULL;
            n_ways++;
            n_js++;
        }
    }

    uint8_t *dyn_stub = tjit_a64_ensure_dyn_call_stub(jrt);
    TJitT2DynCallSite *ds = dyn_stub ? tjit_alloc_dyn_call_site(jrt) : NULL;
    if (n_ways == 0 && !ds)
        return 0;

    TJitBuf *c = &cu->code;
    int32_t bc_miss = ds ? tb_new_label(c) : fallback_lbl;
    int32_t try_cf_lbl = (n_cf > 0 || ds != NULL) ? tb_new_label(c) : fallback_lbl;
    int32_t cf_declined = -1;
    const int64_t de_off = (int64_t)((call_mode > 1) ? offsetof(TJitCode, direct_borrow_entry)
                                                     : offsetof(TJitCode, direct_entry));

    if (argc == 0u)
        a64_mov_rr(c, 1, A64_X9, A64_TJIT_SP);
    else
        a64_sub_ri(c, 1, A64_X9, A64_TJIT_SP, (int64_t)(argc * 16u));

    a64_ldp_jsval(c, A64_X10, A64_X13, A64_X9, -16);
    a64_cmn_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_NE, fallback_lbl);
    a64_ldrh(c, A64_X7, A64_X10, (int64_t)offsetof(JSObject, class_id));

    if (n_js > 0 || ds) {
        a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BYTECODE_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, try_cf_lbl);
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));
        if (n_js > 0) {
            a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
            a64_ldr64(c, A64_X12, A64_X12, 0);
            a64_mov_ri64(c, A64_X13, jrt->bc_free_epoch);
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, bc_miss);
        }
        uint32_t js_seen = 0;
        for (uint32_t wi = 0; wi < n_ways; wi++) {
            if (ways[wi].is_cfunc)
                continue;
            js_seen++;
            int32_t next_js =
                (js_seen < n_js) ? tb_new_label(c) : (ds ? tb_new_label(c) : fallback_lbl);
            a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)ways[wi].cb);
            a64_cmp_rr(c, 1, A64_X11, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, next_js);

            a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
            a64_cbz_lbl(c, 1, A64_X8, fallback_lbl);
            if (ways[wi].use_direct_ptr) {
                a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
                a64_mov_ri32(c, A64_X1, (int32_t)argc);
                a64_mov_ri32(c, A64_X2, call_mode);
                a64_ldr64(c, A64_X15, A64_X8, de_off);
                a64_blr(c, A64_X15);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_b_lbl(c, done_lbl);
            } else {
                a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, tier2_countdown));
                a64_cbnz_lbl(c, 0, A64_X12, fallback_lbl);
                a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, dcs_lane_idx));
                a64_cmp_ri(c, 0, A64_X12, ways[wi].dcs_lane);
                a64_b_cond_lbl(c, A64_CC_NE, fallback_lbl);
                if (call_mode > 1) {
                    a64_ldr32(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, flags));
                    a64_tbz_lbl(c, A64_X12, 20, fallback_lbl);
                }
                a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
                a64_mov_ri32(c, A64_X1, (int32_t)argc);
                a64_mov_ri32(c, A64_X2, call_mode);
                a64_call_stub_ptr(c, jrt, ways[wi].js_target);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_b_lbl(c, done_lbl);
            }
            if (js_seen < n_js || ds)
                tb_bind_label(c, next_js);
        }
        if (ds) {
            int32_t ds_js_chk = tb_new_label(c);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)ds);
            a64_ldr64(c, A64_X13, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
            a64_cmp_rr(c, 1, A64_X11, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, ds_js_chk);
            a64_add_ri(c, 1, A64_X14, A64_X14, (int64_t)sizeof(TJitT2DynCallWay));
            a64_ldr64(c, A64_X13, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
            a64_cmp_rr(c, 1, A64_X11, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, bc_miss);
            tb_bind_label(c, ds_js_chk);
            a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
            a64_ldr64(c, A64_X12, A64_X12, 0);
            a64_ldr64(c, A64_X13, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, epoch));
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, bc_miss);
            a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
            a64_ldr64(c, A64_X13, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, target_jc));
            a64_cmp_rr(c, 1, A64_X8, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, bc_miss);
            a64_ldrb(c, A64_X12, A64_X8, (int64_t)offsetof(TJitCode, disabled));
            a64_cbnz_lbl(c, 0, A64_X12, bc_miss);
            a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
            a64_mov_ri32(c, A64_X1, (int32_t)argc);
            a64_mov_ri32(c, A64_X2, call_mode);
            a64_ldr64(c, A64_X15, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, lane_entry));
            a64_blr(c, A64_X15);
            a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
            a64_b_lbl(c, done_lbl);
        }
    }

    if (n_cf > 0 || ds != NULL) {
        if (n_js > 0 || ds != NULL)
            tb_bind_label(c, try_cf_lbl);
#ifdef QJS_DEBUGGER
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
        a64_cbnz_lbl(c, 1, A64_X12, fallback_lbl);
#endif
        a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, fallback_lbl);
        a64_ldr64(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.realm));
        a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
        a64_b_cond_lbl(c, A64_CC_NE, fallback_lbl);
        if ((call_mode & 4) == 0) {
            a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, fallback_lbl);
        }
        a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.c_function));
        uint32_t cf_seen = 0;
        for (uint32_t wi = 0; wi < n_ways; wi++) {
            if (!ways[wi].is_cfunc)
                continue;
            cf_seen++;
            int32_t next_cf = (cf_seen < n_cf || ds != NULL) ? tb_new_label(c) : fallback_lbl;
            a64_mov_ri64(c, A64_X13, ways[wi].raw_cfunc);
            a64_cmp_rr(c, 1, A64_X11, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, next_cf);
            if (ways[wi].is_cfunc == 2) {
                int32_t gen_ok = tb_new_label(c);
                int32_t gen_fast = -1;
                a64_ldrb(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, u.cfunc.cproto));
                a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic);
                if (jrt->dcs_cf_generic_c) {
                    gen_fast = tb_new_label(c);
                    a64_b_cond_lbl(c, A64_CC_EQ, gen_fast);
                } else {
                    a64_b_cond_lbl(c, A64_CC_EQ, gen_ok);
                }
                a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_generic_magic);
                a64_b_cond_lbl(c, A64_CC_EQ, gen_ok);
                a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f);
                a64_b_cond_lbl(c, A64_CC_EQ, gen_ok);
                a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_f_f_f);
                a64_b_cond_lbl(c, A64_CC_EQ, gen_ok);
                a64_cmp_ri(c, 0, A64_X12, JS_CFUNC_constructor_or_func);
                a64_b_cond_lbl(c, A64_CC_NE, fallback_lbl);
                tb_bind_label(c, gen_ok);
                a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
                a64_mov_ri32(c, A64_X1, (int32_t)argc);
                a64_mov_ri32(c, A64_X2, call_mode);
                a64_mov_ri32(c, A64_X3, (int32_t)pos);
                a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
                a64_call_stub_ptr(c, jrt, jrt->dcs_cf_reentrant_c);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_b_lbl(c, done_lbl);
                if (gen_fast >= 0) {
                    tb_bind_label(c, gen_fast);
                    a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
                    a64_mov_ri32(c, A64_X1, (int32_t)argc);
                    a64_mov_ri32(c, A64_X2, call_mode);
                    a64_mov_ri32(c, A64_X3, (int32_t)pos);
                    a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)tjit_cf_generic_bridge);
                    a64_call_stub_ptr(c, jrt, jrt->dcs_cf_generic_c);
                    a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                    a64_b_lbl(c, done_lbl);
                }
            } else {
                const TJitCFuncDispSlot *cslot = ways[wi].cslot;
                if (cslot->target == jrt->dcs_cf_direct_c && cslot->c_handler != NULL) {
                    if (cf_declined < 0 && jrt->dcs_lanes[5] != NULL)
                        cf_declined = tb_new_label(c);
                    a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
                    a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
                    a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
                    a64_mov_rr(c, 1, A64_X1, A64_X9);
                    a64_mov_ri32(c, A64_X2, (int32_t)argc);
                    a64_mov_ri32(c, A64_X3, call_mode);
                    a64_call_abs(c, (uint64_t)(uintptr_t)cslot->c_handler);
                    a64_cmp_ri(c, 0, A64_X0, 0);
                    a64_b_cond_lbl(c, A64_CC_LT, (cf_declined >= 0) ? cf_declined : fallback_lbl);
                    a64_b_cond_lbl(c, A64_CC_GT, cu->exit_exception_lbl);
                    uint32_t pop_b = argc * 16u + (((call_mode & 1) != 0) ? 16u : 0u);
                    if (pop_b > 0u)
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, (int64_t)pop_b);
                    a64_b_lbl(c, done_lbl);
                } else {
                    a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
                    a64_mov_ri32(c, A64_X1, (int32_t)argc);
                    a64_mov_ri32(c, A64_X2, call_mode);
                    a64_mov_ri32(c, A64_X3, (int32_t)pos);
                    a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)cslot->c_handler);
                    a64_call_stub_ptr(c, jrt, cslot->target);
                    a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                    a64_b_lbl(c, done_lbl);
                }
            }
            tb_bind_label(c, next_cf);
        }
        if (ds != NULL) {
            int32_t ds_cf_chk = tb_new_label(c), ds_cf_asm = tb_new_label(c);
            if (cf_declined < 0 && jrt->dcs_lanes[5] != NULL)
                cf_declined = tb_new_label(c);
            a64_mov_ri32(c, A64_X13, 1);
            a64_orr_rr(c, 1, A64_X12, A64_X11, A64_X13);
            a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)ds);
            a64_ldr64(c, A64_X13, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_EQ, ds_cf_chk);
            a64_add_ri(c, 1, A64_X14, A64_X14, (int64_t)sizeof(TJitT2DynCallWay));
            a64_ldr64(c, A64_X13, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, target_cb));
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, bc_miss);
            tb_bind_label(c, ds_cf_chk);
            a64_ldr64(c, A64_X13, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, epoch));
            a64_cmp_ri(c, 1, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_NE, ds_cf_asm);
            a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
            a64_str64(c, A64_X5, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
            a64_ldr64(c, A64_X15, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, target_jc));
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
            a64_mov_rr(c, 1, A64_X1, A64_X9);
            a64_mov_ri32(c, A64_X2, (int32_t)argc);
            a64_mov_ri32(c, A64_X3, call_mode);
            a64_blr(c, A64_X15);
            a64_cmp_ri(c, 0, A64_X0, 0);
            a64_b_cond_lbl(c, A64_CC_LT, (cf_declined >= 0) ? cf_declined : fallback_lbl);
            a64_b_cond_lbl(c, A64_CC_GT, cu->exit_exception_lbl);
            {
                uint32_t pop_b = argc * 16u + (((call_mode & 1) != 0) ? 16u : 0u);
                if (pop_b > 0u)
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, (int64_t)pop_b);
            }
            a64_b_lbl(c, done_lbl);

            tb_bind_label(c, ds_cf_asm);
            a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
            a64_mov_ri32(c, A64_X1, (int32_t)argc);
            a64_mov_ri32(c, A64_X2, call_mode);
            a64_mov_ri32(c, A64_X3, (int32_t)pos);
            a64_ldr64(c, A64_X15, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, target_jc));
            a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(TJitT2DynCallWay, lane_entry));
            a64_blr(c, A64_X14);
            a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
            a64_b_lbl(c, done_lbl);
        }
    }

    if (ds) {
        tb_bind_label(c, bc_miss);
        a64_mov_ri32(c, A64_X1, (int32_t)argc);
        a64_mov_ri32(c, A64_X2, call_mode);
        a64_mov_ri32(c, A64_X3, (int32_t)pos);
        a64_mov_ri64(c, A64_X4, (uint64_t)(uintptr_t)ds);
        a64_call_stub_ptr(c, jrt, dyn_stub);
        a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
        a64_b_lbl(c, done_lbl);
    }

    if (cf_declined >= 0) {
        tb_bind_label(c, cf_declined);
        a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
        a64_mov_ri32(c, A64_X1, (int32_t)argc);
        a64_mov_ri32(c, A64_X2, call_mode);
        a64_call_stub_ptr(c, jrt, jrt->dcs_lanes[5]);
        a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
        a64_b_lbl(c, done_lbl);
    }
    return 1;
}

/* Try to inline 1..4 warmed polymorphic JS callees from TJitCallICSite */
static int a64_t2_try_emit_inline_call(A64T2Ctx *cu, const TJitCallICSite *cic, uint32_t argc,
                                       int is_method, int32_t fallback_lbl, int32_t done_lbl)
{
    if (!cu->has_inline_sites || !cic || cic->megamorphic || cic->count == 0 || cic->count > 4 ||
        argc > 6u)
        return 0;
    if (cic->epoch != cu->jrt->bc_free_epoch)
        return 0;

    JSFunctionBytecode *ways[4] = {NULL, NULL, NULL, NULL};
    JSVarRef **way_vrefs[4] = {NULL, NULL, NULL, NULL};
    uint32_t hits[4] = {0, 0, 0, 0};
    uint32_t n_ways = 0;
    for (uint32_t wi = 0; wi < cic->count; wi++) {
        JSFunctionBytecode *cb = tjit_cic_target_bc(cic->targets[wi]);
        JSVarRef **cvr = is_method ? NULL : a64_t2_resolve_callee_vrefs(cu, cic->pc_off, cb);
        if (!a64_t2_is_inlineable_leaf_callee(cu->ctx, cu->b, cb, cvr, is_method))
            return 0;
        ways[n_ways] = cb;
        way_vrefs[n_ways] = cvr;
        hits[n_ways] = cic->hits[wi];
        n_ways++;
    }
    for (uint32_t i = 0; i + 1u < n_ways; i++) {
        for (uint32_t j = i + 1u; j < n_ways; j++) {
            if (hits[j] > hits[i]) {
                JSFunctionBytecode *tcb = ways[i];
                ways[i] = ways[j];
                ways[j] = tcb;
                JSVarRef **tvr = way_vrefs[i];
                way_vrefs[i] = way_vrefs[j];
                way_vrefs[j] = tvr;
                uint32_t th = hits[i];
                hits[i] = hits[j];
                hits[j] = th;
            }
        }
    }

    TJitBuf *c = &cu->code;
    uint64_t plan_epoch = cu->jrt->bc_free_epoch;
    int32_t fn_off = -((int32_t)argc + 1) * 16;
    int32_t th_off = -((int32_t)argc + 2) * 16;
    uint32_t pop_slots = argc + 1u + (is_method ? 1u : 0u);

    /* 1. Runtime bc_free_epoch ABA guard, interrupt_counter > 1, and JS_CLASS_BYTECODE_FUNCTION check */
    a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&cu->jrt->bc_free_epoch);
    a64_ldr64(c, A64_X12, A64_X12, 0);
    a64_mov_ri64(c, A64_X13, plan_epoch);
    a64_cmp_rr(c, 1, A64_X12, A64_X13);
    a64_b_cond_lbl(c, A64_CC_NE, fallback_lbl);

    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_cmp_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, fallback_lbl);

    a64_ldp_jsval(c, A64_X10, A64_X13, A64_TJIT_SP, fn_off);
    a64_cmn_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_NE, fallback_lbl);
    a64_ldrh(c, A64_X13, A64_X10, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_BYTECODE_FUNCTION);
    a64_b_cond_lbl(c, A64_CC_NE, fallback_lbl);
    a64_ldr64(c, A64_X11, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));

    for (uint32_t wi = 0; wi < n_ways; wi++) {
        int32_t next_way = (wi + 1u < n_ways) ? tb_new_label(c) : fallback_lbl;
        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)ways[wi]);
        a64_cmp_rr(c, 1, A64_X11, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, next_way);

        /* Decrement interrupt_counter, stash caller_sp, borrowed this_val, and borrowed arg0..arg3 */
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
        a64_str64(c, A64_TJIT_SP, A64_SP, A64_T2_INL_SAVED_SP);
        if (is_method) {
            a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, th_off);
            a64_stp_jsval(c, A64_X8, A64_X9, A64_SP, A64_T2_INL_THIS_OFF);
        } else {
            a64_mov_ri64(c, A64_X9, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X9, A64_SP, A64_T2_INL_THIS_OFF);
        }
        uint32_t need_ac = (uint32_t)ways[wi]->arg_count;
        for (uint32_t ai = 0; ai < need_ac; ai++) {
            if (ai < argc) {
                int32_t a_off = -((int32_t)(argc - ai)) * 16;
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, a_off);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_SP, A64_T2_INL_ARG_OFF + (int32_t)(ai * 16u));
            } else {
                a64_mov_ri64(c, A64_X9, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X9, A64_SP, A64_T2_INL_ARG_OFF + (int32_t)(ai * 16u));
            }
        }
        a64_t2_emit_inlined_leaf_body(cu, ways[wi], way_vrefs[wi], pop_slots, 0, fallback_lbl,
                                      done_lbl);
        if (wi + 1u < n_ways)
            tb_bind_label(c, next_way);
    }
    return 1;
}
