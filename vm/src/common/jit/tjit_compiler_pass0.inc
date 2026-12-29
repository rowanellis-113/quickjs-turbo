/* QuickJS-Turbo TJIT Submodule: Compilation Session Context (`TJitCompileCtx`) & Pass-0 Pre-Scans/Planners */

typedef struct TJitCompileCtx {
    JSContext *ctx;
    JSRuntime *rt;
    TJitRuntime *jrt;
    JSFunctionBytecode *b;
    JSVarRef **live_var_refs;
    const TJitCode *prev_jc;
    const uint8_t *bc;
    uint32_t bc_len;
    int tier;
    int force_no_spec;
    int is_coro;
    TJitCompiler tc;
    TJitCode *jc;
    TJitDfgPlan dfg;
#ifdef QJS_PROPERTY_IC
    JSPropertyIC *ic_slab;
#endif
    uint8_t *sw_visited;
    int16_t *sp_h;
    int sp_valid;
    uint8_t *loop_body_pcs;
    TJitObjLitPlan *obj_plans;
    TJitObjLitSite *obj_sites;
    uint32_t obj_plan_cnt;
    uint32_t *resume_pcs;
    int32_t *resume_lbls;
    uint32_t resume_cnt;
    TJitInlineSitePlan inl_plans[64];
    uint32_t inl_plan_cnt;
    uint32_t max_inl_slots;
    uint32_t total_inl_bc;
    uint32_t call_ic_base;
    uint16_t call_ic_cnt;
    uint32_t ctor_ic_base;
    uint16_t ctor_ic_cnt;
    uint32_t pass1_ctor_seen;
    int32_t exit_return_clean_lbl;
    int32_t frame_rsp_sub;
    int32_t body_start_lbl;
    int32_t folded_entry_lbl;
    int32_t folded_epilogue_lbl;
    int32_t fast_ret_dispatch_lbl;
    int32_t self_fast_entry_lbl;
    int32_t self_tco_lbl;
    int32_t thin_mat_lbl;
    int32_t folded_cst_off;
    int32_t folded_sub;
    int has_folded_entry;
    int has_self_fast_entry;
    int use_thin_self_st;
    uint32_t self_call_site_cnt;
    uint8_t folded_bkt;
    int has_loop_backedge;
    int has_js_call;
    int uses_this;
    int real_uses_this;
    int has_aliased_slots;
    int can_be_leaf_pure;
    int has_bailout;
    int has_fclosure;
    int has_define_class;
    int has_catch;
    int has_catch_op;
    int has_special_obj;
    uint32_t args_special_cnt;
    int has_arg_mut;
    int has_op_rest;
    int32_t elide_rest_loc;
    int32_t elide_rest_kind;
    uint32_t elide_rest_first;
    uint32_t elide_rest_start;
    uint32_t elide_rest_end;
    uint32_t elide_rest_apply_start;
    uint32_t elide_rest_apply_end;
    uint8_t elide_rest_is_method;
    int32_t elide_args_loc;
    uint32_t elide_args_start;
    uint32_t elide_args_end;
    uint8_t elide_args_is_mapped;
    TJitLbbvBlk lbbv_blks[TJIT_LBBV_MAX_BLKS];
    TJitLbbvVer lbbv_vers[TJIT_LBBV_MAX_VERS];
    uint32_t lbbv_blk_cnt;
    uint32_t lbbv_ver_cnt;
    uint32_t cur_lbbv_ver;
    int32_t lbbv_saved_blo_lbl;
    uint32_t emit_range_lo;
    uint32_t emit_range_hi;
    uint64_t tdz_checked_mask;
    uint8_t *borrow_push_pcs;
    uint8_t *borrow_call_modes;
    uint8_t *self_push_pcs;
    uint8_t *self_call_modes;
} TJitCompileCtx;

static void tc_compile_ctx_cleanup(TJitCompileCtx *cu, int failed)
{
    if (failed) {
        free(cu->sp_h);
        tc_dfg_free(&cu->dfg);
        free(cu->sw_visited);
        free(cu->loop_body_pcs);
        free(cu->borrow_push_pcs);
        free(cu->borrow_call_modes);
        free(cu->self_push_pcs);
        free(cu->self_call_modes);
        free(cu->jc);
        free(cu->resume_pcs);
        free(cu->resume_lbls);
        free(cu->obj_plans);
        free(cu->obj_sites);
        free(cu->tc.pc_labels);
        free(cu->tc.boundaries);
        free(cu->tc.backedge_tgts);
        free(cu->tc.gosub_ret_tgts);
        free(cu->tc.stubs);
        free(cu->tc.cold_gfs);
        tb_free(&cu->tc.code);
    } else {
        free(cu->resume_pcs);
        free(cu->resume_lbls);
        free(cu->obj_plans);
        free(cu->tc.pc_labels);
        free(cu->tc.boundaries);
        free(cu->tc.backedge_tgts);
        free(cu->tc.gosub_ret_tgts);
        free(cu->tc.stubs);
        free(cu->tc.cold_gfs);
        free(cu->sp_h);
        tc_dfg_free(&cu->dfg);
        free(cu->sw_visited);
        free(cu->loop_body_pcs);
        free(cu->borrow_push_pcs);
        free(cu->borrow_call_modes);
        free(cu->self_push_pcs);
        free(cu->self_call_modes);
        tb_free(&cu->tc.code);
    }
}

static int tc_pass0_scan_and_prescan_inlines(TJitCompileCtx *cu)
{
    JSContext *ctx = cu->ctx;
    JSRuntime *rt = cu->rt;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
    for (uint32_t pos = 0; pos < bc_len;) {
        int op = bc[pos];
        if (op >= OP_COUNT || op == OP_eval ||
            (op >= OP_with_get_var && op <= OP_with_get_ref_undef))
            return 0;
        /* LB-1: Coroutines support OP_catch, OP_gosub & OP_ret (for-of, yield*, try/finally)! */
        int sz = tc_opcode_size(op);
        if (sz <= 0 || pos + (uint32_t)sz > bc_len)
            return 0;
        if (cu->is_coro && ((op == OP_initial_yield || op == OP_yield || op == OP_await ||
                             op == OP_yield_star || op == OP_async_yield_star) ||
                            op == OP_catch)) {
            uint32_t rpos = (op == OP_catch)
                                ? (uint32_t)((int32_t)pos + 1 + (int32_t)get_u32(bc + pos + 1))
                                : (pos + (uint32_t)sz);
            if (rpos < bc_len) {
                cu->tc.boundaries[rpos >> 3] |= (uint8_t)(1u << (rpos & 7));
                if (cu->tc.pc_labels[rpos] < 0)
                    cu->tc.pc_labels[rpos] = tb_new_label(&cu->tc.code);
                if ((cu->resume_cnt & 63u) == 0) {
                    uint32_t *np = (uint32_t *)realloc(cu->resume_pcs,
                                                       (cu->resume_cnt + 64u) * sizeof(uint32_t));
                    int32_t *nl = (int32_t *)realloc(cu->resume_lbls,
                                                     (cu->resume_cnt + 64u) * sizeof(int32_t));
                    if (!np || !nl) {
                        free(np);
                        free(nl);
                        cu->resume_pcs = NULL;
                        cu->resume_lbls = NULL;
                        return 0;
                    }
                    cu->resume_pcs = np;
                    cu->resume_lbls = nl;
                }
                cu->resume_pcs[cu->resume_cnt] = rpos;
                cu->resume_lbls[cu->resume_cnt] = cu->tc.pc_labels[rpos];
                cu->resume_cnt++;
            }
        }
        int32_t tgt = tc_branch_target(bc, pos, op);
        if (tgt >= 0) {
            if ((uint32_t)tgt >= bc_len)
                return 0;
            cu->tc.boundaries[tgt >> 3] |= (uint8_t)(1u << (tgt & 7));
            if ((uint32_t)tgt <= pos) {
                /* Exclude QuickJS acyclic assignment-destructuring backward jumps (`OP_goto -> OP_dup; OP_to_object`)! */
                int is_destr_jump = ((op == OP_goto8 || op == OP_goto16 || op == OP_goto) &&
                                     (uint32_t)tgt + 2u <= bc_len && bc[tgt] == OP_dup &&
                                     bc[tgt + 1] == OP_to_object);
                if (!is_destr_jump) {
                    cu->tc.backedge_tgts[tgt >> 3] |= (uint8_t)(1u << (tgt & 7));
                    cu->has_loop_backedge = 1;
                    for (uint32_t lp = (uint32_t)tgt; lp <= pos; lp++)
                        cu->loop_body_pcs[lp >> 3] |= (uint8_t)(1u << (lp & 7u));
                }
            }
            if (cu->tc.pc_labels[tgt] < 0)
                cu->tc.pc_labels[tgt] = tb_new_label(&cu->tc.code);
            if (op == OP_catch)
                cu->tc.gosub_ret_tgts[tgt >> 3] |= (uint8_t)(1u << (tgt & 7));
            if (op == OP_gosub && pos + (uint32_t)sz < bc_len) {
                uint32_t rpos = pos + (uint32_t)sz;
                cu->tc.boundaries[rpos >> 3] |= (uint8_t)(1u << (rpos & 7));
                cu->tc.gosub_ret_tgts[rpos >> 3] |= (uint8_t)(1u << (rpos & 7));
                if (cu->tc.pc_labels[rpos] < 0)
                    cu->tc.pc_labels[rpos] = tb_new_label(&cu->tc.code);
            }
        }
        if (op == OP_push_this) {
            cu->uses_this = 1;
            cu->real_uses_this = 1;
        } else if (op == OP_get_super || op == OP_get_super_value || op == OP_put_super_value ||
                   op == OP_check_brand || op == OP_add_brand) {
            cu->real_uses_this = 1;
        }
        if (op == OP_catch) {
            cu->has_catch = 1;
            cu->has_catch_op = 1;
        } else if (op == OP_gosub || op == OP_ret) {
            cu->has_catch = 1;
        }
        if (op == OP_fclosure || op == OP_fclosure8 || op == OP_define_class ||
            op == OP_define_class_computed)
            cu->tc.has_fclosure_op = 1;
        if (op == OP_define_class || op == OP_define_class_computed)
            cu->has_define_class = 1;
        if (op == OP_close_loc) {
            uint32_t cidx = get_u16(bc + pos + 1);
            if (cidx < 64u)
                cu->tc.aliased_loc_mask |= (1ULL << cidx);
            else
                cu->tc.has_high_loc_alias = 1;
            cu->has_aliased_slots = 1;
        } else if (op == OP_make_loc_ref) {
            uint32_t cidx = get_u16(bc + pos + 5);
            if (cidx < 64u)
                cu->tc.aliased_loc_mask |= (1ULL << cidx);
            else
                cu->tc.has_high_loc_alias = 1;
            cu->has_aliased_slots = 1;
        } else if (op == OP_make_arg_ref) {
            uint32_t cidx = get_u16(bc + pos + 5);
            if (cidx < 64u)
                cu->tc.aliased_arg_mask |= (1ULL << cidx);
            else
                cu->tc.has_high_arg_alias = 1;
            cu->has_aliased_slots = 1;
        } else if (op == OP_special_object) {
            uint8_t sarg = bc[pos + 1];
            if (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) {
                cu->tc.has_mapped_args = 1;
                cu->has_aliased_slots = 1;
            }
            if (sarg == OP_SPECIAL_OBJECT_ARGUMENTS || sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
                cu->args_special_cnt++;
            else if (sarg == OP_SPECIAL_OBJECT_IMPORT_META ||
                     (sarg == OP_SPECIAL_OBJECT_NEW_TARGET && cu->is_coro))
                cu->has_special_obj = 1;
        } else if (op == OP_init_ctor || op == OP_check_ctor || op == OP_check_ctor_return) {
            cu->has_special_obj = 1;
        }
        if (op == OP_call0 || op == OP_call1 || op == OP_call2 || op == OP_call3 || op == OP_call ||
            op == OP_call_method || op == OP_tail_call || op == OP_tail_call_method ||
            op == OP_call_constructor || op == OP_eval || op == OP_apply)
            cu->has_js_call = 1;
        pos += (uint32_t)sz;
    }

    int has_non_pure_leaf_op = 0;
    for (uint32_t lp0 = 0; lp0 < bc_len;) {
        int lop = bc[lp0];
        int lsz = tc_opcode_size(lop);
        if (lsz <= 0 || lp0 + (uint32_t)lsz > bc_len) {
            has_non_pure_leaf_op = 1;
            break;
        }
        if (lop == OP_check_ctor || lop == OP_get_field2 || lop == OP_call0 || lop == OP_call1 ||
            lop == OP_call2 || lop == OP_call3 || lop == OP_call || lop == OP_call_method ||
            lop == OP_tail_call || lop == OP_tail_call_method || lop == OP_call_constructor ||
            lop == OP_eval || lop == OP_apply || lop == OP_array_from || lop == OP_regexp ||
            lop == OP_instanceof || lop == OP_for_of_next || lop == OP_for_of_start ||
            lop == OP_fclosure || lop == OP_fclosure8 || lop == OP_special_object ||
            lop == OP_catch || lop == OP_gosub || lop == OP_ret) {
            has_non_pure_leaf_op = 1;
            break;
        }
        lp0 += (uint32_t)lsz;
    }
    cu->can_be_leaf_pure =
        (!cu->is_coro && !cu->has_js_call && !has_non_pure_leaf_op && !b->need_home_object &&
         b->var_count <= 8 && b->arg_count <= 8 && b->stack_size <= 20);
    cu->tc.is_coro_fn = (uint8_t)cu->is_coro;
    cu->tc.can_borrow_base = (!cu->has_aliased_slots && (!cu->is_coro || !cu->has_catch));
    tc_sc_reset_all(&cu->tc);

    /* G4-4: Pre-scan call sites for 1..4-way polymorphic small-callee bytecode inlining (static + Tier-2 CallIC)! */
    cu->sw_visited = (uint8_t *)calloc(bc_len ? bc_len : 1u, 1);
    tc_prescan_inline_sites(ctx, rt, jrt, b, bc, bc_len, cu->tier, cu->prev_jc, cu->live_var_refs,
                            cu->is_coro, cu->has_loop_backedge, cu->loop_body_pcs, cu->sw_visited,
                            &cu->tc, cu->inl_plans, &cu->sp_h, &cu->sp_valid, &cu->inl_plan_cnt,
                            &cu->max_inl_slots, &cu->total_inl_bc, &cu->call_ic_base,
                            &cu->call_ic_cnt, &cu->ctor_ic_base, &cu->ctor_ic_cnt);

    cu->tc.exit_return_lbl = tb_new_label(c);
    cu->exit_return_clean_lbl = tb_new_label(c);
    cu->fast_ret_dispatch_lbl = tb_new_label(c);
    cu->self_fast_entry_lbl = -1;
    cu->self_tco_lbl = -1;
    cu->thin_mat_lbl = -1;
    cu->tc.exit_exception_lbl = tb_new_label(c);

    cu->jc = (TJitCode *)calloc(1, sizeof(TJitCode));
    if (!cu->jc)
        return 0;
    cu->tc.jc = cu->jc;

    return 1;
}

static void tc_emit_function_prologue(TJitCompileCtx *cu)
{
    TJitBuf *c = &cu->tc.code;
    /* Prologue: single flat SysV 64-bit ABI frame (zero nested CALL/RET across proto_call_stub & dcs_lanes!) */
    if (cu->inl_plan_cnt > 0 && cu->max_inl_slots == 0)
        cu->max_inl_slots = 1;
    x_arch_entry(c);
    x_push(c, X_RBP);
    x_mov_rr(c, X_RBP, X_RSP);
    x_push(c, X_RBX);
    x_push(c, X_R12);
    x_push(c, X_R13);
    x_push(c, X_R14);
    x_push(c, X_R15);
    cu->frame_rsp_sub =
        (cu->max_inl_slots > 0) ? (208 + TJIT_ARCH_CALL_PUSH_BYTES) : TJIT_ARCH_CALL_PUSH_BYTES;
    x_sub64_ri(c, X_RSP, cu->frame_rsp_sub);
    if (cu->max_inl_slots > 0) {
        x_mov_mi32(c, X_RBP, -64, 0);
    }

    x_mov_rr(c, X_RBX, X_RDI);
    x_mov_rm(c, X_R12, X_RBX, offsetof(TJitState, ctx));
    x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, sp));
    x_mov_rm(c, X_R14, X_RBX, offsetof(TJitState, var_buf));
    x_mov_rm(c, X_R15, X_RBX, offsetof(TJitState, arg_buf));
    if (cu->is_coro) {
        int32_t coro_entry_lbl = tb_new_label(c);
        x_mov_rm(c, X_RAX, X_RBX, offsetof(TJitState, pc));
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, coro_entry_lbl);
        x_jmp_reg(c, X_RAX);
        tb_bind(c, coro_entry_lbl);
    }
    cu->body_start_lbl = tb_new_label(c);
    tb_bind(c, cu->body_start_lbl);
    x_arch_entry(c);

    /* Ensure Property IC slab is ready if enabled */
}

static inline int tc_is_borrow_push_pc(const TJitCompileCtx *cu, uint32_t pos)
{
    return cu->borrow_push_pcs != NULL && ((cu->borrow_push_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
}

static inline int tc_is_self_callee_push_pc(const TJitCompileCtx *cu, uint32_t pos)
{
    return cu->self_push_pcs != NULL && ((cu->self_push_pcs[pos >> 3] >> (pos & 7u)) & 1u) != 0;
}

static inline void tc_emit_self_callee_push_rax_rdx(TJitCompileCtx *cu)
{
    TJitBuf *c = &cu->tc.code;
    int32_t not_self = tb_new_label(c), push_done = tb_new_label(c);
    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, not_self);
    x_cmp64_mr(c, X_RBX, offsetof(TJitState, func_obj), X_RAX);
    x_jcc(c, X_CC_NE, not_self);
    x_mov_mr(c, X_R13, 0, X_RAX);
    x_mov_mi32(c, X_R13, 8, TJIT_TAG_BORROWED_SELF);
    x_add64_ri(c, X_R13, 16);
    x_jmp(c, push_done);
    tb_bind(c, not_self);
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
    x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
    x_add64_ri(c, X_R13, 16);
    tb_bind(c, push_done);
}

static int tc_is_pure_borrow_push_op(const TJitCompileCtx *cu, uint32_t q, int *out_is_ref)
{
    const JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    int op = bc[q];
    *out_is_ref = 0;
    switch (op) {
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
    case OP_undefined:
    case OP_null:
    case OP_push_false:
    case OP_push_true:
    case OP_push_bigint_i32:
        return 1;
    case OP_push_const8:
    case OP_push_const: {
        uint32_t cidx = (op == OP_push_const8) ? bc[q + 1u] : get_u32(bc + q + 1u);
        if (!b->cpool || cidx >= (uint32_t)b->cpool_count)
            return 0;
        *out_is_ref = JS_VALUE_HAS_REF_COUNT(b->cpool[cidx]) ? 1 : 0;
        return 1;
    }
    case OP_push_this:
        if (!b->is_strict_mode)
            return 0;
        *out_is_ref = 1;
        return 1;
    case OP_get_loc0:
    case OP_get_loc1:
    case OP_get_loc2:
    case OP_get_loc3:
    case OP_get_loc8:
    case OP_get_loc: {
        uint32_t idx = (op == OP_get_loc8)  ? bc[q + 1u]
                       : (op == OP_get_loc) ? get_u16(bc + q + 1u)
                                            : (uint32_t)(op - OP_get_loc0);
        if (idx >= (uint32_t)b->var_count || !tc_can_borrow_slot(&cu->tc, 0, idx))
            return 0;
        *out_is_ref = 1;
        return 1;
    }
    case OP_get_arg0:
    case OP_get_arg1:
    case OP_get_arg2:
    case OP_get_arg3:
    case OP_get_arg: {
        uint32_t idx = (op == OP_get_arg) ? get_u16(bc + q + 1u) : (uint32_t)(op - OP_get_arg0);
        if (idx >= (uint32_t)b->arg_count || !tc_can_borrow_slot(&cu->tc, 1, idx))
            return 0;
        *out_is_ref = 1;
        return 1;
    }
    case OP_get_var_ref0:
    case OP_get_var_ref1:
    case OP_get_var_ref2:
    case OP_get_var_ref3:
    case OP_get_var_ref: {
        uint32_t vr =
            (op == OP_get_var_ref) ? get_u16(bc + q + 1u) : (uint32_t)(op - OP_get_var_ref0);
        if (!b->closure_var || vr >= (uint32_t)b->closure_var_count || !b->closure_var[vr].is_const)
            return 0;
        *out_is_ref = 1;
        return 1;
    }
    default:
        return 0;
    }
}

static void tc_pass0_analyze_and_plan_blocks(TJitCompileCtx *cu)
{
    JSContext *ctx = cu->ctx;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->tc.code;
#ifdef QJS_PROPERTY_IC
    cu->ic_slab = js_property_ic_is_ptr(b->property_ic) ? b->property_ic : NULL;
#endif

#ifdef QJS_PROPERTY_IC
    {
        uint32_t obj_cap = 0;
        for (uint32_t p0 = 0; p0 < bc_len;) {
            int o0 = bc[p0];
            int s0 = tc_opcode_size(o0);
            if (s0 <= 0 || p0 + (uint32_t)s0 > bc_len)
                break;
            if (o0 == OP_object)
                obj_cap++;
            p0 += (uint32_t)s0;
        }
        if (obj_cap > 0 && obj_cap <= 512u) {
            cu->obj_plans = (TJitObjLitPlan *)calloc(obj_cap, sizeof(TJitObjLitPlan));
            if (cu->obj_plans) {
                for (uint32_t p0 = 0; p0 < bc_len;) {
                    int o0 = bc[p0];
                    int s0 = tc_opcode_size(o0);
                    if (s0 <= 0 || p0 + (uint32_t)s0 > bc_len)
                        break;
                    if (o0 == OP_object && tc_scan_objlit(bc, bc_len, cu->tc.boundaries, p0,
                                                          &cu->obj_plans[cu->obj_plan_cnt])) {
                        /* Ensure no two plans claim the same OP_define_field */
                        int conflict = 0;
                        for (uint32_t prev = 0; prev < cu->obj_plan_cnt && !conflict; prev++) {
                            for (uint32_t a = 0; a < cu->obj_plans[prev].count && !conflict; a++) {
                                for (uint32_t b2 = 0; b2 < cu->obj_plans[cu->obj_plan_cnt].count;
                                     b2++) {
                                    if (cu->obj_plans[prev].def_pos[a] ==
                                        cu->obj_plans[cu->obj_plan_cnt].def_pos[b2]) {
                                        conflict = 1;
                                        break;
                                    }
                                }
                            }
                        }
                        if (!conflict)
                            cu->obj_plan_cnt++;
                    }
                    p0 += (uint32_t)s0;
                }
                if (cu->obj_plan_cnt > 0) {
                    cu->obj_sites =
                        (TJitObjLitSite *)calloc(cu->obj_plan_cnt, sizeof(TJitObjLitSite));
                    if (cu->obj_sites) {
                        for (uint32_t i = 0; i < cu->obj_plan_cnt; i++) {
                            cu->obj_sites[i].count = cu->obj_plans[i].count;
                            memcpy(cu->obj_sites[i].atoms, cu->obj_plans[i].atoms,
                                   cu->obj_plans[i].count * sizeof(uint32_t));
                            int lit_acyc = (cu->obj_plans[i].count >= 1u);
                            for (uint32_t fk = 0; fk < cu->obj_plans[i].count && lit_acyc; fk++) {
                                uint32_t fs = (fk == 0u) ? (cu->obj_plans[i].obj_pos + 1u)
                                                         : (cu->obj_plans[i].def_pos[fk - 1u] + 5u);
                                uint32_t fe = cu->obj_plans[i].def_pos[fk];
                                int last_op = -1;
                                uint32_t last_pc = 0;
                                for (uint32_t fp = fs; fp < fe;) {
                                    int fop = bc[fp], fsz = tc_opcode_size(fop);
                                    if (fsz <= 0 || fp + (uint32_t)fsz > fe ||
                                        tc_branch_target(bc, fp, fop) >= 0) {
                                        last_op = -1;
                                        break;
                                    }
                                    last_op = fop;
                                    last_pc = fp;
                                    fp += (uint32_t)fsz;
                                }
                                int f_ok = 0;
                                if ((last_op >= OP_push_minus1 && last_op <= OP_push_7) ||
                                    last_op == OP_push_i8 || last_op == OP_push_i16 ||
                                    last_op == OP_push_i32 || last_op == OP_push_true ||
                                    last_op == OP_push_false || last_op == OP_push_empty_string ||
                                    last_op == OP_push_atom_value ||
                                    last_op == OP_push_bigint_i32 || last_op == OP_add ||
                                    last_op == OP_sub || last_op == OP_mul || last_op == OP_div ||
                                    last_op == OP_mod || last_op == OP_shl || last_op == OP_sar ||
                                    last_op == OP_shr || last_op == OP_and || last_op == OP_xor ||
                                    last_op == OP_or || last_op == OP_neg || last_op == OP_plus ||
                                    last_op == OP_not || last_op == OP_lnot ||
                                    last_op == OP_typeof || last_op == OP_is_undefined ||
                                    last_op == OP_is_null || last_op == OP_is_undefined_or_null ||
                                    last_op == OP_typeof_is_undefined ||
                                    last_op == OP_typeof_is_function ||
                                    (last_op >= OP_lt && last_op <= OP_strict_neq)) {
                                    f_ok = 1;
                                } else if ((last_op == OP_push_const8 ||
                                            last_op == OP_push_const) &&
                                           b->cpool) {
                                    uint32_t ci = (last_op == OP_push_const8)
                                                      ? bc[last_pc + 1u]
                                                      : get_u32(bc + last_pc + 1u);
                                    if (ci < (uint32_t)b->cpool_count) {
                                        int ctg = JS_VALUE_GET_TAG(b->cpool[ci]);
                                        if (ctg == JS_TAG_INT || ctg == JS_TAG_BOOL ||
                                            ctg == JS_TAG_FLOAT64 || ctg == JS_TAG_STRING ||
                                            ctg == JS_TAG_BIG_INT || ctg == JS_TAG_SHORT_BIG_INT)
                                            f_ok = 1;
                                    }
                                }
                                if (!f_ok)
                                    lit_acyc = 0;
                            }
                            cu->obj_sites[i].is_acyclic = (uint8_t)lit_acyc;
                            if (cu->obj_plans[i].count == 0u) {
                                uint32_t np = cu->obj_plans[i].obj_pos + 1u;
                                if (np < bc_len && !tc_is_boundary(cu->tc.boundaries, np)) {
                                    int nop = bc[np];
                                    int nsz = tc_opcode_size(nop);
                                    int32_t loc_idx = -1;
                                    if (nop >= OP_put_loc0 && nop <= OP_put_loc3)
                                        loc_idx = nop - OP_put_loc0;
                                    else if (nop == OP_put_loc8)
                                        loc_idx = bc[np + 1u];
                                    else if (nop == OP_put_loc)
                                        loc_idx = (int32_t)get_u16(bc + np + 1u);
                                    else if (nop >= OP_set_loc0 && nop <= OP_set_loc3)
                                        loc_idx = nop - OP_set_loc0;
                                    else if (nop == OP_set_loc8)
                                        loc_idx = bc[np + 1u];
                                    else if (nop == OP_set_loc)
                                        loc_idx = (int32_t)get_u16(bc + np + 1u);
                                    if (loc_idx >= 0 && nsz > 0) {
                                        uint32_t reads = 0u, puts = 0u, pel = 0u;
                                        for (uint32_t spc = np + (uint32_t)nsz; spc < bc_len;) {
                                            int sop = bc[spc];
                                            int ssz = tc_opcode_size(sop);
                                            if (ssz <= 0 || spc + (uint32_t)ssz > bc_len)
                                                break;
                                            int32_t gidx = -1, widx = -1;
                                            if (sop >= OP_get_loc0 && sop <= OP_get_loc3)
                                                gidx = sop - OP_get_loc0;
                                            else if (sop == OP_get_loc8)
                                                gidx = bc[spc + 1u];
                                            else if (sop == OP_get_loc)
                                                gidx = (int32_t)get_u16(bc + spc + 1u);
                                            else if (sop >= OP_put_loc0 && sop <= OP_put_loc3)
                                                widx = sop - OP_put_loc0;
                                            else if (sop == OP_put_loc8)
                                                widx = bc[spc + 1u];
                                            else if (sop == OP_put_loc)
                                                widx = (int32_t)get_u16(bc + spc + 1u);
                                            else if (sop == OP_put_field)
                                                puts++;
                                            else if (sop == OP_put_array_el)
                                                pel++;
                                            if (gidx == loc_idx)
                                                reads++;
                                            if (widx == loc_idx)
                                                break;
                                            spc += (uint32_t)ssz;
                                        }
                                        if (reads > 0u && (puts > 0u || pel > 0u)) {
                                            uint32_t est = (reads > 1u) ? (reads - 1u) : 1u;
                                            if (pel > 0u && est < 4u)
                                                est = 4u;
                                            cu->obj_sites[i].pool_bkt = (est <= 2u)   ? 1u
                                                                        : (est <= 4u) ? 2u
                                                                        : (est <= 8u) ? 3u
                                                                                      : 4u;
                                        }
                                    } else if (nop == OP_put_field && nsz > 0) {
                                        for (uint32_t spc = np + (uint32_t)nsz; spc < bc_len;) {
                                            int sop = bc[spc];
                                            int ssz = tc_opcode_size(sop);
                                            if (ssz <= 0 || spc + (uint32_t)ssz > bc_len)
                                                break;
                                            if (sop == OP_put_array_el) {
                                                cu->obj_sites[i].pool_bkt = 2u;
                                                break;
                                            }
                                            spc += (uint32_t)ssz;
                                        }
                                    }
                                }
                            }
                        }
                    } else {
                        cu->obj_plan_cnt = 0;
                    }
                }
            }
        }
    }
#endif
    if (b->vardefs && (cu->has_fclosure || cu->tc.has_fclosure_op)) {
        for (int ai = 0; ai < b->arg_count; ai++) {
            if (b->vardefs[ai].is_captured) {
                cu->has_arg_mut = 1;
                break;
            }
        }
    }
    for (uint32_t ap0 = 0; ap0 < bc_len;) {
        int aop = bc[ap0];
        int asz = tc_opcode_size(aop);
        if (asz <= 0 || ap0 + (uint32_t)asz > bc_len)
            break;
        if (aop == OP_rest)
            cu->has_op_rest = 1;
        if ((aop >= OP_put_arg0 && aop <= OP_put_arg3) || aop == OP_put_arg ||
            (aop >= OP_set_arg0 && aop <= OP_set_arg3) || aop == OP_set_arg ||
            aop == OP_make_arg_ref
#ifdef QJS_DEBUGGER
            || aop == OP_nop
#endif
        ) {
            cu->has_arg_mut = 1;
        }
        ap0 += (uint32_t)asz;
    }
    if (!cu->has_arg_mut && tjit_callee_child_mutates_captured_arg(b))
        cu->has_arg_mut = 1;
    if (!cu->has_arg_mut && !b->vardefs && cu->tc.has_fclosure_op)
        cu->has_arg_mut = 1;
    int raw_arg_mut = cu->has_arg_mut;
    if (!cu->has_arg_mut && cu->tc.has_mapped_args)
        cu->has_arg_mut = 1;

    /* Scan past stack-neutral local prologue (OP_set_loc_uninitialized, OP_push_this + OP_put_loc*) */
    uint32_t rstart = 0;
    int32_t prolog_loc_mask = 0;
    while (rstart < bc_len && !tc_is_boundary(cu->tc.boundaries, rstart)) {
        uint8_t pr_op = bc[rstart];
        if (pr_op == OP_set_loc_uninitialized && rstart + 3 <= bc_len) {
            uint32_t u_idx = get_u16(bc + rstart + 1);
            if (u_idx < 30u)
                prolog_loc_mask |= (1 << u_idx);
            else
                prolog_loc_mask = -1;
            rstart += 3;
        } else if (pr_op == OP_push_this && rstart + 2 <= bc_len &&
                   !tc_is_boundary(cu->tc.boundaries, rstart + 1)) {
            uint8_t pl_op = bc[rstart + 1];
            if (pl_op >= OP_put_loc0 && pl_op <= OP_put_loc3) {
                prolog_loc_mask |= (1 << (pl_op - OP_put_loc0));
                rstart += 2;
            } else if (pl_op == OP_put_loc8 && rstart + 3 <= bc_len) {
                uint32_t u_idx = bc[rstart + 2];
                if (u_idx < 30u)
                    prolog_loc_mask |= (1 << u_idx);
                else
                    prolog_loc_mask = -1;
                rstart += 3;
            } else if (pl_op == OP_put_loc && rstart + 4 <= bc_len) {
                uint32_t u_idx = get_u16(bc + rstart + 2);
                if (u_idx < 30u)
                    prolog_loc_mask |= (1 << u_idx);
                else
                    prolog_loc_mask = -1;
                rstart += 4;
            } else {
                break;
            }
        } else {
            break;
        }
    }

    if (!cu->is_coro && rstart + 10 <= bc_len && bc[rstart] == OP_rest &&
        !tc_is_boundary(cu->tc.boundaries, rstart) &&
        !tc_is_boundary(cu->tc.boundaries, rstart + 3)) {
        uint32_t rfirst = get_u16(bc + rstart + 1);
        uint8_t pop0 = bc[rstart + 3];
        int32_t rloc = -1, rkind = -1;
        uint32_t put_end = 0;
        if (pop0 >= OP_put_loc0 && pop0 <= OP_put_loc3) {
            rloc = (int32_t)(pop0 - OP_put_loc0);
            rkind = 0;
            put_end = rstart + 4;
        } else if (pop0 == OP_put_loc8 && rstart + 5 <= bc_len) {
            rloc = (int32_t)bc[rstart + 4];
            rkind = 0;
            put_end = rstart + 5;
        } else if (pop0 == OP_put_loc && rstart + 6 <= bc_len) {
            rloc = (int32_t)get_u16(bc + rstart + 4);
            rkind = 0;
            put_end = rstart + 6;
        } else if (pop0 >= OP_put_arg0 && pop0 <= OP_put_arg3) {
            rloc = (int32_t)(pop0 - OP_put_arg0);
            rkind = 1;
            put_end = rstart + 4;
        } else if (pop0 == OP_put_arg && rstart + 6 <= bc_len) {
            rloc = (int32_t)get_u16(bc + rstart + 4);
            rkind = 1;
            put_end = rstart + 6;
        }
        int cap_bad = 0;
        if (rkind == 0 && rloc >= 0) {
            if (prolog_loc_mask < 0 || (rloc < 30 && (prolog_loc_mask & (1 << rloc))))
                cap_bad = 1;
        }
        if (rloc >= 0 && b->vardefs) {
            if (rkind == 0 && rloc < b->var_count && b->vardefs[b->arg_count + rloc].is_captured)
                cap_bad = 1;
            if (rkind == 1 && rloc < b->arg_count && b->vardefs[rloc].is_captured)
                cap_bad = 1;
        }
        for (uint32_t kb = rstart + 1; kb < put_end && !cap_bad; kb++) {
            if (tc_is_boundary(cu->tc.boundaries, kb))
                cap_bad = 1;
        }
        if (rloc >= 0 && !cap_bad && !cu->has_loop_backedge && rfirst <= 16u &&
            !cu->tc.has_mapped_args &&
            (rkind == 0 ? (uint32_t)b->arg_count <= rfirst : (uint32_t)rloc == rfirst)) {
            uint32_t rloc_uses = 0, rloc_use_pos = 0, spread_src_pos = UINT32_MAX;
            uint32_t spread_seq_start = 0, spread_seq_end = 0;
            uint8_t spread_is_method = 0;
            int safe = 1;
            for (uint32_t sp_pos = put_end; sp_pos < bc_len;) {
                int sop = bc[sp_pos];
                int ssz = tc_opcode_size(sop);
                if (ssz <= 0 || sp_pos + (uint32_t)ssz > bc_len) {
                    safe = 0;
                    break;
                }
                if (sop == OP_eval || sop == OP_apply_eval || sop == OP_fclosure ||
                    sop == OP_fclosure8 || sop == OP_make_loc_ref || sop == OP_make_arg_ref ||
                    sop == OP_close_loc || sop == OP_special_object || sop == OP_using_dispose ||
                    sop == OP_using_dispose_async || sop == OP_with_get_var ||
                    sop == OP_with_put_var || sop == OP_with_delete_var ||
                    sop == OP_with_make_ref || sop == OP_with_get_ref
#ifdef QJS_DEBUGGER
                    || sop == OP_nop
#endif
                ) {
                    safe = 0;
                    break;
                }
                if (sop == OP_array_from && sp_pos + 3u < bc_len &&
                    get_u16(bc + sp_pos + 1) == 0u) {
                    uint32_t p1 = sp_pos + 3u;
                    if (p1 + 1u < bc_len && !tc_is_boundary(cu->tc.boundaries, p1) &&
                        bc[p1] == OP_push_0) {
                        uint32_t p2 = p1 + 1u;
                        if (p2 < bc_len && !tc_is_boundary(cu->tc.boundaries, p2)) {
                            int gop = bc[p2];
                            int32_t gref = -1;
                            uint32_t gsz = 0;
                            if (rkind == 0) {
                                if (gop >= OP_get_loc0 && gop <= OP_get_loc3) {
                                    gref = gop - OP_get_loc0;
                                    gsz = 1u;
                                } else if (gop == OP_get_loc8 && p2 + 2u <= bc_len) {
                                    gref = bc[p2 + 1u];
                                    gsz = 2u;
                                } else if (gop == OP_get_loc && p2 + 3u <= bc_len) {
                                    gref = get_u16(bc + p2 + 1u);
                                    gsz = 3u;
                                }
                            } else {
                                if (gop >= OP_get_arg0 && gop <= OP_get_arg3) {
                                    gref = gop - OP_get_arg0;
                                    gsz = 1u;
                                } else if (gop == OP_get_arg && p2 + 3u <= bc_len) {
                                    gref = get_u16(bc + p2 + 1u);
                                    gsz = 3u;
                                }
                            }
                            uint32_t p3 = p2 + gsz;
                            if (gref == rloc && gsz > 0u && p3 + 6u <= bc_len &&
                                !tc_is_boundary(cu->tc.boundaries, p3) && bc[p3] == OP_append &&
                                !tc_is_boundary(cu->tc.boundaries, p3 + 1u) &&
                                bc[p3 + 1u] == OP_drop) {
                                uint32_t p4 = p3 + 2u;
                                if (p4 + 5u <= bc_len && !tc_is_boundary(cu->tc.boundaries, p4) &&
                                    bc[p4] == OP_undefined &&
                                    !tc_is_boundary(cu->tc.boundaries, p4 + 1u) &&
                                    bc[p4 + 1u] == OP_swap &&
                                    !tc_is_boundary(cu->tc.boundaries, p4 + 2u) &&
                                    bc[p4 + 2u] == OP_apply && get_u16(bc + p4 + 3u) == 0u) {
                                    spread_src_pos = p2;
                                    spread_seq_start = sp_pos;
                                    spread_seq_end = p4 + 5u;
                                    spread_is_method = 0u;
                                } else if (p4 + 4u <= bc_len &&
                                           !tc_is_boundary(cu->tc.boundaries, p4) &&
                                           bc[p4] == OP_perm3 &&
                                           !tc_is_boundary(cu->tc.boundaries, p4 + 1u) &&
                                           bc[p4 + 1u] == OP_apply && get_u16(bc + p4 + 2u) == 0u) {
                                    spread_src_pos = p2;
                                    spread_seq_start = sp_pos;
                                    spread_seq_end = p4 + 4u;
                                    spread_is_method = 1u;
                                }
                            }
                        }
                    }
                }
                int32_t ref1 = -1, ref2 = -1;
                if (rkind == 0) {
                    if (sop >= OP_get_loc0 && sop <= OP_get_loc3)
                        ref1 = sop - OP_get_loc0;
                    else if (sop >= OP_put_loc0 && sop <= OP_put_loc3)
                        ref1 = sop - OP_put_loc0;
                    else if (sop >= OP_set_loc0 && sop <= OP_set_loc3)
                        ref1 = sop - OP_set_loc0;
                    else if (sop == OP_get_loc8 || sop == OP_put_loc8 || sop == OP_set_loc8 ||
                             sop == OP_inc_loc || sop == OP_dec_loc || sop == OP_add_loc)
                        ref1 = bc[sp_pos + 1];
                    else if (sop == OP_get_loc || sop == OP_put_loc || sop == OP_set_loc ||
                             sop == OP_get_loc_check || sop == OP_put_loc_check ||
                             sop == OP_put_loc_check_init || sop == OP_set_loc_uninitialized)
                        ref1 = get_u16(bc + sp_pos + 1);
                    else if (sop == OP_get_loc0_loc1) {
                        ref1 = 0;
                        ref2 = 1;
                    }
                } else {
                    if (sop >= OP_get_arg0 && sop <= OP_get_arg3)
                        ref1 = sop - OP_get_arg0;
                    else if (sop >= OP_put_arg0 && sop <= OP_put_arg3)
                        ref1 = sop - OP_put_arg0;
                    else if (sop >= OP_set_arg0 && sop <= OP_set_arg3)
                        ref1 = sop - OP_set_arg0;
                    else if (sop == OP_get_arg || sop == OP_put_arg || sop == OP_set_arg)
                        ref1 = get_u16(bc + sp_pos + 1);
                }
                if (ref1 == rloc || ref2 == rloc) {
                    rloc_uses++;
                    rloc_use_pos = sp_pos;
                }
                sp_pos += (uint32_t)ssz;
            }
            if (safe && rloc_uses == 1u && rloc_use_pos == spread_src_pos &&
                spread_seq_end > spread_seq_start) {
                cu->elide_rest_loc = rloc;
                cu->elide_rest_kind = rkind;
                cu->elide_rest_first = rfirst;
                cu->elide_rest_start = rstart;
                cu->elide_rest_end = put_end;
                cu->elide_rest_apply_start = spread_seq_start;
                cu->elide_rest_apply_end = spread_seq_end;
                cu->elide_rest_is_method = spread_is_method;
                /* If the ONLY arg mutation was the elided OP_put_arg itself, re-check cu->has_arg_mut after put_end! */
                if (rkind == 1 && cu->has_arg_mut) {
                    int rem_mut = 0;
                    if (b->vardefs) {
                        for (int ai = 0; ai < b->arg_count; ai++) {
                            if (b->vardefs[ai].is_captured) {
                                rem_mut = 1;
                                break;
                            }
                        }
                    }
                    for (uint32_t ap1 = put_end; ap1 < bc_len && !rem_mut;) {
                        int aop = bc[ap1];
                        int asz = tc_opcode_size(aop);
                        if (asz <= 0 || ap1 + (uint32_t)asz > bc_len)
                            break;
                        if ((aop >= OP_put_arg0 && aop <= OP_put_arg3) || aop == OP_put_arg ||
                            (aop >= OP_set_arg0 && aop <= OP_set_arg3) || aop == OP_set_arg ||
                            aop == OP_make_arg_ref
#ifdef QJS_DEBUGGER
                            || aop == OP_nop
#endif
                        ) {
                            rem_mut = 1;
                            break;
                        }
                        ap1 += (uint32_t)asz;
                    }
                    if (!rem_mut &&
                        (cu->tc.has_mapped_args || tjit_callee_child_mutates_captured_arg(b) ||
                         (!b->vardefs && cu->tc.has_fclosure_op)))
                        rem_mut = 1;
                    cu->has_arg_mut = rem_mut;
                }
            }
        }
    }

    /* P1-2: Zero-allocation scalar replacement of non-escaping `arguments` (`arguments.length` + `arguments[i]`). */
    if (cu->elide_rest_loc < 0 && !cu->is_coro && !cu->has_fclosure && !cu->has_catch &&
        !cu->has_op_rest && !raw_arg_mut && rstart + 3 <= bc_len &&
        bc[rstart] == OP_special_object && !tc_is_boundary(cu->tc.boundaries, rstart) &&
        !tc_is_boundary(cu->tc.boundaries, rstart + 2)) {
        uint8_t sarg = bc[rstart + 1];
        if (sarg == OP_SPECIAL_OBJECT_ARGUMENTS ||
            (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS && cu->args_special_cnt == 1u)) {
            uint8_t pop0 = bc[rstart + 2];
            int32_t aloc = -1;
            uint32_t put_end = 0;
            if (pop0 >= OP_put_loc0 && pop0 <= OP_put_loc3) {
                aloc = (int32_t)(pop0 - OP_put_loc0);
                put_end = rstart + 3;
            } else if (pop0 == OP_put_loc8 && rstart + 4 <= bc_len) {
                aloc = (int32_t)bc[rstart + 3];
                put_end = rstart + 4;
            } else if (pop0 == OP_put_loc && rstart + 5 <= bc_len) {
                aloc = (int32_t)get_u16(bc + rstart + 3);
                put_end = rstart + 5;
            }
            int cap_bad = 0;
            if (aloc < 0 || prolog_loc_mask < 0 || (aloc < 30 && (prolog_loc_mask & (1 << aloc))))
                cap_bad = 1;
            if (!cap_bad && b->vardefs && aloc < b->var_count &&
                b->vardefs[b->arg_count + aloc].is_captured)
                cap_bad = 1;
            for (uint32_t kb = rstart + 1; kb < put_end && !cap_bad; kb++) {
                if (tc_is_boundary(cu->tc.boundaries, kb))
                    cap_bad = 1;
            }
            if (!cap_bad) {
                int safe = 1;
                for (uint32_t sp_pos = put_end; sp_pos < bc_len;) {
                    int sop = bc[sp_pos];
                    int ssz = tc_opcode_size(sop);
                    if (ssz <= 0 || sp_pos + (uint32_t)ssz > bc_len) {
                        safe = 0;
                        break;
                    }
                    if (sop == OP_eval || sop == OP_apply_eval || sop == OP_fclosure ||
                        sop == OP_fclosure8 || sop == OP_make_loc_ref || sop == OP_make_arg_ref ||
                        sop == OP_close_loc || sop == OP_special_object ||
                        sop == OP_using_dispose || sop == OP_using_dispose_async ||
                        sop == OP_with_get_var || sop == OP_with_put_var ||
                        sop == OP_with_delete_var || sop == OP_with_make_ref ||
                        sop == OP_with_get_ref
#ifdef QJS_DEBUGGER
                        || sop == OP_nop
#endif
                    ) {
                        safe = 0;
                        break;
                    }
                    int32_t get_l = -1;
                    if (sop >= OP_get_loc0 && sop <= OP_get_loc3)
                        get_l = sop - OP_get_loc0;
                    else if (sop == OP_get_loc8)
                        get_l = bc[sp_pos + 1];
                    else if (sop == OP_get_loc)
                        get_l = (int32_t)get_u16(bc + sp_pos + 1);
                    if (get_l == aloc) {
                        uint32_t p1 = sp_pos + (uint32_t)ssz;
                        if (p1 >= bc_len || tc_is_boundary(cu->tc.boundaries, p1)) {
                            safe = 0;
                            break;
                        }
                        int op1 = bc[p1];
                        if (op1 == OP_get_length) {
                            sp_pos = p1 + 1u;
                            continue;
                        }
                        int isz1 = tc_opcode_size(op1);
                        int idx_ok = 0;
                        if (op1 == OP_push_minus1 || (op1 >= OP_push_0 && op1 <= OP_push_7) ||
                            op1 == OP_push_i8 || op1 == OP_push_i16 || op1 == OP_push_i32 ||
                            (op1 >= OP_get_arg0 && op1 <= OP_get_arg3) || op1 == OP_get_arg) {
                            idx_ok = 1;
                        } else if (op1 >= OP_get_loc0 && op1 <= OP_get_loc3) {
                            idx_ok = ((op1 - OP_get_loc0) != aloc);
                        } else if (op1 == OP_get_loc8 && p1 + 2u <= bc_len) {
                            idx_ok = ((int32_t)bc[p1 + 1u] != aloc);
                        } else if (op1 == OP_get_loc && p1 + 3u <= bc_len) {
                            idx_ok = ((int32_t)get_u16(bc + p1 + 1u) != aloc);
                        }
                        uint32_t p2 = p1 + (uint32_t)isz1;
                        if (idx_ok && isz1 > 0 && p2 < bc_len &&
                            !tc_is_boundary(cu->tc.boundaries, p2) && bc[p2] == OP_get_array_el) {
                            sp_pos = p2 + 1u;
                            continue;
                        }
                        safe = 0;
                        break;
                    }
                    int32_t ref1 = -1, ref2 = -1;
                    if (sop >= OP_put_loc0 && sop <= OP_put_loc3)
                        ref1 = sop - OP_put_loc0;
                    else if (sop >= OP_set_loc0 && sop <= OP_set_loc3)
                        ref1 = sop - OP_set_loc0;
                    else if (sop == OP_put_loc8 || sop == OP_set_loc8 || sop == OP_inc_loc ||
                             sop == OP_dec_loc || sop == OP_add_loc)
                        ref1 = bc[sp_pos + 1];
                    else if (sop == OP_put_loc || sop == OP_set_loc || sop == OP_get_loc_check ||
                             sop == OP_put_loc_check || sop == OP_put_loc_check_init ||
                             sop == OP_set_loc_uninitialized)
                        ref1 = (int32_t)get_u16(bc + sp_pos + 1);
                    else if (sop == OP_get_loc0_loc1) {
                        ref1 = 0;
                        ref2 = 1;
                    }
                    if (ref1 == aloc || ref2 == aloc) {
                        safe = 0;
                        break;
                    }
                    sp_pos += (uint32_t)ssz;
                }
                if (safe) {
                    cu->elide_args_loc = aloc;
                    cu->elide_args_start = rstart;
                    cu->elide_args_end = put_end;
                    if (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) {
                        cu->elide_args_is_mapped = 1;
                        cu->tc.has_mapped_args = 0;
                        cu->has_arg_mut = 0;
                        if (cu->tc.aliased_loc_mask == 0 && !cu->tc.has_high_loc_alias &&
                            cu->tc.aliased_arg_mask == 0 && !cu->tc.has_high_arg_alias) {
                            cu->has_aliased_slots = 0;
                            cu->tc.can_borrow_base = (!cu->is_coro || !cu->has_catch);
                        }
                    }
                }
            }
        }
    }
    if (cu->args_special_cnt > (uint32_t)(cu->elide_args_loc >= 0 ? 1u : 0u))
        cu->has_special_obj = 1;

    /* G8-4: Pre-allocate target labels for fused `OP_iterator_next + OP_await + OP_iterator_get_value_done`! */
    if (cu->is_coro) {
        for (uint32_t fp = 0; fp + 3u <= bc_len;) {
            int fop = bc[fp];
            int fsz = tc_opcode_size(fop);
            if (fsz <= 0 || fp + (uint32_t)fsz > bc_len)
                break;
            if (fop == OP_iterator_next && fp + 3u < bc_len && bc[fp + 1u] == OP_await &&
                bc[fp + 2u] == OP_iterator_get_value_done &&
                !tc_is_boundary(cu->tc.boundaries, fp + 1u) &&
                !tc_is_boundary(cu->tc.boundaries, fp + 2u)) {
                uint32_t after_gvd = fp + 3u;
                if (cu->tc.pc_labels[after_gvd] < 0)
                    cu->tc.pc_labels[after_gvd] = tb_new_label(c);
                cu->tc.boundaries[after_gvd >> 3] |= (uint8_t)(1u << (after_gvd & 7u));
            }
            if (fop == OP_dup3 && fp + 7u < bc_len && bc[fp + 1u] == OP_drop &&
                bc[fp + 2u] == OP_call_method && get_u16(bc + fp + 3u) == 0u &&
                bc[fp + 5u] == OP_await && bc[fp + 6u] == OP_iterator_get_value_done &&
                !tc_is_boundary(cu->tc.boundaries, fp + 1u) &&
                !tc_is_boundary(cu->tc.boundaries, fp + 2u)) {
                uint32_t t_cm = fp + 2u, t_aw = fp + 5u, t_end = fp + 7u;
                if (cu->tc.pc_labels[t_cm] < 0)
                    cu->tc.pc_labels[t_cm] = tb_new_label(c);
                if (cu->tc.pc_labels[t_aw] < 0)
                    cu->tc.pc_labels[t_aw] = tb_new_label(c);
                if (cu->tc.pc_labels[t_end] < 0)
                    cu->tc.pc_labels[t_end] = tb_new_label(c);
                cu->tc.boundaries[t_cm >> 3] |= (uint8_t)(1u << (t_cm & 7u));
                cu->tc.boundaries[t_aw >> 3] |= (uint8_t)(1u << (t_aw & 7u));
                cu->tc.boundaries[t_end >> 3] |= (uint8_t)(1u << (t_end & 7u));
            }
            fp += (uint32_t)fsz;
        }
    }

    if (cu->force_no_spec && !cu->is_coro && cu->elide_rest_loc < 0 && cu->elide_args_loc < 0) {
        /* Ensure every potential speculative deopt resume PC is a clean stack-flushed label in ns_jc! */
        for (uint32_t dp = 0; dp < bc_len;) {
            int dop = bc[dp], dsz = tc_opcode_size(dop);
            if (dsz <= 0 || dp + (uint32_t)dsz > bc_len)
                break;
            if (cu->tc.backedge_tgts[dp >> 3] & (1u << (dp & 7))) {
                cu->tc.boundaries[dp >> 3] |= (uint8_t)(1u << (dp & 7));
                if (cu->tc.pc_labels[dp] < 0)
                    cu->tc.pc_labels[dp] = tb_new_label(c);
            }
            uint32_t r_pc = UINT32_MAX;
            if (dop == OP_inc_loc || dop == OP_dec_loc || dop == OP_add_loc || dop == OP_add ||
                dop == OP_sub || dop == OP_get_length || dop == OP_get_field ||
                dop == OP_get_field2) {
                r_pc = dp + (uint32_t)dsz;
            } else {
                int gb = 0;
                uint32_t gl = 0, gs = 0;
                if (tc_decode_get_slot(bc, dp, &gb, &gl, &gs) && dp + gs + 1u < bc_len) {
                    int nop1 = bc[dp + gs];
                    if (nop1 == OP_inc || nop1 == OP_dec || nop1 == OP_post_inc ||
                        nop1 == OP_post_dec) {
                        int sb2 = 0;
                        uint32_t sl2 = 0, ss2 = 0;
                        int is_p = (nop1 == OP_post_inc || nop1 == OP_post_dec);
                        if (is_p ? tc_decode_put_slot(bc, dp + gs + 1u, &sb2, &sl2, &ss2)
                                 : tc_decode_set_slot(bc, dp + gs + 1u, &sb2, &sl2, &ss2)) {
                            r_pc = dp + gs + 1u + ss2;
                        }
                    }
                }
            }
            if (r_pc < bc_len) {
                cu->tc.boundaries[r_pc >> 3] |= (uint8_t)(1u << (r_pc & 7));
                if (cu->tc.pc_labels[r_pc] < 0)
                    cu->tc.pc_labels[r_pc] = tb_new_label(c);
            }
            dp += (uint32_t)dsz;
        }
    }
    if (cu->sp_h) {
        if (cu->sp_valid && (!cu->is_coro || (!cu->has_catch && bc_len <= 512u)) &&
            cu->elide_rest_loc < 0 && cu->elide_args_loc < 0 && bc_len <= 16384u) {
            (void)tc_dfg_lite_analyze_v2(ctx, jrt, &cu->tc, b, bc, bc_len, cu->sp_h, tc_op_npop,
                                         tc_op_npush, cu->tier, cu->force_no_spec,
#ifdef QJS_PROPERTY_IC
                                         cu->ic_slab,
#endif
                                         &cu->dfg);
        }
    }

#ifdef QJS_PROPERTY_IC
    if (cu->tier >= 2 && !cu->force_no_spec && cu->sp_h && cu->sp_valid && !cu->is_coro &&
        cu->elide_rest_loc < 0 && cu->elide_args_loc < 0 && !cu->tc.has_mapped_args &&
        cu->ic_slab && ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED &&
        ctx->rt->property_ic_epoch != 0 && bc_len <= 960u) {
        const uint32_t min_lbbv_ops = (bc_len <= 420u) ? 2u : 3u;
        for (uint32_t p = 0; p + 6u <= bc_len && cu->lbbv_blk_cnt < TJIT_LBBV_MAX_BLKS &&
                             cu->lbbv_ver_cnt + 3u <= TJIT_LBBV_MAX_VERS;) {
            int op0 = bc[p], sz0 = tc_opcode_size(op0);
            if (sz0 <= 0 || p + (uint32_t)sz0 > bc_len)
                break;
            if (cu->sp_h[p] != 0) {
                p += (uint32_t)sz0;
                continue;
            }
            int in_excl = 0;
            for (uint32_t oi = 0; oi < cu->obj_plan_cnt && !in_excl; oi++)
                if (cu->obj_plans[oi].count > 0u && p >= cu->obj_plans[oi].obj_pos &&
                    p <= cu->obj_plans[oi].def_pos[cu->obj_plans[oi].count - 1])
                    in_excl = 1;
            if (in_excl) {
                p += (uint32_t)sz0;
                continue;
            }

            int rb0 = 0;
            uint32_t ridx0 = 0, rsz0 = 0;
            int sid = -1;
            uint32_t g0 = 0;
            if (op0 == OP_push_this && p + 6u <= bc_len &&
                !tc_is_boundary(cu->tc.boundaries, p + 1u) &&
                (bc[p + 1u] == OP_get_field || bc[p + 1u] == OP_get_field2)) {
                sid = 12;
                g0 = p + 1u;
            } else if (tc_decode_get_slot(bc, p, &rb0, &ridx0, &rsz0) && p + rsz0 + 5u <= bc_len &&
                       !tc_is_boundary(cu->tc.boundaries, p + rsz0) &&
                       (bc[p + rsz0] == OP_get_field || bc[p + rsz0] == OP_get_field2)) {
                int is_a = (rb0 == X_R15);
                if (is_a ? (ridx0 < 4u && !(cu->tc.aliased_arg_mask & (1ULL << ridx0)))
                         : (ridx0 < 8u && !(cu->tc.aliased_loc_mask & (1ULL << ridx0)))) {
                    sid = (int)(is_a ? (8u + ridx0) : ridx0);
                    g0 = p + rsz0;
                }
            }
            if (sid >= 0 && sid < 12 && bc[g0] == OP_get_field2) {
                if (tc_try_prepare_cca_stub(ctx, jrt, get_u32(bc + g0 + 1)) ||
                    tc_try_prepare_arr_pop_push_stub(ctx, jrt, get_u32(bc + g0 + 1), 0) ||
                    tc_try_prepare_arr_pop_push_stub(ctx, jrt, get_u32(bc + g0 + 1), 1))
                    sid = -1;
            }

            JSPropertyICSite *asite =
                (sid >= 0 && (g0 >> 2) < cu->ic_slab->map_count) ? cu->ic_slab->map[g0 >> 2] : NULL;
            if (sid >= 0 && tjit_ic_is_site_ptr(asite) && !asite->megamorphic &&
                asite->count >= 2u && asite->count <= 3u && asite->primary.shape &&
                (asite->primary.shape->is_hashed & 1) &&
                (!cu->dfg.valid || cu->dfg.label_xmm_mask[p] == 0)) {
                uint8_t n_sh = asite->count;
                JSShape *shs[3] = {NULL, NULL, NULL};
                int sh_ok = 1;
                shs[0] = asite->primary.shape;
                if (asite->primary.kind != JS_IC_OWN && asite->primary.kind != JS_IC_PROTO &&
                    asite->primary.kind != JS_IC_UNSET)
                    sh_ok = 0;
                for (uint8_t w = 1; w < n_sh && sh_ok; w++) {
                    if (!asite->secondary || !asite->secondary[w - 1].shape ||
                        !(asite->secondary[w - 1].shape->is_hashed & 1)) {
                        sh_ok = 0;
                        break;
                    }
                    uint32_t sk = asite->secondary[w - 1].kind;
                    if (sk != JS_IC_OWN && sk != JS_IC_PROTO && sk != JS_IC_UNSET) {
                        sh_ok = 0;
                        break;
                    }
                    shs[w] = asite->secondary[w - 1].shape;
                }
                uint32_t atom0 = get_u32(bc + g0 + 1);
                uint8_t has_str_v = (sh_ok && n_sh <= 2u && (sid < 12 || b->is_strict_mode) &&
                                     bc[g0] == OP_get_field && tc_lbbv_str_can_fold(ctx, atom0))
                                        ? 1u
                                        : 0u;
                if (sh_ok) {
                    uint32_t best_hi = 0;
                    uint8_t best_uncond = 0, best_ep_exo = 0, best_put_rep = 0,
                            best_str = has_str_v;
                    uint32_t cur_fops = 0, non_dfg_fops = 0;
                    uint8_t cur_ep_exo = 0, cur_put_rep = 0, cur_str = has_str_v;

                    for (uint32_t q = p; q < bc_len && (q - p) <= 96u;) {
                        if (q > p &&
                            (tc_is_boundary(cu->tc.boundaries, q) || cu->tc.pc_labels[q] >= 0))
                            break;
                        int qop = bc[q], qsz = tc_opcode_size(qop);
                        if (qsz <= 0 || q + (uint32_t)qsz > bc_len)
                            break;
                        /* Check if `q` is a focus_sid get_field/2 or put_field pattern */
                        int q_rb = 0;
                        uint32_t q_idx = 0, q_rsz = 0;
                        int is_focus_push = 0;
                        uint32_t q_after_push = 0;
                        if (sid == 12 && qop == OP_push_this) {
                            is_focus_push = 1;
                            q_after_push = q + 1u;
                        } else if (sid < 12 && tc_decode_get_slot(bc, q, &q_rb, &q_idx, &q_rsz) &&
                                   ((q_rb == X_R15) ? (int)(8u + q_idx) : (int)q_idx) == sid) {
                            is_focus_push = 1;
                            q_after_push = q + q_rsz;
                        }
                        if (is_focus_push && q_after_push + 5u <= bc_len &&
                            !tc_is_boundary(cu->tc.boundaries, q_after_push) &&
                            (bc[q_after_push] == OP_get_field ||
                             bc[q_after_push] == OP_get_field2)) {
                            int q_f2 = (bc[q_after_push] == OP_get_field2);
                            uint32_t qat = get_u32(bc + q_after_push + 1);
                            int all_w_ok = 1;
                            for (uint8_t w = 0; w < n_sh; w++) {
                                int rk = tc_lbbv_resolve_shape_get(shs[w], qat, NULL, NULL);
                                if (rk == TJIT_LBBV_NONE) {
                                    all_w_ok = 0;
                                    break;
                                }
                                if (rk == TJIT_LBBV_PROTO || rk == TJIT_LBBV_UNSET)
                                    cur_ep_exo = 1u;
                            }
                            if (all_w_ok) {
                                if (cur_str && (q_f2 || !tc_lbbv_str_can_fold(ctx, qat)))
                                    cur_str = 0u;
                                cur_fops++;
                                if (!cu->dfg.valid || cu->dfg.elide_gf_slot[q_after_push] == 0)
                                    non_dfg_fops++;
                                q = q_after_push + 5u;
                                if (cu->sp_h[q] == 0 && cur_fops >= min_lbbv_ops &&
                                    (!cu->dfg.valid || cu->dfg.label_xmm_mask[q] == 0)) {
                                    best_hi = q;
                                    best_uncond = 0;
                                    best_ep_exo = cur_ep_exo;
                                    best_put_rep = cur_put_rep;
                                    best_str = cur_str;
                                }
                                continue;
                            }
                        }
                        /* Check focus_sid + simple value + OP_put_field replace */
                        if (is_focus_push && cu->sp_h[q] == 0 && q_after_push < bc_len &&
                            !tc_is_boundary(cu->tc.boundaries, q_after_push)) {
                            int vop = bc[q_after_push], vsz = tc_opcode_size(vop);
                            int v_clean =
                                ((vop >= OP_push_minus1 && vop <= OP_push_7) || vop == OP_push_i8 ||
                                 vop == OP_push_i16 || vop == OP_push_i32 || vop == OP_push_true ||
                                 vop == OP_push_false || vop == OP_null || vop == OP_undefined ||
                                 vop == OP_push_const8 || vop == OP_push_const);
                            if (!v_clean) {
                                int vrb = 0;
                                uint32_t vri = 0, vrs = 0;
                                if (tc_decode_get_slot(bc, q_after_push, &vrb, &vri, &vrs))
                                    v_clean = 1;
                            }
                            uint32_t pf_q = q_after_push + (uint32_t)vsz;
                            if (v_clean && vsz > 0 && pf_q + 5u <= bc_len &&
                                !tc_is_boundary(cu->tc.boundaries, pf_q) &&
                                bc[pf_q] == OP_put_field) {
                                uint32_t pat = get_u32(bc + pf_q + 1);
                                int all_put_ok = 1;
                                for (uint8_t w = 0; w < n_sh; w++) {
                                    if (tc_lbbv_resolve_shape_put(shs[w], pat, NULL) !=
                                        TJIT_LBBV_REPLACE) {
                                        all_put_ok = 0;
                                        break;
                                    }
                                }
                                if (all_put_ok) {
                                    cur_str = 0u;
                                    cur_put_rep = 1u;
                                    cur_ep_exo = 1u;
                                    cur_fops++;
                                    non_dfg_fops++;
                                    q = pf_q + 5u;
                                    if (cu->sp_h[q] == 0 && cur_fops >= min_lbbv_ops &&
                                        (!cu->dfg.valid || cu->dfg.label_xmm_mask[q] == 0)) {
                                        best_hi = q;
                                        best_uncond = 0;
                                        best_ep_exo = cur_ep_exo;
                                        best_put_rep = cur_put_rep;
                                        best_str = 0u;
                                    }
                                    continue;
                                }
                            }
                        }

                        /* Reject mutating/aliasing/complex opcodes inside the versioned sub-block */
                        if (qop == OP_call0 || qop == OP_call1 || qop == OP_call2 ||
                            qop == OP_call3 || qop == OP_call || qop == OP_call_method ||
                            qop == OP_tail_call || qop == OP_tail_call_method ||
                            qop == OP_call_constructor || qop == OP_eval || qop == OP_apply ||
                            qop == OP_array_from || qop == OP_put_field || qop == OP_put_array_el ||
                            qop == OP_delete || qop == OP_delete_var || qop == OP_define_field ||
                            qop == OP_define_method || qop == OP_define_class ||
                            qop == OP_private_symbol || qop == OP_get_private_field ||
                            qop == OP_put_private_field || qop == OP_define_private_field ||
                            qop == OP_private_in || qop == OP_check_brand || qop == OP_add_brand ||
                            qop == OP_set_proto || qop == OP_set_name_computed ||
                            qop == OP_set_home_object || qop == OP_object || qop == OP_fclosure ||
                            qop == OP_fclosure8 || qop == OP_regexp || qop == OP_gosub ||
                            qop == OP_ret || qop == OP_catch || qop == OP_throw ||
                            qop == OP_throw_error || qop == OP_for_in_start ||
                            qop == OP_for_of_start || qop == OP_for_of_next ||
                            qop == OP_iterator_next || qop == OP_special_object)
                            break;
                        if (qop == OP_get_field || qop == OP_get_field2) {
                            JSPropertyICSite *osite = ((q >> 2) < cu->ic_slab->map_count)
                                                          ? cu->ic_slab->map[q >> 2]
                                                          : NULL;
                            if (!tjit_ic_is_site_ptr(osite) || osite->megamorphic ||
                                osite->count == 0 || tc_pic_site_has_getter(osite))
                                break;
                        }
                        /* Reject writes to focus_sid */
                        if (sid < 12) {
                            int wrb = 0;
                            uint32_t widx = 0, wsz = 0;
                            if (tc_decode_put_slot(bc, q, &wrb, &widx, &wsz) ||
                                tc_decode_set_slot(bc, q, &wrb, &widx, &wsz)) {
                                if (((wrb == X_R15) ? (int)(8u + widx) : (int)widx) == sid)
                                    break;
                            }
                            if (!(sid >= 8) &&
                                ((qop == OP_inc_loc || qop == OP_dec_loc || qop == OP_add_loc) &&
                                 bc[q + 1] == sid))
                                break;
                            if (!(sid >= 8) &&
                                ((qop == OP_put_loc_check || qop == OP_put_loc_check_init ||
                                  qop == OP_set_loc_uninitialized) &&
                                 get_u16(bc + q + 1) == sid))
                                break;
                        }
                        /* Handle clean block-ending branch / return */
                        if (qop == OP_return || qop == OP_return_undef || qop == OP_goto8 ||
                            qop == OP_goto16 || qop == OP_goto || qop == OP_if_false8 ||
                            qop == OP_if_false || qop == OP_if_true8 || qop == OP_if_true) {
                            int32_t bt = tc_branch_target(bc, q, qop);
                            uint32_t q_end = q + (uint32_t)qsz;
                            if (bt >= 0 && (uint32_t)bt > p && (uint32_t)bt < q_end)
                                break; /* interior jump */
                            if (cur_fops >= min_lbbv_ops && (q_end >= bc_len || !cu->dfg.valid ||
                                                             cu->dfg.label_xmm_mask[q_end] == 0)) {
                                if (bt >= 0 && (uint32_t)bt < bc_len) {
                                    if (cu->tc.pc_labels[bt] < 0)
                                        cu->tc.pc_labels[bt] = tb_new_label(c);
                                    cu->tc.boundaries[bt >> 3] |= (uint8_t)(1u << (bt & 7));
                                }
                                best_hi = q_end;
                                best_uncond =
                                    (qop == OP_return || qop == OP_return_undef ||
                                     qop == OP_goto8 || qop == OP_goto16 || qop == OP_goto)
                                        ? 1u
                                        : 0u;
                                best_ep_exo = cur_ep_exo;
                                best_put_rep = cur_put_rep;
                                best_str = cur_str;
                            }
                            break;
                        }
                        q += (uint32_t)qsz;
                        if (q < bc_len && cu->sp_h[q] == 0 && cur_fops >= min_lbbv_ops &&
                            (!cu->dfg.valid || cu->dfg.label_xmm_mask[q] == 0)) {
                            best_hi = q;
                            best_uncond = 0;
                            best_ep_exo = cur_ep_exo;
                            best_put_rep = cur_put_rep;
                            best_str = cur_str;
                        }
                    }

                    if (best_hi > p && cu->lbbv_ver_cnt + n_sh + best_str <= TJIT_LBBV_MAX_VERS) {
                        TJitLbbvBlk *lb = &cu->lbbv_blks[cu->lbbv_blk_cnt++];
                        memset(lb, 0, sizeof(*lb));
                        lb->b_lo = p;
                        lb->b_hi = best_hi;
                        lb->sid = (uint8_t)sid;
                        lb->n_sh = n_sh;
                        lb->has_str_ver = best_str;
                        lb->needs_epoch_exo = best_ep_exo;
                        lb->has_put_replace = best_put_rep;
                        lb->ends_uncond = best_uncond;
                        lb->asite = asite;
                        if (cu->tc.pc_labels[p] < 0)
                            cu->tc.pc_labels[p] = tb_new_label(c);
                        cu->tc.boundaries[p >> 3] |= (uint8_t)(1u << (p & 7));
                        if (best_hi < bc_len) {
                            if (cu->tc.pc_labels[best_hi] < 0)
                                cu->tc.pc_labels[best_hi] = tb_new_label(c);
                            cu->tc.boundaries[best_hi >> 3] |= (uint8_t)(1u << (best_hi & 7));
                        }
                        for (uint8_t w = 0; w < n_sh; w++) {
                            lb->shapes[w] = shs[w];
                            lb->ver_lbls[w] = tb_new_label(c);
                            TJitLbbvVer *lv = &cu->lbbv_vers[cu->lbbv_ver_cnt++];
                            lv->b_lo = p;
                            lv->b_hi = best_hi;
                            lv->sid = (uint8_t)sid;
                            lv->is_str = 0;
                            lv->ends_uncond = best_uncond;
                            lv->shape = shs[w];
                            lv->ver_lbl = lb->ver_lbls[w];
                        }
                        if (best_str) {
                            lb->str_lbl = tb_new_label(c);
                            TJitLbbvVer *lv = &cu->lbbv_vers[cu->lbbv_ver_cnt++];
                            lv->b_lo = p;
                            lv->b_hi = best_hi;
                            lv->sid = (uint8_t)sid;
                            lv->is_str = 1u;
                            lv->ends_uncond = best_uncond;
                            lv->shape = NULL;
                            lv->ver_lbl = lb->str_lbl;
                        }
                        p = best_hi;
                        continue;
                    }
                }
            }
            p += (uint32_t)sz0;
        }
    }
#endif
    if (cu->tier >= 2 && !cu->is_coro && cu->sp_valid && cu->sp_h && jrt &&
        tjit_ensure_direct_call_t2_stub(jrt) != NULL) {
        const TJitCallICSite *pool =
            (cu->prev_jc && cu->prev_jc->call_ic_cnt > 0 && jrt->call_ic_pool)
                ? (const TJitCallICSite *)jrt->call_ic_pool
                : NULL;
        uint32_t win_pcs[16];
        int win_refs[16];
        uint32_t win_n = 0;
        for (uint32_t p0 = 0; p0 < bc_len;) {
            if (tc_is_boundary(cu->tc.boundaries, p0))
                win_n = 0;
            int o0 = bc[p0], s0 = tc_opcode_size(o0);
            if (s0 <= 0 || p0 + (uint32_t)s0 > bc_len)
                break;
            if ((o0 >= OP_call0 && o0 <= OP_call3) || o0 == OP_call || o0 == OP_call_method ||
                o0 == OP_tail_call || o0 == OP_tail_call_method) {
                int is_m = (o0 == OP_call_method || o0 == OP_tail_call_method);
                int is_tail = (o0 == OP_tail_call || o0 == OP_tail_call_method);
                uint32_t argc = (o0 == OP_call || is_m || is_tail) ? get_u16(bc + p0 + 1u)
                                                                   : (uint32_t)(o0 - OP_call0);
                int is_inl = 0;
                for (uint32_t ii = 0; ii < cu->inl_plan_cnt; ii++) {
                    if (cu->inl_plans[ii].call_pos == p0) {
                        is_inl = 1;
                        break;
                    }
                }
                if (!is_inl && argc <= 8u && win_n >= argc) {
                    int site_ok = !(cu->tc.fn_has_cca_get && is_m && argc == 1u);
                    if (site_ok && pool) {
                        for (uint32_t ci = 0; ci < cu->prev_jc->call_ic_cnt; ci++) {
                            const TJitCallICSite *cs = &pool[cu->prev_jc->call_ic_base + ci];
                            if (cs->pc_off == p0) {
                                if (cs->epoch == jrt->bc_free_epoch && cs->count >= 1u) {
                                    for (uint32_t tk = 0; tk < cs->count; tk++) {
                                        JSFunctionBytecode *tcb =
                                            tjit_cic_target_bc(cs->targets[tk]);
                                        if (tcb &&
                                            (!tcb->tjit_code || tcb->tjit_code->disabled ||
                                             !(tcb->tjit_code->flags & TJIT_FLAG_BORROW_DCS))) {
                                            site_ok = 0;
                                            break;
                                        }
                                    }
                                }
                                break;
                            }
                        }
                    }
                    if (site_ok) {
                        uint32_t mode = (uint32_t)is_m;
                        uint32_t mark_from = win_n;
                        if (argc > 0u) {
                            mode |= 2u;
                            mark_from = win_n - argc;
                        }
                        if (win_n >= argc + 1u) {
                            mode |= 4u;
                            mark_from = win_n - argc - 1u;
                            if (is_m && win_n >= argc + 2u) {
                                mode |= 8u;
                                mark_from = win_n - argc - 2u;
                            }
                        }
                        if ((mode & 14u) != 0u) {
                            if (!cu->borrow_push_pcs) {
                                cu->borrow_push_pcs = (uint8_t *)calloc((bc_len + 7u) >> 3, 1);
                                cu->borrow_call_modes = (uint8_t *)calloc(bc_len, 1);
                            }
                            if (cu->borrow_push_pcs && cu->borrow_call_modes) {
                                int overlap = 0;
                                for (uint32_t k = mark_from; k < win_n; k++) {
                                    uint32_t qk = win_pcs[k];
                                    if ((cu->borrow_push_pcs[qk >> 3] >> (qk & 7u)) & 1u) {
                                        overlap = 1;
                                        break;
                                    }
                                }
                                if (!overlap) {
                                    for (uint32_t k = mark_from; k < win_n; k++) {
                                        if (win_refs[k]) {
                                            uint32_t qk = win_pcs[k];
                                            cu->borrow_push_pcs[qk >> 3] |=
                                                (uint8_t)(1u << (qk & 7u));
                                        }
                                    }
                                    cu->borrow_call_modes[p0] = (uint8_t)mode;
                                }
                            }
                        }
                    }
                }
                win_n = 0;
            } else {
                int is_ref = 0;
                if (cu->sp_h[p0] >= 0 && p0 + (uint32_t)s0 < bc_len &&
                    cu->sp_h[p0 + (uint32_t)s0] == cu->sp_h[p0] + 1 &&
                    tc_is_pure_borrow_push_op(cu, p0, &is_ref)) {
                    if (win_n == 16u) {
                        memmove(&win_pcs[0], &win_pcs[1], 15u * sizeof(uint32_t));
                        memmove(&win_refs[0], &win_refs[1], 15u * sizeof(int));
                        win_n = 15u;
                    }
                    win_pcs[win_n] = p0;
                    win_refs[win_n] = is_ref;
                    win_n++;
                } else {
                    win_n = 0;
                }
            }
            p0 += (uint32_t)s0;
        }
    }
    if (!cu->is_coro && cu->has_js_call && jrt) {
        int all_nb = 0, thin_ok = 0;
        const TJitCallICSite *sc_pool =
            (cu->tier >= 2 && cu->prev_jc && cu->prev_jc->call_ic_cnt > 0 && jrt->call_ic_pool)
                ? (const TJitCallICSite *)jrt->call_ic_pool
                : NULL;
        uint8_t *inl_bits = NULL;
        if (cu->inl_plan_cnt > 0) {
            inl_bits = (uint8_t *)calloc((bc_len + 7u) >> 3, 1);
            if (inl_bits) {
                for (uint32_t ii = 0; ii < cu->inl_plan_cnt; ii++) {
                    uint32_t ipos = cu->inl_plans[ii].call_pos;
                    if (ipos < bc_len)
                        inl_bits[ipos >> 3] |= (uint8_t)(1u << (ipos & 7u));
                }
            }
        }
        int can_emit_self =
            (cu->tier >= 2 && !cu->force_no_spec && cu->sp_valid && cu->sp_h &&
             !cu->real_uses_this && !cu->has_arg_mut && !cu->has_fclosure && !cu->has_catch &&
             !cu->has_catch_op && !cu->has_special_obj && cu->elide_args_loc < 0 &&
             cu->elide_rest_loc < 0 && cu->max_inl_slots == 0 && b->arg_count <= 4 &&
             b->var_count <= 8 && b->stack_size <= 16 &&
             tjit_ensure_direct_call_stub(jrt) != NULL &&
             tjit_ensure_folded_ret_tail_stub(jrt) != NULL &&
             tjit_ensure_folded_shared_epilogue_stub(jrt) != NULL && jrt->dcs_lanes[5] != NULL);
        uint8_t *sp_bits = can_emit_self ? (uint8_t *)calloc((bc_len + 7u) >> 3, 1) : NULL;
        uint8_t *sc_modes = can_emit_self ? (uint8_t *)calloc(bc_len, 1) : NULL;
        uint32_t n_sc = tjit_prescan_self_call_sites(
            b, bc, bc_len, cu->tc.boundaries, cu->tc.pc_labels, sc_pool, cu->prev_jc,
            jrt->bc_free_epoch, inl_bits, sp_bits, sc_modes, &all_nb, &thin_ok);
        free(inl_bits);
        cu->self_call_site_cnt = n_sc;
        if (can_emit_self && n_sc > 0u && all_nb && sp_bits && sc_modes) {
            if (cu->borrow_push_pcs) {
                uint32_t nbytes = (bc_len + 7u) >> 3;
                for (uint32_t bi = 0; bi < nbytes; bi++)
                    cu->borrow_push_pcs[bi] &= (uint8_t)~sp_bits[bi];
            }
            cu->self_push_pcs = sp_bits;
            cu->self_call_modes = sc_modes;
            cu->has_self_fast_entry = 1;
            cu->use_thin_self_st = thin_ok ? 1 : 0;
            cu->self_fast_entry_lbl = tb_new_label(&cu->tc.code);
            if (b->var_count == 0 && !cu->has_loop_backedge && cu->dfg.loop_cnt == 0 &&
                cu->lbbv_blk_cnt == 0)
                cu->self_tco_lbl = tb_new_label(&cu->tc.code);
            if (cu->use_thin_self_st)
                cu->thin_mat_lbl = tb_new_label(&cu->tc.code);
        } else {
            free(sp_bits);
            free(sc_modes);
        }
    }
    for (int i = 0; i < 12; i++)
        cu->tc.dfg_slot_xmm[i] = cu->dfg.valid ? cu->dfg.slot_xmm[i] : -1;
    cu->tc.dfg_res_xmm_mask = cu->dfg.valid ? cu->dfg.res_xmm_mask : 0u;
}
