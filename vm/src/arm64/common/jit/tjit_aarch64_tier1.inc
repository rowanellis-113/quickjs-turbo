/*
 * QuickJS-Turbo Three-Tier Light-JIT — AArch64 (ARM64 / AAPCS64) Tier-1 Baseline Compiler
 *
 * Compiles QuickJS bytecode functions (normal, generator, async, async-generator) into
 * strict-W^X 32-bit fixed-width AArch64 machine code sharing the pure-C TJIT runtime,
 * pools, DataIC/GlobalCell/Ctor/InstanceOf caches, CFunc fast bridge, OSR & coroutine resume.
 *
 * Pinned Callee-Saved Register Contract (tjit_abi_aarch64.h):
 *   X19 (A64_TJIT_ST)    : TJitState *st
 *   X20 (A64_TJIT_CTX)   : JSContext *ctx
 *   X21 (A64_TJIT_SP)    : JSValue *sp (live 16B operand stack cursor)
 *   X22 (A64_TJIT_LOC)   : JSValue *var_buf (locals)
 *   X23 (A64_TJIT_ARG)   : JSValue *arg_buf (arguments)
 *   X24 (A64_TJIT_CPOOL) : JSValue *cpool (constant pool)
 *   X25 (A64_TJIT_BC)    : const uint8_t *byte_code_buf (for 1-insn PC materialization)
 *   X26                  : JSFunctionBytecode *b
 */

enum {
    A64_COLD_FREE_VAL = 0,
    A64_COLD_HELPER0,
    A64_COLD_HELPER0_U32,
    A64_COLD_HELPER0_PTR,
    A64_COLD_HELPER2_U32,
    A64_COLD_HELPER2_U32_PTR,
    A64_COLD_HELPER3_VAR,
    A64_COLD_INTERRUPT,
    A64_COLD_TO_BOOL_BR,
    A64_COLD_POLY_GET,
    A64_COLD_POLY_PUT,
};

typedef struct A64ColdStub {
    uint8_t kind;
    uint8_t u_reg;
    uint8_t tag_reg;
    uint8_t is_false_br;
    int32_t stub_lbl;
    int32_t resume_lbl;
    int32_t branch_lbl;
    uint32_t pc_off;
    uint32_t arg1;
    uint32_t arg2;
    void *ptr_arg;
    void *fn_ptr;
} A64ColdStub;

typedef struct A64ElidePlan {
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
} A64ElidePlan;

static inline int a64_is_boundary(const uint8_t *boundaries, uint32_t pos)
{
    return (boundaries[pos >> 3] & (1u << (pos & 7u))) != 0;
}

static void a64_detect_elide_rest_and_args(
    JSContext *ctx, const JSFunctionBytecode *b, const uint8_t *bc, uint32_t bc_len,
    const uint8_t *boundaries, int is_coro, int force_no_spec, int has_loop_backedge,
    int has_fclosure, int has_catch, int has_op_rest, uint32_t args_special_cnt, int raw_arg_mut,
    int *p_has_mapped_args, int *p_has_arg_mut, A64ElidePlan *out)
{
    memset(out, 0, sizeof(*out));
    out->elide_rest_loc = -1;
    out->elide_rest_kind = -1;
    out->elide_args_loc = -1;
    if (is_coro || force_no_spec)
        return;

    /* Scan past stack-neutral local prologue (OP_set_loc_uninitialized, OP_push_this + OP_put_loc*) */
    uint32_t rstart = 0;
    int32_t prolog_loc_mask = 0;
    while (rstart < bc_len && !a64_is_boundary(boundaries, rstart)) {
        uint8_t pr_op = bc[rstart];
        if (pr_op == OP_set_loc_uninitialized && rstart + 3u <= bc_len) {
            uint32_t u_idx = get_u16(bc + rstart + 1u);
            if (u_idx < 30u)
                prolog_loc_mask |= (1 << u_idx);
            else
                prolog_loc_mask = -1;
            rstart += 3u;
        } else if (pr_op == OP_push_this && rstart + 2u <= bc_len &&
                   !a64_is_boundary(boundaries, rstart + 1u)) {
            uint8_t pl_op = bc[rstart + 1u];
            if (pl_op >= OP_put_loc0 && pl_op <= OP_put_loc3) {
                prolog_loc_mask |= (1 << (pl_op - OP_put_loc0));
                rstart += 2u;
            } else if (pl_op == OP_put_loc8 && rstart + 3u <= bc_len) {
                uint32_t u_idx = bc[rstart + 2u];
                if (u_idx < 30u)
                    prolog_loc_mask |= (1 << u_idx);
                else
                    prolog_loc_mask = -1;
                rstart += 3u;
            } else if (pl_op == OP_put_loc && rstart + 4u <= bc_len) {
                uint32_t u_idx = get_u16(bc + rstart + 2u);
                if (u_idx < 30u)
                    prolog_loc_mask |= (1 << u_idx);
                else
                    prolog_loc_mask = -1;
                rstart += 4u;
            } else {
                break;
            }
        } else {
            break;
        }
    }

    /* 1. Zero-allocation rest spread forwarding (`(...rest) => target(...rest)`). */
    if (rstart + 10u <= bc_len && bc[rstart] == OP_rest && !a64_is_boundary(boundaries, rstart) &&
        !a64_is_boundary(boundaries, rstart + 3u)) {
        uint32_t rfirst = get_u16(bc + rstart + 1u);
        uint8_t pop0 = bc[rstart + 3u];
        int32_t rloc = -1, rkind = -1;
        uint32_t put_end = 0;
        if (pop0 >= OP_put_loc0 && pop0 <= OP_put_loc3) {
            rloc = (int32_t)(pop0 - OP_put_loc0);
            rkind = 0;
            put_end = rstart + 4u;
        } else if (pop0 == OP_put_loc8 && rstart + 5u <= bc_len) {
            rloc = (int32_t)bc[rstart + 4u];
            rkind = 0;
            put_end = rstart + 5u;
        } else if (pop0 == OP_put_loc && rstart + 6u <= bc_len) {
            rloc = (int32_t)get_u16(bc + rstart + 4u);
            rkind = 0;
            put_end = rstart + 6u;
        } else if (pop0 >= OP_put_arg0 && pop0 <= OP_put_arg3) {
            rloc = (int32_t)(pop0 - OP_put_arg0);
            rkind = 1;
            put_end = rstart + 4u;
        } else if (pop0 == OP_put_arg && rstart + 6u <= bc_len) {
            rloc = (int32_t)get_u16(bc + rstart + 4u);
            rkind = 1;
            put_end = rstart + 6u;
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
        for (uint32_t kb = rstart + 1u; kb < put_end && !cap_bad; kb++) {
            if (a64_is_boundary(boundaries, kb))
                cap_bad = 1;
        }
        if (rloc >= 0 && !cap_bad && !has_loop_backedge && rfirst <= 16u && !(*p_has_mapped_args) &&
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
                    sop == OP_close_loc || sop == OP_special_object || sop == OP_init_ctor ||
                    sop == OP_using_dispose || sop == OP_using_dispose_async ||
                    sop == OP_with_get_var || sop == OP_with_put_var || sop == OP_with_delete_var ||
                    sop == OP_with_make_ref || sop == OP_with_get_ref
#ifdef QJS_DEBUGGER
                    || sop == OP_nop
#endif
                ) {
                    safe = 0;
                    break;
                }
                if (sop == OP_array_from && sp_pos + 3u < bc_len &&
                    get_u16(bc + sp_pos + 1u) == 0u) {
                    uint32_t p1 = sp_pos + 3u;
                    if (p1 + 1u < bc_len && !a64_is_boundary(boundaries, p1) &&
                        bc[p1] == OP_push_0) {
                        uint32_t p2 = p1 + 1u;
                        if (p2 < bc_len && !a64_is_boundary(boundaries, p2)) {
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
                                    gref = (int32_t)get_u16(bc + p2 + 1u);
                                    gsz = 3u;
                                }
                            } else {
                                if (gop >= OP_get_arg0 && gop <= OP_get_arg3) {
                                    gref = gop - OP_get_arg0;
                                    gsz = 1u;
                                } else if (gop == OP_get_arg && p2 + 3u <= bc_len) {
                                    gref = (int32_t)get_u16(bc + p2 + 1u);
                                    gsz = 3u;
                                }
                            }
                            uint32_t p3 = p2 + gsz;
                            if (gref == rloc && gsz > 0u && p3 + 6u <= bc_len &&
                                !a64_is_boundary(boundaries, p3) && bc[p3] == OP_append &&
                                !a64_is_boundary(boundaries, p3 + 1u) && bc[p3 + 1u] == OP_drop) {
                                uint32_t p4 = p3 + 2u;
                                if (p4 + 5u <= bc_len && !a64_is_boundary(boundaries, p4) &&
                                    bc[p4] == OP_undefined &&
                                    !a64_is_boundary(boundaries, p4 + 1u) &&
                                    bc[p4 + 1u] == OP_swap &&
                                    !a64_is_boundary(boundaries, p4 + 2u) &&
                                    bc[p4 + 2u] == OP_apply && get_u16(bc + p4 + 3u) == 0u) {
                                    spread_src_pos = p2;
                                    spread_seq_start = sp_pos;
                                    spread_seq_end = p4 + 5u;
                                    spread_is_method = 0u;
                                } else if (p4 + 4u <= bc_len && !a64_is_boundary(boundaries, p4) &&
                                           bc[p4] == OP_perm3 &&
                                           !a64_is_boundary(boundaries, p4 + 1u) &&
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
                        ref1 = bc[sp_pos + 1u];
                    else if (sop == OP_get_loc || sop == OP_put_loc || sop == OP_set_loc ||
                             sop == OP_get_loc_check || sop == OP_put_loc_check ||
                             sop == OP_put_loc_check_init || sop == OP_set_loc_uninitialized)
                        ref1 = (int32_t)get_u16(bc + sp_pos + 1u);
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
                        ref1 = (int32_t)get_u16(bc + sp_pos + 1u);
                }
                if (ref1 == rloc || ref2 == rloc) {
                    rloc_uses++;
                    rloc_use_pos = sp_pos;
                }
                sp_pos += (uint32_t)ssz;
            }
            if (safe && rloc_uses == 1u && rloc_use_pos == spread_src_pos &&
                spread_seq_end > spread_seq_start) {
                out->elide_rest_loc = rloc;
                out->elide_rest_kind = rkind;
                out->elide_rest_first = rfirst;
                out->elide_rest_start = rstart;
                out->elide_rest_end = put_end;
                out->elide_rest_apply_start = spread_seq_start;
                out->elide_rest_apply_end = spread_seq_end;
                out->elide_rest_is_method = spread_is_method;
                if (rkind == 1 && *p_has_arg_mut) {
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
                        (*p_has_mapped_args || tjit_callee_child_mutates_captured_arg(b) ||
                         (!b->vardefs && has_fclosure)))
                        rem_mut = 1;
                    *p_has_arg_mut = rem_mut;
                }
            }
        }
    }

    /* 2. Zero-allocation scalar replacement of non-escaping `arguments` (`arguments.length` + `arguments[i]`). */
    if (out->elide_rest_loc < 0 && !has_fclosure && !has_catch && !has_op_rest && !raw_arg_mut &&
        tjit_object_proto_has_no_user_accessors(ctx) && rstart + 3u <= bc_len &&
        bc[rstart] == OP_special_object && !a64_is_boundary(boundaries, rstart) &&
        !a64_is_boundary(boundaries, rstart + 2u)) {
        uint8_t sarg = bc[rstart + 1u];
        if (sarg == OP_SPECIAL_OBJECT_ARGUMENTS ||
            (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS && args_special_cnt == 1u)) {
            uint8_t pop0 = bc[rstart + 2u];
            int32_t aloc = -1;
            uint32_t put_end = 0;
            if (pop0 >= OP_put_loc0 && pop0 <= OP_put_loc3) {
                aloc = (int32_t)(pop0 - OP_put_loc0);
                put_end = rstart + 3u;
            } else if (pop0 == OP_put_loc8 && rstart + 4u <= bc_len) {
                aloc = (int32_t)bc[rstart + 3u];
                put_end = rstart + 4u;
            } else if (pop0 == OP_put_loc && rstart + 5u <= bc_len) {
                aloc = (int32_t)get_u16(bc + rstart + 3u);
                put_end = rstart + 5u;
            }
            int cap_bad = 0;
            if (aloc < 0 || aloc >= 1023 || prolog_loc_mask < 0 ||
                (aloc < 30 && (prolog_loc_mask & (1 << aloc))))
                cap_bad = 1;
            if (!cap_bad && b->vardefs && aloc < b->var_count &&
                b->vardefs[b->arg_count + aloc].is_captured)
                cap_bad = 1;
            for (uint32_t kb = rstart + 1u; kb < put_end && !cap_bad; kb++) {
                if (a64_is_boundary(boundaries, kb))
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
                        sop == OP_close_loc || sop == OP_special_object || sop == OP_init_ctor ||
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
                        get_l = bc[sp_pos + 1u];
                    else if (sop == OP_get_loc)
                        get_l = (int32_t)get_u16(bc + sp_pos + 1u);
                    if (get_l == aloc) {
                        uint32_t p1 = sp_pos + (uint32_t)ssz;
                        if (p1 >= bc_len || a64_is_boundary(boundaries, p1)) {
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
                        if (idx_ok && isz1 > 0 && p2 < bc_len && !a64_is_boundary(boundaries, p2) &&
                            bc[p2] == OP_get_array_el) {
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
                        ref1 = bc[sp_pos + 1u];
                    else if (sop == OP_put_loc || sop == OP_set_loc || sop == OP_get_loc_check ||
                             sop == OP_put_loc_check || sop == OP_put_loc_check_init ||
                             sop == OP_set_loc_uninitialized)
                        ref1 = (int32_t)get_u16(bc + sp_pos + 1u);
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
                    out->elide_args_loc = aloc;
                    out->elide_args_start = rstart;
                    out->elide_args_end = put_end;
                    if (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) {
                        out->elide_args_is_mapped = 1;
                        if (b->arg_count == 0) {
                            *p_has_mapped_args = 0;
                            *p_has_arg_mut = 0;
                        }
                    }
                }
            }
        }
    }
}

typedef struct A64CompileCtx {
    JSContext *ctx;
    JSRuntime *rt;
    TJitRuntime *jrt;
    JSFunctionBytecode *b;
    const uint8_t *bc;
    uint32_t bc_len;
    int is_coro;
    int tier;
    int force_no_spec;
    uint8_t *helper_stub;
    uint8_t *leaf_helper_stub;

    TJitBuf code;
    TJitCode *jc;
    int32_t *pc_labels;
    uint8_t *boundaries;
    uint8_t *backedge_tgts;

    A64ColdStub *stubs;
    uint32_t stub_cnt;
    uint32_t stub_cap;

    uint32_t *resume_pcs;
    int32_t *resume_lbls;
    uint32_t resume_cnt;
    TJitObjLitPlan *obj_plans;
    TJitObjLitSite *obj_sites;
    uint32_t obj_plan_cnt;

    int32_t exit_return_lbl;
    int32_t exit_return_clean_lbl;
    int32_t exit_exception_lbl;
    int32_t body_start_lbl;
    int32_t folded_entry_lbl;
    int32_t folded_epilogue_lbl;
    int32_t folded_cst_off;
    int32_t folded_sz;
    int has_folded_entry;
    uint8_t folded_bkt;
    uint32_t frame_bytes;

    int has_loop_backedge;
    int has_js_call;
    int uses_this;
    int has_bailout;
    int has_fclosure;
    int has_define_class;
    int has_catch;
    int has_catch_op;
    int has_special_obj;
    int has_arg_mut;
    int has_op_rest;
    int has_mapped_args;
    uint64_t aliased_loc_mask;
    uint64_t aliased_arg_mask;
    int has_high_loc_alias;
    int has_high_arg_alias;
    A64ElidePlan elide;
} A64CompileCtx;

/* Build once-per-runtime shared 22-instruction AAPCS64 C-helper trampoline:
 *   Inputs:
 *     X19 = TJitState *st, X21 = live sp, X25 = b->byte_code_buf
 *     W9  = bytecode offset pos (zero-extended in X9)
 *     X10 = target C helper pointer
 *     X1, X2, X3 = optional helper parameters (preserved across lazy sf init!)
 *   Outputs:
 *     Syncs st->sp, st->pc = bc + pos, lazy-inits st->sf if NULL, sets st->sf->cur_pc = pc + 1,
 *     calls fn(st, X1, X2, X3), reloads X21 = st->sp, and returns helper int rc in W0. */
static uint8_t *tjit_a64_ensure_helper_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->a64_helper_stub)
        return jrt->a64_helper_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t sf_ok_lbl = tb_new_label(c);

    a64_bti_c(c);
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -48);
    a64_mov_sp(c, A64_FP, A64_SP);

    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_add_rr(c, 1, A64_X12, A64_TJIT_BC, A64_X9);
    a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));

    a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_cbnz_lbl(c, 1, A64_X11, sf_ok_lbl);

    /* Cold lazy JSStackFrame initialization preserving X1, X2, X3, X10 */
    a64_stp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_stp64(c, A64_X3, A64_X10, A64_SP, 32);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
    a64_ldp64(c, A64_X1, A64_X2, A64_SP, 16);
    a64_ldp64(c, A64_X3, A64_X10, A64_SP, 32);
    a64_ldr64(c, A64_X11, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));

    tb_bind_label(c, sf_ok_lbl);
    a64_add_ri(c, 1, A64_X12, A64_X12, 1);
    a64_str64(c, A64_X12, A64_X11, (int64_t)offsetof(JSStackFrame, cur_pc));

    a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
    a64_blr(c, A64_X10);
    a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));

    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 48);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_helper_stub");
    tb_free(&buf);
    if (rx)
        jrt->a64_helper_stub = rx;
    return rx;
}

static uint8_t *tjit_a64_ensure_leaf_helper_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->a64_leaf_helper_stub)
        return jrt->a64_leaf_helper_stub;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;

    a64_bti_c(c);
    a64_stp64_pre(c, A64_FP, A64_LR, A64_SP, -16);
    a64_mov_sp(c, A64_FP, A64_SP);

    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_add_rr(c, 1, A64_X12, A64_TJIT_BC, A64_X9);
    a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));

    a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
    a64_blr(c, A64_X10);
    a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));

    a64_ldp64_post(c, A64_FP, A64_LR, A64_SP, 16);
    a64_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "a64_leaf_helper_stub");
    tb_free(&buf);
    if (rx)
        jrt->a64_leaf_helper_stub = rx;
    return rx;
}

static inline void a64_call_stub_ptr(TJitBuf *c, const TJitRuntime *jrt, const uint8_t *stub)
{
    if (tjit_ptr_in_arena_res(jrt, stub))
        a64_bl_ext(c, (uint64_t)(uintptr_t)stub);
    else
        a64_call_abs(c, (uint64_t)(uintptr_t)stub);
}

#include "tjit_aarch64_stubs.inc"

/* Shared AArch64 L1 Per-Function Zero-Stub Folded Frame Emitter (used by both Tier-1 and Tier-2):
 *   save_kind: 0 = Tier-2 loop-free (48B save: FP/LR, X22/X23, X24/X25)
 *              1 = Tier-1 (64B save: + X26, loads X24=cpool, X26=b)
 *              2 = Tier-2 with pinned loops (160B save: + X26..X28, D8..D15)
 *   reserve_t2_inl: 1 when Tier-2 has inline call sites ([SP + 160..463] = A64_T2_INL_*) */
static int a64_emit_folded_direct_frame_common(
    TJitBuf *c, TJitRuntime *jrt, const JSFunctionBytecode *b, int save_kind, int reserve_t2_inl,
    int uses_this, int has_fclosure, int has_mapped_elide, int no_ref_locs, int has_arg_mut,
    int32_t body_start_lbl, int32_t *out_entry_lbl, int32_t *out_epilogue_lbl, int32_t *out_cst_off)
{
    if (!jrt || b->stack_size > 32 || b->var_count > 64 || b->arg_count > 8)
        return 0;
    if (has_fclosure && b->var_ref_count > 8)
        return 0;
    if (!tjit_a64_ensure_direct_call_stub(jrt))
        return 0;
    uint8_t *ret_tail = tjit_a64_ensure_folded_ret_tail_stub(jrt);
    uint8_t *sh_ep = tjit_a64_ensure_folded_shared_epilogue_stub(jrt);
    if (!ret_tail || !sh_ep || !jrt->dcs_lanes[5])
        return 0;

    const int32_t base_off =
        reserve_t2_inl ? 464 : ((save_kind == 2) ? 160 : ((save_kind == 1) ? 64 : 48));
    const int32_t stk_off = base_off;
    const int32_t stk_slots = (b->stack_size > 0) ? (int32_t)b->stack_size : 1;
    const int32_t pad_off = stk_off + stk_slots * 16;
    const int32_t var_off = pad_off + (int32_t)b->arg_count * 16;
    const int need_vrefs = (has_fclosure && b->var_ref_count > 0) ? 1 : 0;
    const int32_t sf_bytes =
        (int32_t)((sizeof(JSStackFrame) + (need_vrefs ? 64u : 0u) + 15u) & ~(size_t)15u);
    const int32_t cst_off = var_off + (int32_t)b->var_count * 16 + sf_bytes;
    const int32_t fold_sz = cst_off + 208;
    if (fold_sz > 4080)
        return 0;

    int32_t stk_margin = ((fold_sz + 1024 + 511) & ~511) * TJIT_STACK_MARGIN_SCALE;
    if (stk_margin < 1536 * TJIT_STACK_MARGIN_SCALE)
        stk_margin = 1536 * TJIT_STACK_MARGIN_SCALE;

    int32_t entry_lbl = tb_new_label(c);
    int32_t epilogue_lbl = tb_new_label(c);
    int32_t stk_ovf_lbl = tb_new_label(c);
    int32_t under_lbl = (b->arg_count > 0) ? tb_new_label(c) : -1;
    int32_t args_ok_lbl = (b->arg_count > 0) ? tb_new_label(c) : -1;

    tb_bind_label(c, entry_lbl);
    a64_bti_c(c);
#ifdef QJS_DEBUGGER
    {
        int32_t f_dok = tb_new_label(c);
        a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
        a64_cbz_lbl(c, 1, A64_X12, f_dok);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
        a64_cbnz_lbl(c, 1, A64_X13, stk_ovf_lbl);
        a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
        a64_cbz_lbl(c, 1, A64_X13, f_dok);
        a64_ldrb(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
        a64_cbnz_lbl(c, 0, A64_X13, stk_ovf_lbl);
        tb_bind_label(c, f_dok);
    }
#endif
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
    a64_mov_ri32(c, A64_X13, stk_margin);
    a64_add_rr(c, 1, A64_X12, A64_X12, A64_X13);
    a64_mov_sp(c, A64_X13, A64_SP);
    a64_cmp_rr(c, 1, A64_X13, A64_X12);
    a64_b_cond_lbl(c, A64_CC_LO, stk_ovf_lbl);
    a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
    a64_subs_ri32(c, A64_X12, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, stk_ovf_lbl);
    a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

    a64_sub_ri(c, 1, A64_SP, A64_SP, fold_sz);
    a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
    a64_mov_sp(c, A64_FP, A64_SP);
    a64_stp64(c, A64_X22, A64_X23, A64_SP, 16);
    a64_stp64(c, A64_X24, A64_X25, A64_SP, 32);
    if (save_kind == 1) {
        a64_str64(c, A64_X26, A64_SP, 48);
    } else if (save_kind == 2) {
        a64_stp64(c, A64_X26, A64_X27, A64_SP, 48);
        a64_str64(c, A64_X28, A64_SP, 64);
        a64_fstp64(c, A64_D8, A64_D9, A64_SP, 80);
        a64_fstp64(c, A64_D10, A64_D11, A64_SP, 96);
        a64_fstp64(c, A64_D12, A64_D13, A64_SP, 112);
        a64_fstp64(c, A64_D14, A64_D15, A64_SP, 128);
    }

    /* Save caller X19 into X13 BEFORE setting X19 = SP + cst_off! */
    a64_mov_rr(c, 1, A64_X13, A64_TJIT_ST);
    a64_add_ri(c, 1, A64_TJIT_ST, A64_SP, cst_off);
    a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
    a64_add_ri(c, 1, A64_TJIT_LOC, A64_SP, var_off);
    a64_mov_rr(c, 1, A64_TJIT_ARG, A64_X9);
    a64_ldr64(c, A64_TJIT_BC, A64_X11, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
    if (save_kind == 1) {
        a64_ldr64(c, A64_TJIT_CPOOL, A64_X11, (int64_t)offsetof(JSFunctionBytecode, cpool));
        a64_mov_rr(c, 1, A64_X26, A64_X11);
    }

    a64_str32(c, A64_X1, A64_TJIT_ST, 160);
    a64_str32(c, A64_X2, A64_TJIT_ST, 164);
    a64_stp64(c, A64_X13, A64_X5, A64_TJIT_ST, 184); /* [st+184]=caller_st, [st+192]=caller_pc */
    a64_mov_sp(c, A64_X12, A64_SP);
    a64_mvn_rr(c, 1, A64_X12, A64_X12);
    a64_str64(c, A64_X12, A64_TJIT_ST, 200);

    a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
    if (!uses_this) {
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
    } else {
        int32_t th_u = tb_new_label(c), th_dn = tb_new_label(c);
        a64_tbz_lbl(c, A64_X2, 0, th_u);
        a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, -32);
        a64_stp_jsval(c, A64_X12, A64_X13, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
        a64_b_lbl(c, th_dn);
        tb_bind_label(c, th_u);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
        tb_bind_label(c, th_dn);
    }

    if (b->var_count > 0 && b->var_count <= 8) {
        for (int k = 0; k < b->var_count; k++)
            a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_LOC, k * 16);
    } else if (b->var_count > 8) {
        int32_t v_dn = tb_new_label(c);
        a64_mov_rr(c, 1, A64_X12, A64_TJIT_LOC);
        a64_mov_ri32(c, A64_X13, b->var_count);
        a64_emit_var_init_2x(c, A64_X12, A64_X13, A64_X14, v_dn);
        tb_bind_label(c, v_dn);
    }

    if (b->arg_count > 0) {
        a64_cmp_ri(c, 0, A64_X1, b->arg_count);
        a64_b_cond_lbl(c, A64_CC_LO, under_lbl);
        tb_bind_label(c, args_ok_lbl);
    }

    a64_stp64(c, A64_TJIT_CTX, A64_X11, A64_TJIT_ST, (int32_t)offsetof(TJitState, ctx));
    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
    a64_stp64(c, A64_TJIT_LOC, A64_TJIT_ARG, A64_TJIT_ST, (int32_t)offsetof(TJitState, var_buf));
    a64_stp64(c, A64_TJIT_SP, A64_XZR, A64_TJIT_ST, (int32_t)offsetof(TJitState, sp));
    if (b->cpool_count > 0)
        a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, cpool));
    else
        a64_movz(c, 1, A64_X12, 0, 0);
    if (b->closure_var_count > 0) {
        a64_ldr64(c, A64_X15, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
        a64_stp64(c, A64_X12, A64_X15, A64_TJIT_ST, (int32_t)offsetof(TJitState, cpool));
    } else {
        a64_stp64(c, A64_X12, A64_XZR, A64_TJIT_ST, (int32_t)offsetof(TJitState, cpool));
    }
    a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
    a64_stp_jsval(c, A64_X10, A64_X13, A64_TJIT_ST, (int32_t)offsetof(TJitState, func_obj));
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST, (int32_t)offsetof(TJitState, new_target));
    a64_uxtw(c, A64_X12, A64_X1);
    a64_stp64(c, A64_X9, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, argv));
    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
    a64_b_lbl(c, body_start_lbl);

    if (b->arg_count > 0) {
        int32_t up_cp = tb_new_label(c), up_pd = tb_new_label(c), up_pl = tb_new_label(c);
        tb_bind_label(c, under_lbl);
        a64_add_ri(c, 1, A64_TJIT_ARG, A64_SP, pad_off);
        if (!has_arg_mut) {
            a64_mov_ri32(c, A64_X12, 1);
            a64_strb(c, A64_X12, A64_TJIT_ST, 165);
        }
        a64_mov_rr(c, 1, A64_X6, A64_TJIT_ARG);
        a64_cbz_lbl(c, 0, A64_X1, up_pd);
        a64_mov_rr(c, 1, A64_X13, A64_X9);
        a64_mov_rr(c, 0, A64_X12, A64_X1);
        tb_bind_label(c, up_cp);
        a64_ldp_jsval(c, A64_X3, A64_X4, A64_X13, 0);
        if (has_arg_mut)
            a64_emit_jsval_dup_inline(c, A64_X3, A64_X4, A64_X7);
        a64_stp_jsval(c, A64_X3, A64_X4, A64_X6, 0);
        a64_add_ri(c, 1, A64_X13, A64_X13, 16);
        a64_add_ri(c, 1, A64_X6, A64_X6, 16);
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_NE, up_cp);
        tb_bind_label(c, up_pd);
        a64_mov_ri32(c, A64_X12, b->arg_count);
        a64_sub_rr(c, 0, A64_X12, A64_X12, A64_X1);
        tb_bind_label(c, up_pl);
        a64_stp_jsval(c, A64_XZR, A64_X14, A64_X6, 0);
        a64_add_ri(c, 1, A64_X6, A64_X6, 16);
        a64_subs_ri32(c, A64_X12, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_NE, up_pl);
        a64_b_lbl(c, args_ok_lbl);
    }

    tb_bind_label(c, stk_ovf_lbl);
    if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5])) {
        a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
    } else {
        a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
        a64_br(c, A64_IP0);
    }

    /* X1: Transactional Fast Inline Folded Epilogue for var_count <= 64, arbitrary argc & ASM RC==1 recycling */
    tb_bind_label(c, epilogue_lbl);
    {
        uint8_t *rec_st =
            (save_kind > 0 || reserve_t2_inl) ? tjit_a64_ensure_recycle_rc1_obj_stub(jrt) : NULL;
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

        a64_ldr32(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
        a64_cbnz_lbl(c, 0, A64_X12, go_tail);
        if (need_vrefs) {
            int32_t sf_ok = tb_new_label(c);
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbz_lbl(c, 1, A64_X12, sf_ok);
            a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSStackFrame, var_refs));
            a64_cbz_lbl(c, 1, A64_X12, sf_ok);
            for (int k = 0; k < b->var_ref_count; k++) {
                a64_ldr64(c, A64_X13, A64_X12, k * 8);
                a64_cbnz_lbl(c, 1, A64_X13, go_tail);
            }
            tb_bind_label(c, sf_ok);
        } else if (has_mapped_elide && b->arg_count > 0) {
            int32_t sf_ok = tb_new_label(c);
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbz_lbl(c, 1, A64_X12, sf_ok);
            a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSStackFrame, var_refs));
            a64_cbnz_lbl(c, 1, A64_X12, go_tail);
            tb_bind_label(c, sf_ok);
        }

        if (b->arg_count > 0 && has_arg_mut) {
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
            a64_cmp_rr(c, 1, A64_TJIT_ARG, A64_X9);
            a64_b_cond_lbl(c, A64_CC_NE, go_tail);
        }

        if (!no_ref_locs && b->var_count > 0) {
            int32_t loc_done = tb_new_label(c);
            int32_t loc_lp = tb_new_label(c);
            int32_t loc_one = tb_new_label(c);
            if (b->var_count <= 8) {
                a64_ldr32(c, A64_X12, A64_TJIT_LOC, 8);
                for (int k = 1; k < b->var_count; k++) {
                    a64_ldr32(c, A64_X13, A64_TJIT_LOC, k * 16 + 8);
                    a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                }
                a64_tbz_lbl(c, A64_X12, 31, loc_done);
            }
            a64_mov_rr(c, 1, A64_X1, A64_TJIT_LOC);
            a64_mov_ri32(c, A64_X2, b->var_count);
            tb_bind_label(c, loc_lp);
            if (b->var_count >= 2) {
                a64_cmp_ri(c, 0, A64_X2, 2);
                a64_b_cond_lbl(c, A64_CC_LO, loc_one);
                a64_ldr32(c, A64_X4, A64_X1, 8);
                a64_ldr32(c, A64_X5, A64_X1, 24);
                a64_orr_rr(c, 0, A64_X5, A64_X5, A64_X4);
                a64_tbnz_lbl(c, A64_X5, 31, loc_one);
                a64_add_ri(c, 1, A64_X1, A64_X1, 32);
                a64_subs_ri32(c, A64_X2, A64_X2, 2);
                a64_b_cond_lbl(c, A64_CC_NE, loc_lp);
                a64_b_lbl(c, loc_done);
            }
            tb_bind_label(c, loc_one);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
            a64_tbz_lbl(c, A64_X4, 31, loc_nx);
            a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
            {
                const TJitBitfieldLayout *bf_ep = tjit_bf_layout();
                int32_t do_sub = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X5, 2);
                a64_b_cond_lbl(c, A64_CC_LT, loc_rc1 >= 0 ? loc_rc1 : go_tail);
                a64_b_cond_lbl(c, A64_CC_GT, do_sub);
                a64_cmn_ri(c, 0, A64_X4, 1);
                a64_b_cond_lbl(c, A64_CC_NE, do_sub);
                a64_ldrb(c, A64_IP0, A64_X3, (int64_t)bf_ep->obj_tflags1_off);
                a64_tbz_lbl(c, A64_IP0, bf_ep->obj_tflags1_bit, do_sub);
                a64_b_lbl(c, go_tail);
                tb_bind_label(c, do_sub);
            }
            a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
            a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
            a64_str64(c, A64_XZR, A64_X1, 8);
            tb_bind_label(c, loc_nx);
            a64_add_ri(c, 1, A64_X1, A64_X1, 16);
            a64_subs_ri32(c, A64_X2, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_NE, loc_lp);
            tb_bind_label(c, loc_done);
        }

        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
        a64_cmp_ri(c, 0, A64_X2, 6);
        a64_b_cond_lbl(c, A64_CC_EQ, commit_nom);
        a64_cmp_ri(c, 0, A64_X2, 15);
        a64_b_cond_lbl(c, A64_CC_EQ, commit_m);

        a64_tbnz_lbl(c, A64_X2, 1, arg_done);
        {
            int32_t arg_lp = tb_new_label(c);
            a64_ldr32(c, A64_X2, A64_TJIT_ST, 160);
            a64_cbz_lbl(c, 0, A64_X2, arg_done);
            a64_mov_rr(c, 1, A64_X1, A64_X9);
            tb_bind_label(c, arg_lp);
            a64_ldp_jsval(c, A64_X3, A64_X4, A64_X1, 0);
            a64_tbz_lbl(c, A64_X4, 31, arg_nx);
            a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X5, 1);
            a64_b_cond_lbl(c, A64_CC_LE, arg_rc1 >= 0 ? arg_rc1 : go_tail);
            a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
            a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
            a64_str64(c, A64_XZR, A64_X1, 8);
            tb_bind_label(c, arg_nx);
            a64_add_ri(c, 1, A64_X1, A64_X1, 16);
            a64_subs_ri32(c, A64_X2, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_NE, arg_lp);
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
        }
        tb_bind_label(c, arg_done);
        a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);

        a64_tbz_lbl(c, A64_X2, 0, th_done);
        a64_tbnz_lbl(c, A64_X2, 3, th_done);
        a64_ldp_jsval(c, A64_X3, A64_X4, A64_X9, -32);
        a64_tbz_lbl(c, A64_X4, 31, th_done);
        a64_ldr32(c, A64_X12, A64_X3, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, th_rc1 >= 0 ? th_rc1 : go_tail);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X3, A64_QJS_REF_COUNT_OFF);
        a64_str64(c, A64_XZR, A64_X9, -24);
        tb_bind_label(c, th_done);

        a64_tbnz_lbl(c, A64_X2, 2, fn_done);
        a64_ldp_jsval(c, A64_X3, A64_X4, A64_X9, -16);
        a64_tbz_lbl(c, A64_X4, 31, fn_done);
        a64_ldr32(c, A64_X12, A64_X3, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_LE, fn_rc1 >= 0 ? fn_rc1 : go_tail);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X3, A64_QJS_REF_COUNT_OFF);
        a64_str64(c, A64_XZR, A64_X9, -8);
        tb_bind_label(c, fn_done);

        a64_tbnz_lbl(c, A64_X2, 0, commit_m);

        tb_bind_label(c, commit_nom);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
        a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
        a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
        a64_b_lbl(c, ret_done);

        tb_bind_label(c, commit_m);
        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
        a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -32);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_X9, 16);

        tb_bind_label(c, ret_done);
        {
            int32_t sf_u_dn = tb_new_label(c);
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbz_lbl(c, 1, A64_X12, sf_u_dn);
            a64_ldr64(c, A64_X13, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSStackFrame, prev_frame));
            a64_str64(c, A64_X14, A64_X13, (int64_t)offsetof(JSRuntime, current_stack_frame));
            tb_bind_label(c, sf_u_dn);
        }
        a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
        if (save_kind == 1) {
            a64_ldr64(c, A64_X26, A64_SP, 48);
        } else if (save_kind == 2) {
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

        if (loc_rc1 >= 0) {
            tb_bind_label(c, loc_rc1);
            a64_cmn_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_NE, go_tail);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_call_stub_ptr(c, jrt, rec_st);
            a64_cbz_lbl(c, 0, A64_X3, go_tail);
            a64_str64(c, A64_XZR, A64_X1, 8);
            a64_b_lbl(c, loc_nx);
        }
        if (arg_rc1 >= 0) {
            tb_bind_label(c, arg_rc1);
            a64_cmn_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_NE, go_tail);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_call_stub_ptr(c, jrt, rec_st);
            a64_cbz_lbl(c, 0, A64_X3, go_tail);
            a64_str64(c, A64_XZR, A64_X1, 8);
            a64_b_lbl(c, arg_nx);
        }
        if (th_rc1 >= 0) {
            tb_bind_label(c, th_rc1);
            a64_cmn_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_NE, go_tail);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_call_stub_ptr(c, jrt, rec_st);
            a64_cbz_lbl(c, 0, A64_X3, go_tail);
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
            a64_str64(c, A64_XZR, A64_X9, -24);
            a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
            a64_b_lbl(c, th_done);
        }
        if (fn_rc1 >= 0) {
            tb_bind_label(c, fn_rc1);
            a64_cmn_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_NE, go_tail);
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
            a64_call_stub_ptr(c, jrt, rec_st);
            a64_cbz_lbl(c, 0, A64_X3, go_tail);
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
            a64_str64(c, A64_XZR, A64_X9, -8);
            a64_ldrb(c, A64_X2, A64_TJIT_ST, 164);
            a64_b_lbl(c, fn_done);
        }

        tb_bind_label(c, go_tail);
        if (save_kind == 1) {
            a64_ldr64(c, A64_X26, A64_SP, 48);
        } else if (save_kind == 2) {
            a64_fldp64(c, A64_D14, A64_D15, A64_SP, 128);
            a64_fldp64(c, A64_D12, A64_D13, A64_SP, 112);
            a64_fldp64(c, A64_D10, A64_D11, A64_SP, 96);
            a64_fldp64(c, A64_D8, A64_D9, A64_SP, 80);
            a64_ldr64(c, A64_X28, A64_SP, 64);
            a64_ldp64(c, A64_X26, A64_X27, A64_SP, 48);
        }
        a64_mov_ri32(c, A64_X6, fold_sz);
        if (tjit_ptr_in_arena_res(jrt, sh_ep)) {
            a64_b_ext(c, (uint64_t)(uintptr_t)sh_ep);
        } else {
            a64_mov_ri64(c, A64_X15, (uint64_t)(uintptr_t)sh_ep);
            a64_br(c, A64_X15);
        }
    }

    *out_entry_lbl = entry_lbl;
    *out_epilogue_lbl = epilogue_lbl;
    *out_cst_off = cst_off;
    return 1;
}

#ifdef QJS_PROPERTY_IC
static inline void a64_emit_inline_instanceof_ic(TJitBuf *c, JSContext *ctx,
                                                 TJitInstanceOfCache *io_c, int32_t io_sl,
                                                 int32_t io_ok)
{
    int32_t lhs_nu = tb_new_label(c), res_f = tb_new_label(c);
    int32_t io_t = tb_new_label(c), io_f0 = tb_new_label(c);
    int32_t io_f0_dec = tb_new_label(c), lhs_not_str = tb_new_label(c);
    a64_ldp_jsval(c, A64_X9, A64_X12, A64_TJIT_SP, -16);
    a64_cmn_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_NE, io_sl);
    a64_ldr32(c, A64_X12, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X12, 1);
    a64_b_cond_lbl(c, A64_CC_LE, io_sl);
    a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)io_c);
    a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(TJitInstanceOfCache, rhs_obj));
    a64_cmp_rr(c, 1, A64_X13, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, io_sl);
    a64_ldr64(c, A64_X13, A64_X9, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(TJitInstanceOfCache, rhs_shape));
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, io_sl);
    a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
    a64_ldr64(c, A64_X10, A64_X10, 0);
    a64_cbz_lbl(c, 1, A64_X10, io_sl);
    a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(TJitInstanceOfCache, epoch));
    a64_cmp_rr(c, 1, A64_X10, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, io_sl);
    a64_ldr64(c, A64_X10, A64_X9, (int64_t)offsetof(JSObject, prop));
    a64_ldr32(c, A64_X13, A64_X11, (int64_t)offsetof(TJitInstanceOfCache, proto_slot));
    a64_add_ext64(c, A64_X10, A64_X10, A64_X13, 4);
    a64_ldp_jsval(c, A64_X10, A64_X14, A64_X10, 0);
    a64_cmn_ri(c, 0, A64_X14, 1);
    a64_b_cond_lbl(c, A64_CC_NE, io_sl);

    a64_ldp_jsval(c, A64_X8, A64_X13, A64_TJIT_SP, -32);
    a64_tbz_lbl(c, A64_X13, 31, lhs_nu);
    a64_cmn_ri(c, 0, A64_X13, -(int64_t)JS_TAG_STRING);
    a64_b_cond_lbl(c, A64_CC_NE, lhs_not_str);
    a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X14, 1);
    a64_b_cond_lbl(c, A64_CC_LE, io_sl);
    a64_b_lbl(c, io_f0_dec);

    tb_bind_label(c, lhs_not_str);
    a64_cmn_ri(c, 0, A64_X13, 1);
    a64_b_cond_lbl(c, A64_CC_NE, io_sl);
    a64_cmp_rr(c, 1, A64_X8, A64_X9);
    a64_b_cond_lbl(c, A64_CC_EQ, io_sl);
    a64_ldr32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(c, 0, A64_X14, 1);
    a64_b_cond_lbl(c, A64_CC_LE, io_sl);
    a64_mov_rr(c, 1, A64_X15, A64_X8);
    a64_ldr64(c, A64_X13, A64_X15, (int64_t)offsetof(JSObject, shape));
    a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(JSShape, proto));
    a64_cmp_rr(c, 1, A64_X13, A64_X10);
    a64_b_cond_lbl(c, A64_CC_NE, res_f);

    tb_bind_label(c, io_t);
    a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
    a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_mov_ri32(c, A64_X13, 1);
    a64_mov_ri64(c, A64_X14, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X13, A64_X14, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    a64_b_lbl(c, io_ok);

    tb_bind_label(c, res_f);
    for (int hp = 0; hp < 4; hp++) {
        a64_cbz_lbl(c, 1, A64_X13, io_f0);
        a64_mov_rr(c, 1, A64_X15, A64_X13);
        a64_ldr64(c, A64_X13, A64_X15, (int64_t)offsetof(JSObject, shape));
        a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(JSShape, proto));
        a64_cmp_rr(c, 1, A64_X13, A64_X10);
        a64_b_cond_lbl(c, A64_CC_EQ, io_t);
    }
    a64_cbnz_lbl(c, 1, A64_X13, io_sl);
    tb_bind_label(c, io_f0);
    a64_ldrh(c, A64_X13, A64_X15, (int64_t)offsetof(JSObject, class_id));
    a64_cmp_ri(c, 0, A64_X13, JS_CLASS_PROXY);
    a64_b_cond_lbl(c, A64_CC_EQ, io_sl);
    tb_bind_label(c, io_f0_dec);
    a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
    a64_str32(c, A64_X14, A64_X8, A64_QJS_REF_COUNT_OFF);
    tb_bind_label(c, lhs_nu);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X9, A64_QJS_REF_COUNT_OFF);
    a64_mov_ri64(c, A64_X14, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    tb_bind_label(c, io_ok);
}
#endif

static inline void a64_emit_helper_invoke(A64CompileCtx *cu, uint32_t pos, void *fn_ptr,
                                          int check_exc)
{
    TJitBuf *c = &cu->code;
    uint8_t *tstub = (cu->leaf_helper_stub && tjit_is_leaf_sf_safe_helper(fn_ptr))
                         ? cu->leaf_helper_stub
                         : cu->helper_stub;
    a64_mov_ri32(c, A64_X9, (int32_t)pos);
    a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)fn_ptr);
    a64_call_stub_ptr(c, cu->jrt, tstub);
    if (check_exc)
        a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
}

static int32_t a64_add_cold(A64CompileCtx *cu, uint8_t kind, uint32_t pc_off, int32_t resume_lbl,
                            void *fn_ptr, uint32_t arg1, uint32_t arg2, void *ptr_arg)
{
    if (cu->code.oom)
        return -1;
    if (cu->stub_cnt >= cu->stub_cap) {
        uint32_t ncap = cu->stub_cap ? cu->stub_cap * 2u : 64u;
        A64ColdStub *ns = (A64ColdStub *)realloc(cu->stubs, ncap * sizeof(A64ColdStub));
        if (!ns) {
            cu->code.oom = 1;
            return -1;
        }
        cu->stubs = ns;
        cu->stub_cap = ncap;
    }
    int32_t sl = tb_new_label(&cu->code);
    A64ColdStub *s = &cu->stubs[cu->stub_cnt++];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->stub_lbl = sl;
    s->resume_lbl = resume_lbl;
    s->branch_lbl = -1;
    s->pc_off = pc_off;
    s->arg1 = arg1;
    s->arg2 = arg2;
    s->ptr_arg = ptr_arg;
    s->fn_ptr = fn_ptr;
    return sl;
}

static int32_t a64_add_free_cold(A64CompileCtx *cu, uint32_t pc_off, int32_t resume_lbl, int u_reg,
                                 int tag_reg)
{
    int32_t sl = a64_add_cold(cu, A64_COLD_FREE_VAL, pc_off, resume_lbl,
                              (void *)(uintptr_t)tjit_slow_free_val, 0, 0, NULL);
    if (sl >= 0) {
        cu->stubs[cu->stub_cnt - 1u].u_reg = (uint8_t)u_reg;
        cu->stubs[cu->stub_cnt - 1u].tag_reg = (uint8_t)tag_reg;
    }
    return sl;
}

static inline void a64_emit_jsval_free_loc_fast(TJitBuf *b, int u_reg, int tag_reg, int scratch_w,
                                                int32_t lbl_free_slow)
{
    const TJitBitfieldLayout *bf_l = tjit_bf_layout();
    int32_t lbl_done = tb_new_label(b), lbl_rc1 = tb_new_label(b), lbl_do_sub = tb_new_label(b);
    a64_cmn_ri(b, 0, tag_reg, 9);
    a64_b_cond_lbl(b, A64_CC_LO, lbl_done);
    a64_ldr32(b, scratch_w, u_reg, A64_QJS_REF_COUNT_OFF);
    a64_cmp_ri(b, 0, scratch_w, 2);
    a64_b_cond_lbl(b, A64_CC_LT, lbl_rc1);
    a64_b_cond_lbl(b, A64_CC_GT, lbl_do_sub);
    a64_cmn_ri(b, 0, tag_reg, 1);
    a64_b_cond_lbl(b, A64_CC_NE, lbl_do_sub);
    a64_ldrb(b, A64_IP0, u_reg, (int64_t)bf_l->obj_tflags1_off);
    a64_tbz_lbl(b, A64_IP0, bf_l->obj_tflags1_bit, lbl_do_sub);
    a64_b_lbl(b, lbl_free_slow);
    tb_bind_label(b, lbl_do_sub);
    a64_sub_ri(b, 0, scratch_w, scratch_w, 1);
    a64_str32(b, scratch_w, u_reg, A64_QJS_REF_COUNT_OFF);
    a64_b_lbl(b, lbl_done);
    tb_bind_label(b, lbl_rc1);
    a64_sub_ri(b, 0, scratch_w, scratch_w, 1);
    a64_str32(b, scratch_w, u_reg, A64_QJS_REF_COUNT_OFF);
    a64_b_lbl(b, lbl_free_slow);
    tb_bind_label(b, lbl_done);
}

static inline void a64_emit_free_jsval(A64CompileCtx *cu, uint32_t pos, int u_reg, int tag_reg,
                                       int scratch_w)
{
    TJitBuf *c = &cu->code;
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_add_free_cold(cu, pos, cont_lbl, u_reg, tag_reg);
    a64_emit_jsval_free_fast(c, u_reg, tag_reg, scratch_w, slow_lbl);
    tb_bind_label(c, cont_lbl);
}

static inline void a64_emit_free_loc_jsval(A64CompileCtx *cu, uint32_t pos, int is_arg, int u_reg,
                                           int tag_reg, int scratch_w)
{
    if (is_arg) {
        a64_emit_free_jsval(cu, pos, u_reg, tag_reg, scratch_w);
        return;
    }
    TJitBuf *c = &cu->code;
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_add_free_cold(cu, pos, cont_lbl, u_reg, tag_reg);
    a64_emit_jsval_free_loc_fast(c, u_reg, tag_reg, scratch_w, slow_lbl);
    tb_bind_label(c, cont_lbl);
}

static inline void a64_emit_bailout(A64CompileCtx *cu, uint32_t pos)
{
    TJitBuf *c = &cu->code;
    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_mov_ri32(c, A64_X9, (int32_t)pos);
    a64_add_rr(c, 1, A64_X9, A64_TJIT_BC, A64_X9);
    a64_str64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
    a64_mov_ri32(c, A64_X9, TJIT_EXIT_BAILOUT);
    a64_str32(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_b_lbl(c, cu->exit_return_lbl);
}

static inline void a64_emit_push_i32(TJitBuf *c, int32_t val)
{
    if (val == 0) {
        a64_stp_jsval(c, A64_XZR, A64_XZR, A64_TJIT_SP, 0);
    } else {
        a64_mov_ri32(c, A64_X0, val);
        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
    }
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
}

static inline void a64_emit_push_tag_val(TJitBuf *c, int32_t tag, uint64_t u64)
{
    int u_reg = A64_XZR;
    if (u64 != 0) {
        a64_mov_ri64(c, A64_X0, u64);
        u_reg = A64_X0;
    }
    if (tag == 0) {
        a64_stp_jsval(c, u_reg, A64_XZR, A64_TJIT_SP, 0);
    } else {
        a64_mov_ri64(c, A64_X1, (uint64_t)(int64_t)tag);
        a64_stp_jsval(c, u_reg, A64_X1, A64_TJIT_SP, 0);
    }
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
}

static void a64_cleanup_ctx(A64CompileCtx *cu, int failed)
{
    if (failed) {
        free(cu->jc);
        free(cu->obj_sites);
    }
    free(cu->obj_plans);
    free(cu->pc_labels);
    free(cu->boundaries);
    free(cu->backedge_tgts);
    free(cu->stubs);
    free(cu->resume_pcs);
    free(cu->resume_lbls);
    tb_free(&cu->code);
}

static int a64_pass0_scan(A64CompileCtx *cu)
{
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->code;

    uint32_t args_special_cnt = 0;
    for (uint32_t pos = 0; pos < bc_len;) {
        int op = bc[pos];
        if (op >= OP_COUNT || op == OP_eval ||
            (op >= OP_with_get_var && op <= OP_with_get_ref_undef))
            return 0;
        int sz = tc_opcode_size(op);
        if (sz <= 0 || pos + (uint32_t)sz > bc_len)
            return 0;
        if (cu->force_no_spec && cu->pc_labels[pos] < 0)
            cu->pc_labels[pos] = tb_new_label(c);

        if (cu->is_coro && ((op == OP_initial_yield || op == OP_yield || op == OP_await ||
                             op == OP_yield_star || op == OP_async_yield_star) ||
                            op == OP_catch)) {
            uint32_t rpos = (op == OP_catch)
                                ? (uint32_t)((int32_t)pos + 1 + (int32_t)get_u32(bc + pos + 1))
                                : (pos + (uint32_t)sz);
            if (rpos < bc_len) {
                cu->boundaries[rpos >> 3] |= (uint8_t)(1u << (rpos & 7u));
                if (cu->pc_labels[rpos] < 0)
                    cu->pc_labels[rpos] = tb_new_label(c);
                if ((cu->resume_cnt & 63u) == 0u) {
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
                cu->resume_lbls[cu->resume_cnt] = cu->pc_labels[rpos];
                cu->resume_cnt++;
            }
        }

        int32_t tgt = tc_branch_target(bc, pos, op);
        if (tgt >= 0) {
            if ((uint32_t)tgt >= bc_len)
                return 0;
            cu->boundaries[tgt >> 3] |= (uint8_t)(1u << (tgt & 7u));
            if ((uint32_t)tgt <= pos) {
                int is_destr_jump = ((op == OP_goto8 || op == OP_goto16 || op == OP_goto) &&
                                     (uint32_t)tgt + 2u <= bc_len && bc[tgt] == OP_dup &&
                                     bc[tgt + 1] == OP_to_object);
                if (!is_destr_jump) {
                    cu->backedge_tgts[tgt >> 3] |= (uint8_t)(1u << (tgt & 7u));
                    cu->has_loop_backedge = 1;
                }
            }
            if (cu->pc_labels[tgt] < 0)
                cu->pc_labels[tgt] = tb_new_label(c);
            if (op == OP_gosub && pos + (uint32_t)sz < bc_len) {
                uint32_t rpos = pos + (uint32_t)sz;
                cu->boundaries[rpos >> 3] |= (uint8_t)(1u << (rpos & 7u));
                if (cu->pc_labels[rpos] < 0)
                    cu->pc_labels[rpos] = tb_new_label(c);
            }
        }

        if (op == OP_push_this || op == OP_get_super || op == OP_get_super_value ||
            op == OP_put_super_value || op == OP_check_brand || op == OP_add_brand)
            cu->uses_this = 1;
        if (((op == OP_fclosure || op == OP_fclosure8) && cu->b->var_ref_count > 0) ||
            op == OP_define_class || op == OP_define_class_computed || op == OP_close_loc ||
            op == OP_make_loc_ref || op == OP_make_arg_ref)
            cu->has_fclosure = 1;
        if (op == OP_define_class || op == OP_define_class_computed)
            cu->has_define_class = 1;
        if (op == OP_catch) {
            cu->has_catch = 1;
            cu->has_catch_op = 1;
        }
        if (op == OP_gosub || op == OP_ret)
            cu->has_catch = 1;
        if ((op >= OP_put_arg0 && op <= OP_put_arg3) || op == OP_put_arg ||
            (op >= OP_set_arg0 && op <= OP_set_arg3) || op == OP_set_arg || op == OP_make_arg_ref
#ifdef QJS_DEBUGGER
            || op == OP_nop
#endif
        )
            cu->has_arg_mut = 1;
        if (op == OP_rest)
            cu->has_op_rest = 1;
        if (op == OP_close_loc) {
            uint32_t cidx = get_u16(bc + pos + 1);
            if (cidx < 64u)
                cu->aliased_loc_mask |= (1ULL << cidx);
            else
                cu->has_high_loc_alias = 1;
        } else if (op == OP_make_loc_ref) {
            uint32_t cidx = get_u16(bc + pos + 5);
            if (cidx < 64u)
                cu->aliased_loc_mask |= (1ULL << cidx);
            else
                cu->has_high_loc_alias = 1;
        } else if (op == OP_make_arg_ref) {
            uint32_t cidx = get_u16(bc + pos + 5);
            if (cidx < 64u)
                cu->aliased_arg_mask |= (1ULL << cidx);
            else
                cu->has_high_arg_alias = 1;
        } else if (op == OP_special_object) {
            uint8_t sarg = bc[pos + 1];
            if (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
                cu->has_mapped_args = 1;
            if (sarg == OP_SPECIAL_OBJECT_ARGUMENTS || sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
                args_special_cnt++;
            else if (sarg == OP_SPECIAL_OBJECT_IMPORT_META ||
                     (sarg == OP_SPECIAL_OBJECT_NEW_TARGET && cu->is_coro))
                cu->has_special_obj = 1;
        } else if (op == OP_init_ctor || op == OP_check_ctor || op == OP_check_ctor_return) {
            cu->has_special_obj = 1;
        }
        if (op == OP_call0 || op == OP_call1 || op == OP_call2 || op == OP_call3 || op == OP_call ||
            op == OP_call_method || op == OP_tail_call || op == OP_tail_call_method ||
            op == OP_call_constructor || op == OP_apply)
            cu->has_js_call = 1;

        pos += (uint32_t)sz;
    }

    if (!cu->has_arg_mut && cu->b->vardefs && cu->has_fclosure) {
        for (int ai = 0; ai < cu->b->arg_count; ai++) {
            if (cu->b->vardefs[ai].is_captured) {
                cu->has_arg_mut = 1;
                break;
            }
        }
    }
    if (!cu->has_arg_mut && tjit_callee_child_mutates_captured_arg(cu->b))
        cu->has_arg_mut = 1;
    if (!cu->has_arg_mut && !cu->b->vardefs && cu->has_fclosure)
        cu->has_arg_mut = 1;
    int raw_arg_mut = cu->has_arg_mut;
    if (!cu->has_arg_mut && cu->has_mapped_args)
        cu->has_arg_mut = 1;
    a64_detect_elide_rest_and_args(cu->ctx, cu->b, bc, bc_len, cu->boundaries, cu->is_coro,
                                   cu->force_no_spec, cu->has_loop_backedge, cu->has_fclosure,
                                   cu->has_catch, cu->has_op_rest, args_special_cnt, raw_arg_mut,
                                   &cu->has_mapped_args, &cu->has_arg_mut, &cu->elide);
    if (args_special_cnt > (uint32_t)(cu->elide.elide_args_loc >= 0 ? 1u : 0u))
        cu->has_special_obj = 1;
    a64_prescan_objlit_sites(bc, bc_len, cu->boundaries, &cu->obj_plans, &cu->obj_sites,
                             &cu->obj_plan_cnt);
    cu->exit_return_lbl = tb_new_label(c);
    cu->exit_return_clean_lbl = tb_new_label(c);
    cu->exit_exception_lbl = tb_new_label(c);
    cu->jc = (TJitCode *)calloc(1, sizeof(TJitCode));
    if (!cu->jc)
        return 0;
    return 1;
}

static void a64_emit_load_pinned_state(TJitBuf *c)
{
    a64_mov_rr(c, 1, A64_TJIT_ST, A64_X0);
    a64_ldr64(c, A64_TJIT_CTX, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
    a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_ldr64(c, A64_TJIT_LOC, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
    a64_ldr64(c, A64_TJIT_ARG, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
    a64_ldr64(c, A64_TJIT_CPOOL, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
    a64_ldr64(c, A64_X26, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldr64(c, A64_TJIT_BC, A64_X26, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
}

/* Inline fast Int32 + IEEE-754 Float64 binary arithmetic/comparison helper:
 * Loads sp[-2] into (X0, W2) and sp[-1] into (X1, W3), branching to slow_lbl on non-numeric tags. */
static void a64_emit_numeric_binop(A64CompileCtx *cu, uint32_t pos, int op)
{
    TJitBuf *c = &cu->code;
    int32_t cont_lbl = tb_new_label(c);
    void *fn = (op == OP_add)   ? (void *)(uintptr_t)tjit_slow_add
               : (op == OP_sub) ? (void *)(uintptr_t)tjit_slow_sub
               : (op == OP_mul) ? (void *)(uintptr_t)tjit_slow_mul
               : (op == OP_mod) ? (void *)(uintptr_t)tjit_slow_mod
                                : (void *)(uintptr_t)tjit_slow_binop;
    uint8_t ck =
        (fn == (void *)(uintptr_t)tjit_slow_binop) ? A64_COLD_HELPER0_U32 : A64_COLD_HELPER0;
    int32_t slow_lbl = a64_add_cold(cu, ck, pos, cont_lbl, fn, (uint32_t)op, 0, NULL);

    a64_ldp_jsval(c, A64_X0, A64_X2, A64_TJIT_SP, -32);
    a64_ldp_jsval(c, A64_X1, A64_X3, A64_TJIT_SP, -16);

    if (op == OP_add || op == OP_sub || op == OP_mul || op == OP_div) {
        int32_t try_f64_lbl = tb_new_label(c);
        int32_t do_f64_lbl = tb_new_label(c);
        int32_t rhs_f64_lbl = tb_new_label(c);

        if (op != OP_div) {
            a64_orr_rr(c, 0, A64_X4, A64_X2, A64_X3);
            a64_cbnz_lbl(c, 0, A64_X4, try_f64_lbl);
            if (op == OP_add) {
                int32_t ovf_lbl = tb_new_label(c);
                a64_adds_rr32(c, A64_X4, A64_X0, A64_X1);
                a64_b_cond_lbl(c, A64_CC_VS, ovf_lbl);
                a64_stp_jsval(c, A64_X4, A64_XZR, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, cont_lbl);
                tb_bind_label(c, ovf_lbl);
                a64_scvtf_dx32(c, A64_D0, A64_X0);
                a64_scvtf_dx32(c, A64_D1, A64_X1);
                a64_b_lbl(c, do_f64_lbl);
            } else if (op == OP_sub) {
                int32_t ovf_lbl = tb_new_label(c);
                a64_subs_rr32(c, A64_X4, A64_X0, A64_X1);
                a64_b_cond_lbl(c, A64_CC_VS, ovf_lbl);
                a64_stp_jsval(c, A64_X4, A64_XZR, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, cont_lbl);
                tb_bind_label(c, ovf_lbl);
                a64_scvtf_dx32(c, A64_D0, A64_X0);
                a64_scvtf_dx32(c, A64_D1, A64_X1);
                a64_b_lbl(c, do_f64_lbl);
            } else { /* OP_mul */
                int32_t ovf_lbl = tb_new_label(c);
                int32_t store_i32_lbl = tb_new_label(c);
                a64_smull_rr(c, A64_X4, A64_X0, A64_X1);
                a64_cmp_sxtw(c, A64_X4, A64_X4);
                a64_b_cond_lbl(c, A64_CC_NE, ovf_lbl);
                a64_cbnz_lbl(c, 0, A64_X4, store_i32_lbl);
                /* Check 0 * (-x) -> -0.0 */
                a64_orr_rr(c, 0, A64_X5, A64_X0, A64_X1);
                a64_tbnz_lbl(c, A64_X5, 31, ovf_lbl);
                tb_bind_label(c, store_i32_lbl);
                a64_mov_rr(c, 0, A64_X4, A64_X4); /* zero-extend W4 -> X4 */
                a64_stp_jsval(c, A64_X4, A64_XZR, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_b_lbl(c, cont_lbl);
                tb_bind_label(c, ovf_lbl);
                a64_scvtf_dx32(c, A64_D0, A64_X0);
                a64_scvtf_dx32(c, A64_D1, A64_X1);
                a64_b_lbl(c, do_f64_lbl);
            }
        }

        /* Mixed Int32 / Float64 operand conversion */
        tb_bind_label(c, try_f64_lbl);
        {
            int32_t lhs_not_i32 = tb_new_label(c);
            int32_t chk_rhs_lbl = tb_new_label(c);
            a64_cbnz_lbl(c, 0, A64_X2, lhs_not_i32);
            a64_scvtf_dx32(c, A64_D0, A64_X0);
            a64_b_lbl(c, chk_rhs_lbl);
            tb_bind_label(c, lhs_not_i32);
            a64_cmp_ri(c, 0, A64_X2, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_fmov_dx(c, A64_D0, A64_X0);

            tb_bind_label(c, chk_rhs_lbl);
            a64_cbnz_lbl(c, 0, A64_X3, rhs_f64_lbl);
            a64_scvtf_dx32(c, A64_D1, A64_X1);
            a64_b_lbl(c, do_f64_lbl);
            tb_bind_label(c, rhs_f64_lbl);
            a64_cmp_ri(c, 0, A64_X3, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_fmov_dx(c, A64_D1, A64_X1);
        }

        tb_bind_label(c, do_f64_lbl);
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
        return;
    }

    if (op == OP_mod) {
        a64_orr_rr(c, 0, A64_X4, A64_X2, A64_X3);
        a64_cbnz_lbl(c, 0, A64_X4, slow_lbl);
        /* Fast non-negative dividend & positive divisor (avoids -0.0 and div-by-zero) */
        a64_cmp_ri(c, 0, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
        a64_cmp_ri(c, 0, A64_X1, 0);
        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
        a64_udiv_rr32(c, A64_X4, A64_X0, A64_X1);
        a64_msub(c, 0, A64_X4, A64_X4, A64_X1, A64_X0);
        a64_stp_jsval(c, A64_X4, A64_XZR, A64_TJIT_SP, -32);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        tb_bind_label(c, cont_lbl);
        return;
    }

    /* Bitwise & Shifts: OP_and, OP_or, OP_xor, OP_shl, OP_sar, OP_shr */
    a64_orr_rr(c, 0, A64_X4, A64_X2, A64_X3);
    a64_cbnz_lbl(c, 0, A64_X4, slow_lbl);
    if (op == OP_and)
        a64_and_rr(c, 0, A64_X4, A64_X0, A64_X1);
    else if (op == OP_or)
        a64_orr_rr(c, 0, A64_X4, A64_X0, A64_X1);
    else if (op == OP_xor)
        a64_eor_rr(c, 0, A64_X4, A64_X0, A64_X1);
    else if (op == OP_shl)
        a64_lslv_rr(c, 0, A64_X4, A64_X0, A64_X1);
    else if (op == OP_sar)
        a64_asrv_rr(c, 0, A64_X4, A64_X0, A64_X1);
    else { /* OP_shr (unsigned >>>: values >= 2^31 box as Float64) */
        int32_t shr_i32_lbl = tb_new_label(c);
        a64_lsrv_rr(c, 0, A64_X4, A64_X0, A64_X1);
        a64_tbz_lbl(c, A64_X4, 31, shr_i32_lbl);
        a64_scvtf_dx64(c, A64_D0, A64_X4); /* X4 is zero-extended uint32_t! */
        a64_fmov_xd(c, A64_X4, A64_D0);
        a64_mov_ri64(c, A64_X5, JS_TAG_FLOAT64);
        a64_stp_jsval(c, A64_X4, A64_X5, A64_TJIT_SP, -32);
        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
        a64_b_lbl(c, cont_lbl);
        tb_bind_label(c, shr_i32_lbl);
    }
    a64_stp_jsval(c, A64_X4, A64_XZR, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    tb_bind_label(c, cont_lbl);
}

static void a64_emit_cmp_op(A64CompileCtx *cu, uint32_t pos, int op)
{
    TJitBuf *c = &cu->code;
    int32_t cont_lbl = tb_new_label(c);
    int32_t try_f64_lbl = tb_new_label(c);
    int32_t do_fcmp_lbl = tb_new_label(c);
    int32_t store_bool_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_binop, (uint32_t)op, 0, NULL);

    a64_ldp_jsval(c, A64_X0, A64_X2, A64_TJIT_SP, -32);
    a64_ldp_jsval(c, A64_X1, A64_X3, A64_TJIT_SP, -16);
    a64_orr_rr(c, 0, A64_X4, A64_X2, A64_X3);
    a64_cbnz_lbl(c, 0, A64_X4, try_f64_lbl);

    /* Fast Int32 comparison */
    a64_cmp_rr(c, 0, A64_X0, A64_X1);
    uint8_t icc = (op == OP_lt)                         ? A64_CC_LT
                  : (op == OP_lte)                      ? A64_CC_LE
                  : (op == OP_gt)                       ? A64_CC_GT
                  : (op == OP_gte)                      ? A64_CC_GE
                  : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                        : A64_CC_NE;
    a64_cset(c, 0, A64_X0, icc);
    a64_b_lbl(c, store_bool_lbl);

    /* Mixed Int32 / Float64 comparison (IEEE-754 NaN-exact) */
    tb_bind_label(c, try_f64_lbl);
    {
        int32_t lhs_not_i32 = tb_new_label(c);
        int32_t chk_rhs = tb_new_label(c);
        int32_t rhs_not_i32 = tb_new_label(c);
        a64_cbnz_lbl(c, 0, A64_X2, lhs_not_i32);
        a64_scvtf_dx32(c, A64_D0, A64_X0);
        a64_b_lbl(c, chk_rhs);
        tb_bind_label(c, lhs_not_i32);
        a64_cmp_ri(c, 0, A64_X2, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_fmov_dx(c, A64_D0, A64_X0);

        tb_bind_label(c, chk_rhs);
        a64_cbnz_lbl(c, 0, A64_X3, rhs_not_i32);
        a64_scvtf_dx32(c, A64_D1, A64_X1);
        a64_b_lbl(c, do_fcmp_lbl);
        tb_bind_label(c, rhs_not_i32);
        a64_cmp_ri(c, 0, A64_X3, JS_TAG_FLOAT64);
        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
        a64_fmov_dx(c, A64_D1, A64_X1);
    }

    tb_bind_label(c, do_fcmp_lbl);
    a64_fcmp_dd(c, A64_D0, A64_D1);
    if (op == OP_lt) {
        a64_cset(c, 0, A64_X0, A64_CC_MI);
    } else if (op == OP_lte) {
        a64_cset(c, 0, A64_X0, A64_CC_LS);
    } else if (op == OP_gt) {
        a64_cset(c, 0, A64_X0, A64_CC_GT);
    } else if (op == OP_gte) {
        a64_cset(c, 0, A64_X0, A64_CC_GE);
    } else if (op == OP_eq || op == OP_strict_eq) {
        int32_t nan_f = tb_new_label(c);
        a64_mov_ri32(c, A64_X0, 0);
        a64_b_cond_lbl(c, A64_CC_VS, nan_f);
        a64_cset(c, 0, A64_X0, A64_CC_EQ);
        tb_bind_label(c, nan_f);
    } else {
        int32_t nan_t = tb_new_label(c);
        a64_mov_ri32(c, A64_X0, 1);
        a64_b_cond_lbl(c, A64_CC_VS, nan_t);
        a64_cset(c, 0, A64_X0, A64_CC_NE);
        tb_bind_label(c, nan_t);
    }

    tb_bind_label(c, store_bool_lbl);
    a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
    tb_bind_label(c, cont_lbl);
}

#ifdef QJS_PROPERTY_IC
/* Load JSPropertyICSite* into X11 (baked if allocated, 0 -> poly_lbl if JS_IC_DISABLED, else dynamic lookup) */
static int a64_emit_load_ic_site_ex(TJitBuf *c, JSContext *ctx, JSFunctionBytecode *b,
                                    const uint8_t *bc, uint32_t pos, int32_t slow_lbl,
                                    int32_t poly_lbl)
{
    if (b->property_ic == JS_IC_DISABLED) {
        a64_movz(c, 1, A64_X11, 0, 0);
        return 1; /* known megamorphic/disabled */
    }
    JSPropertyICSite *site = tc_compile_ic_site(ctx, b, bc + pos);
    if (site && ((uintptr_t)site & 3u) == 0u && (uintptr_t)site > 8u) {
        a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)site);
        return site->megamorphic ? 1 : 0;
    }
    uint32_t midx = pos >> 2;
    int32_t not_dis_lbl = tb_new_label(c);
    a64_ldr64(c, A64_X11, A64_X26, (int64_t)offsetof(JSFunctionBytecode, property_ic));
    a64_cmp_ri(c, 1, A64_X11, (int64_t)(uintptr_t)JS_IC_DISABLED);
    a64_b_cond_lbl(c, A64_CC_NE, not_dis_lbl);
    a64_movz(c, 1, A64_X11, 0, 0);
    a64_b_lbl(c, poly_lbl);
    tb_bind_label(c, not_dis_lbl);
    a64_cmp_ri(c, 1, A64_X11, JS_IC_TAG_MAX);
    a64_b_cond_lbl(c, A64_CC_LS, slow_lbl);
    a64_ldr32(c, A64_X12, A64_X11, (int64_t)offsetof(JSPropertyIC, map_count));
    a64_cmp_ri(c, 0, A64_X12, (int64_t)midx);
    a64_b_cond_lbl(c, A64_CC_LS, slow_lbl);
    a64_ldr64(c, A64_X11, A64_X11,
              (int64_t)(offsetof(JSPropertyIC, map) + (size_t)midx * sizeof(JSPropertyICSite *)));
    a64_cmp_ri(c, 1, A64_X11, 8);
    a64_b_cond_lbl(c, A64_CC_LS, slow_lbl);
    a64_lsl_ri(c, 1, A64_X12, A64_X11, 62);
    a64_cbnz_lbl(c, 1, A64_X12, slow_lbl);
    return 0;
}
#endif

static int a64_emit_pass1(A64CompileCtx *cu)
{
    JSContext *ctx = cu->ctx;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->code;

    cu->frame_bytes = a64_emit_tjit_tier1_prologue(c, 0u);
    a64_emit_load_pinned_state(c);

    if (cu->is_coro) {
        int32_t coro_start_lbl = tb_new_label(c);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_cbz_lbl(c, 1, A64_X9, coro_start_lbl);
        a64_br(c, A64_X9);
        tb_bind_label(c, coro_start_lbl);
    }
    cu->body_start_lbl = tb_new_label(c);
    tb_bind_label(c, cu->body_start_lbl);
    a64_bti_c(c);

    for (uint32_t pos = 0; pos < bc_len;) {
        if (cu->elide.elide_rest_loc >= 0 && pos == cu->elide.elide_rest_start) {
            pos = cu->elide.elide_rest_end;
            continue;
        }
        if (cu->elide.elide_args_loc >= 0 && pos == cu->elide.elide_args_start) {
            pos = cu->elide.elide_args_end;
            continue;
        }
        if (cu->pc_labels[pos] >= 0) {
            tb_bind_label(c, cu->pc_labels[pos]);
            if (cu->backedge_tgts[pos >> 3] & (1u << (pos & 7u)))
                a64_bti_c(c);
        }

        /* Loop back-edge interrupt counter poll */
        if (cu->backedge_tgts[pos >> 3] & (1u << (pos & 7u))) {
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
            int32_t cont_lbl = tb_new_label(c);
            void *intr_fn = (!cu->is_coro && !cu->force_no_spec)
                                ? (void *)(uintptr_t)tjit_slow_interrupt_tier1_osr
                                : (void *)(uintptr_t)tjit_slow_interrupt;
            int32_t slow_lbl =
                a64_add_cold(cu, A64_COLD_INTERRUPT, pos, cont_lbl, intr_fn, 0, 0, NULL);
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
                if (op1 == OP_get_length) {
                    int32_t cont = tb_new_label(c);
                    int32_t slow = a64_add_cold(cu, A64_COLD_HELPER0_U32, p1, cont,
                                                (void *)(uintptr_t)tjit_slow_elided_args_length,
                                                (uint32_t)cu->elide.elide_args_loc, 0, NULL);
                    a64_ldr32(c, A64_X4, A64_TJIT_LOC,
                              (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                    a64_cmn_ri(c, 0, A64_X4, 1); /* JS_TAG_OBJECT == -1 */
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
                int32_t slow = a64_add_cold(cu, A64_COLD_HELPER0_U32, p2, cont,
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
                        a64_ldr32(c, A64_X4, A64_TJIT_LOC,
                                  (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                        a64_cmn_ri(c, 0, A64_X4, 1); /* JS_TAG_OBJECT == -1 */
                        a64_b_cond_lbl(c, A64_CC_EQ, slow_push);
                        a64_ldr32(c, A64_X2, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                        a64_mov_ri32(c, A64_X3, cidx);
                        a64_cmp_rr(c, 0, A64_X3, A64_X2);
                        a64_b_cond_lbl(c, A64_CC_HS, slow_push);
                        a64_ldr64(c, A64_X2, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X2, cidx * 16);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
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
                    int breg = is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                    a64_ldp_jsval(c, A64_X0, A64_X1, breg, (int32_t)(sidx * 16u));
                    a64_ldr32(c, A64_X4, A64_TJIT_LOC,
                              (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                    a64_cmn_ri(c, 0, A64_X4, 1); /* JS_TAG_OBJECT == -1 */
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_push);
                    a64_cbnz_lbl(c, 0, A64_X1, slow_push);
                    a64_ldr32(c, A64_X2, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                    a64_cmp_rr(c, 0, A64_X0, A64_X2);
                    a64_b_cond_lbl(c, A64_CC_HS, slow_push);
                    a64_uxtw(c, A64_X0, A64_X0);
                    a64_ldr64(c, A64_X2, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
                    a64_add_ext64(c, A64_X2, A64_X2, A64_X0, 4);
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X2, 0);
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_b_lbl(c, cont);
                    tb_bind_label(c, slow_push);
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_b_lbl(c, slow);
                }
                tb_bind_label(c, cont);
                pos = p2 + 1u;
                continue;
            }
        }
        if (cu->elide.elide_rest_loc >= 0 && pos == cu->elide.elide_rest_apply_start) {
            int32_t cont = tb_new_label(c);
            int32_t slow = a64_add_cold(
                cu, A64_COLD_HELPER0_U32, cu->elide.elide_rest_apply_end - 3u, cont,
                (void *)(uintptr_t)tjit_slow_apply_elided_rest,
                cu->elide.elide_rest_first | ((uint32_t)cu->elide.elide_rest_is_method << 8), 0,
                NULL);
            a64_b_lbl(c, slow);
            tb_bind_label(c, cont);
            pos = cu->elide.elide_rest_apply_end;
            continue;
        }

        switch (op) {
        case OP_nop:
#ifdef QJS_DEBUGGER
        {
            int32_t nop_skip = tb_new_label(c);
            a64_ldr64(c, A64_X0, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X0, A64_X0, (int64_t)offsetof(JSRuntime, debugger));
            a64_cbz_lbl(c, 1, A64_X0, nop_skip);
            a64_mov_ri32(c, A64_X1, (int32_t)pos);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_debug_nop, 0);
            a64_cbz_lbl(c, 0, A64_X0, nop_skip);
            a64_cmp_ri(c, 0, A64_X0, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, cu->exit_return_lbl);
            a64_b_lbl(c, cu->exit_exception_lbl);
            tb_bind_label(c, nop_skip);
        }
#endif
        break;

        /* ---- Constants & Immediates ---- */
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
            a64_emit_push_i32(c, (int8_t)bc[pos + 1]);
            break;
        case OP_push_i16:
            a64_emit_push_i32(c, (int16_t)get_u16(bc + pos + 1));
            break;
        case OP_push_i32:
            a64_emit_push_i32(c, (int32_t)get_u32(bc + pos + 1));
            break;
        case OP_push_bigint_i32:
            a64_emit_push_tag_val(c, JS_TAG_SHORT_BIG_INT, (uint32_t)get_u32(bc + pos + 1));
            break;
        case OP_undefined:
            a64_emit_push_tag_val(c, JS_TAG_UNDEFINED, 0);
            break;
        case OP_null:
            a64_emit_push_tag_val(c, JS_TAG_NULL, 0);
            break;
        case OP_push_false:
            a64_emit_push_tag_val(c, JS_TAG_BOOL, 0);
            break;
        case OP_push_true:
            a64_emit_push_tag_val(c, JS_TAG_BOOL, 1);
            break;
        case OP_push_empty_string: {
            void *es = ctx->rt->atom_array[JS_ATOM_empty_string];
            a64_mov_ri64(c, A64_X0, (uint64_t)(uintptr_t)es);
            a64_ldr32(c, A64_X2, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X2, A64_X2, 1);
            a64_str32(c, A64_X2, A64_X0, A64_QJS_REF_COUNT_OFF);
            a64_mov_ri64(c, A64_X1, (uint64_t)(int64_t)JS_TAG_STRING);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_push_atom_value: {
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
                    int32_t b_slow = a64_add_cold(cu, A64_COLD_HELPER2_U32, pos, b_done,
                                                  (void *)(uintptr_t)tjit_slow_get_field, atom,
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
                int32_t atag =
                    (aptr->atom_type == JS_ATOM_TYPE_STRING) ? JS_TAG_STRING : JS_TAG_SYMBOL;
                a64_mov_ri64(c, A64_X0, (uint64_t)(uintptr_t)aptr);
                a64_ldr32(c, A64_X2, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X2, A64_X2, 1);
                a64_str32(c, A64_X2, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_mov_ri64(c, A64_X1, (uint64_t)(int64_t)atag);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            }
            a64_mov_ri32(c, A64_X1, (int32_t)atom);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_push_atom_value, 1);
            break;
        }
        case OP_push_const8:
        case OP_push_const: {
            uint32_t cidx = (op == OP_push_const8) ? bc[pos + 1] : get_u32(bc + pos + 1);
            if (b->cpool && cidx < (uint32_t)b->cpool_count) {
                JSValue cv = b->cpool[cidx];
                if (!JS_VALUE_HAS_REF_COUNT(cv)) {
                    a64_emit_push_tag_val(c, JS_VALUE_GET_TAG(cv), cv.u.uint64);
                    break;
                }
            }
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_CPOOL, (int32_t)(cidx * 16u));
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_push_this: {
            if (b->is_strict_mode) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            } else {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                                (void *)(uintptr_t)tjit_slow_push_this, 0, 0, NULL);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
                a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr32(c, A64_X2, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X2, A64_X2, 1);
                a64_str32(c, A64_X2, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                tb_bind_label(c, cont_lbl);
            }
            break;
        }

        /* ---- Stack Manipulations & Permutations ---- */
        case OP_drop:
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_emit_free_jsval(cu, pos, A64_X0, A64_X1, A64_X2);
            break;
        case OP_nip: /* a b -> b */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_emit_free_jsval(cu, pos, A64_X0, A64_X1, A64_X2);
            break;
        case OP_nip1: /* a b c -> b c */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -48);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_emit_free_jsval(cu, pos, A64_X0, A64_X1, A64_X2);
            break;
        case OP_dup:
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        case OP_dup1: /* a b -> a a b */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        case OP_dup2: /* a b -> a b a b */
            for (int k = 0; k < 2; k++) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32 + k * 16);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, k * 16);
            }
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            break;
        case OP_dup3: /* a b c -> a b c a b c */
            for (int k = 0; k < 3; k++) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48 + k * 16);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, k * 16);
            }
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
            break;
        case OP_insert2: /* obj a -> a obj a */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        case OP_insert3: /* obj prop a -> a obj prop a */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -48);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        case OP_insert4: /* this obj prop a -> a this obj prop a */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            for (int k = -1; k >= -3; k--) {
                a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, (k - 1) * 16);
                a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, k * 16);
            }
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X4);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        case OP_swap:
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            break;
        case OP_swap2: /* a b c d -> c d a b */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -64);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -48);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            break;
        case OP_perm3: /* sp[-3] <-> sp[-2] */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -48);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            break;
        case OP_perm4: /* tmp=sp[-2]; sp[-2]=sp[-3]; sp[-3]=sp[-4]; sp[-4]=tmp */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -48);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -64);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -48);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
            break;
        case OP_perm5: /* tmp=sp[-2]; sp[-2]=sp[-3]; sp[-3]=sp[-4]; sp[-4]=sp[-5]; sp[-5]=tmp */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            for (int k = -2; k >= -4; k--) {
                a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, (k - 1) * 16);
                a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, k * 16);
            }
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -80);
            break;
        case OP_rot3l:
        case OP_rot4l:
        case OP_rot5l: {
            int n = (op == OP_rot3l) ? 3 : ((op == OP_rot4l) ? 4 : 5);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -n * 16);
            for (int k = -n; k < -1; k++) {
                a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, (k + 1) * 16);
                a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, k * 16);
            }
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            break;
        }
        case OP_rot3r: /* tmp=sp[-1]; sp[-1]=sp[-2]; sp[-2]=sp[-3]; sp[-3]=tmp */
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -48);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -32);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
            break;

        /* ---- Locals, Arguments & Closure VarRefs ---- */
        case OP_get_loc0_loc1:
            for (int k = 0; k < 2; k++) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, k * 16);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, k * 16);
            }
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
            break;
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
            int is_a = (op >= OP_get_arg0 && op <= OP_get_arg3) || op == OP_get_arg;
            int breg = is_a ? A64_TJIT_ARG : A64_TJIT_LOC;
            uint32_t idx =
                is_a ? ((op == OP_get_arg) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_get_arg0))
                     : ((op == OP_get_loc8)  ? bc[pos + 1]
                        : (op == OP_get_loc) ? get_u16(bc + pos + 1)
                                             : (uint32_t)(op - OP_get_loc0));
            a64_ldp_jsval(c, A64_X0, A64_X1, breg, (int32_t)(idx * 16u));
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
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
        case OP_put_arg: {
            int is_a = (op >= OP_put_arg0 && op <= OP_put_arg3) || op == OP_put_arg;
            int breg = is_a ? A64_TJIT_ARG : A64_TJIT_LOC;
            uint32_t idx =
                is_a ? ((op == OP_put_arg) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_put_arg0))
                     : ((op == OP_put_loc8)  ? bc[pos + 1]
                        : (op == OP_put_loc) ? get_u16(bc + pos + 1)
                                             : (uint32_t)(op - OP_put_loc0));
            int32_t disp = (int32_t)(idx * 16u);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_ldp_jsval(c, A64_X0, A64_X1, breg, disp);
            a64_stp_jsval(c, A64_X2, A64_X3, breg, disp);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_emit_free_loc_jsval(cu, pos, is_a, A64_X0, A64_X1, A64_X4);
            break;
        }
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
            int is_a = (op >= OP_set_arg0 && op <= OP_set_arg3) || op == OP_set_arg;
            int breg = is_a ? A64_TJIT_ARG : A64_TJIT_LOC;
            uint32_t idx =
                is_a ? ((op == OP_set_arg) ? get_u16(bc + pos + 1) : (uint32_t)(op - OP_set_arg0))
                     : ((op == OP_set_loc8)  ? bc[pos + 1]
                        : (op == OP_set_loc) ? get_u16(bc + pos + 1)
                                             : (uint32_t)(op - OP_set_loc0));
            int32_t disp = (int32_t)(idx * 16u);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_emit_jsval_dup_inline(c, A64_X2, A64_X3, A64_X4);
            a64_ldp_jsval(c, A64_X0, A64_X1, breg, disp);
            a64_stp_jsval(c, A64_X2, A64_X3, breg, disp);
            a64_emit_free_loc_jsval(cu, pos, is_a, A64_X0, A64_X1, A64_X4);
            break;
        }
        case OP_set_loc_uninitialized: {
            uint32_t idx = get_u16(bc + pos + 1);
            int32_t disp = (int32_t)(idx * 16u);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, disp);
            a64_mov_ri64(c, A64_X2, JS_TAG_UNINITIALIZED);
            a64_stp_jsval(c, A64_XZR, A64_X2, A64_TJIT_LOC, disp);
            a64_emit_free_jsval(cu, pos, A64_X0, A64_X1, A64_X3);
            break;
        }
        case OP_get_loc_check: {
            uint32_t idx = get_u16(bc + pos + 1);
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER2_U32, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_loc_check, idx, 0u, NULL);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, (int32_t)(idx * 16u));
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_put_loc_check: {
            uint32_t idx = get_u16(bc + pos + 1);
            int32_t disp = (int32_t)(idx * 16u);
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER2_U32, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_loc_check, idx, 1u, NULL);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, disp);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_LOC, disp);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_emit_free_jsval(cu, pos, A64_X0, A64_X1, A64_X4);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_put_loc_check_init: {
            uint32_t idx = get_u16(bc + pos + 1);
            int32_t disp = (int32_t)(idx * 16u);
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER2_U32, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_loc_check, idx, 2u, NULL);
            a64_ldr32(c, A64_X1, A64_TJIT_LOC, disp + 8);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_LOC, disp);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_inc_loc:
        case OP_dec_loc: {
            uint32_t idx = bc[pos + 1];
            int32_t disp = (int32_t)(idx * 16u);
            int is_dec = (op == OP_dec_loc);
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl =
                a64_add_cold(cu, A64_COLD_HELPER2_U32, pos, cont_lbl,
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
            int32_t disp = (int32_t)(idx * 16u);
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_add_loc, idx, 0, NULL);
            a64_ldp_jsval(c, A64_X0, A64_X2, A64_TJIT_LOC, disp);
            a64_ldp_jsval(c, A64_X1, A64_X3, A64_TJIT_SP, -16);
            a64_orr_rr(c, 0, A64_X4, A64_X2, A64_X3);
            a64_cbnz_lbl(c, 0, A64_X4, slow_lbl);
            a64_adds_rr32(c, A64_X0, A64_X0, A64_X1);
            a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
            a64_str64(c, A64_X0, A64_TJIT_LOC, disp);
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
            if (op != OP_get_var_ref_check && next_pos + 5u <= bc_len &&
                cu->pc_labels[next_pos] < 0 &&
                !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                bc[next_pos] == OP_get_field && get_u32(bc + next_pos + 1u) == JS_ATOM_length) {
                uint32_t after_gf = next_pos + 5u;
                if (after_gf < bc_len) {
                    if (cu->pc_labels[after_gf] < 0)
                        cu->pc_labels[after_gf] = tb_new_label(c);
                    cu->boundaries[after_gf >> 3] |= (uint8_t)(1u << (after_gf & 7u));
                    int32_t vlen_miss = tb_new_label(c);
                    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                    a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
                    a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                    a64_add_ri(c, 0, A64_X2, A64_X1, 7);
                    a64_cmp_ri(c, 0, A64_X2, 1);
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
                    a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                                 (void *)(uintptr_t)tjit_slow_var_ref_tdz, idx, 0, NULL);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            }
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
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
            int is_set = (op == OP_set_var_ref || (op >= OP_set_var_ref0 && op <= OP_set_var_ref3));
            uint32_t idx = (op == OP_put_var_ref || op == OP_set_var_ref)
                               ? get_u16(bc + pos + 1)
                               : (is_set ? (uint32_t)(op - OP_set_var_ref0)
                                         : (uint32_t)(op - OP_put_var_ref0));
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
            a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
            a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
            a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            if (is_set)
                a64_emit_jsval_dup_inline(c, A64_X2, A64_X3, A64_X4);
            else
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_X9, 0);
            a64_emit_free_jsval(cu, pos, A64_X0, A64_X1, A64_X4);
            break;
        }
        case OP_put_var_ref_check:
        case OP_put_var_ref_check_init: {
            uint32_t idx = get_u16(bc + pos + 1);
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_tdz = a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_var_ref_tdz, idx, 0, NULL);
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
            a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
            a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
            if (op == OP_put_var_ref_check) {
                a64_b_cond_lbl(c, A64_CC_EQ, slow_tdz);
                a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X2, A64_X3, A64_X9, 0);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_emit_free_jsval(cu, pos, A64_X0, A64_X1, A64_X4);
            } else {
                a64_b_cond_lbl(c, A64_CC_NE, slow_tdz);
                a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X2, A64_X3, A64_X9, 0);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            }
            tb_bind_label(c, cont_lbl);
            break;
        }

        /* ---- Global Variables (Inline TJitGlobalCell + Cold Slow Fill) ---- */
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
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER3_VAR, pos, cont_lbl,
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
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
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
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER3_VAR, pos, cont_lbl,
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
                a64_ldr32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X4, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X0, A64_QJS_REF_COUNT_OFF);
                tb_bind_label(c, w_ok);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_ldp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, 0);
                a64_stp_jsval(c, A64_X2, A64_X3, A64_X9, 0);
            } else {
                a64_b_lbl(c, slow_lbl);
            }
            tb_bind_label(c, cont_lbl);
            break;
        }

        /* ---- Arithmetic, Bitwise & Comparisons ---- */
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
        case OP_shr:
            a64_emit_numeric_binop(cu, pos, op);
            break;
        case OP_pow: {
            a64_mov_ri32(c, A64_X1, OP_pow);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_binop, 1);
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
            if (next_pos < bc_len && cu->pc_labels[next_pos] < 0 &&
                !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u)))) {
                int nop = bc[next_pos];
                if (nop == OP_if_false8 || nop == OP_if_false || nop == OP_if_true8 ||
                    nop == OP_if_true) {
                    uint8_t *cb_st = jrt ? tjit_a64_ensure_cmp_br_stub(jrt, op) : NULL;
                    if (cb_st) {
                        int is_false = (nop == OP_if_false8 || nop == OP_if_false);
                        int32_t br_tgt = tc_branch_target(bc, next_pos, nop);
                        int32_t br_lbl = cu->pc_labels[br_tgt];
                        int32_t fall_lbl = tb_new_label(c), non_i32_lbl = tb_new_label(c),
                                post_slow_lbl = tb_new_label(c);
                        int32_t slow_lbl =
                            a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, post_slow_lbl,
                                         (void *)(uintptr_t)tjit_slow_binop, (uint32_t)op, 0, NULL);
                        uint8_t true_cc = (op == OP_lt)                         ? A64_CC_LT
                                          : (op == OP_lte)                      ? A64_CC_LE
                                          : (op == OP_gt)                       ? A64_CC_GT
                                          : (op == OP_gte)                      ? A64_CC_GE
                                          : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                                                : A64_CC_NE;
                        uint8_t taken_cc = is_false ? (true_cc ^ 1u) : true_cc;

                        a64_ldp_jsval(c, A64_X0, A64_X2, A64_TJIT_SP, -32);
                        a64_ldp_jsval(c, A64_X1, A64_X3, A64_TJIT_SP, -16);
                        a64_orr_rr(c, 0, A64_X4, A64_X2, A64_X3);
                        a64_cbnz_lbl(c, 0, A64_X4, non_i32_lbl);
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                        a64_cmp_rr(c, 0, A64_X0, A64_X1);
                        a64_b_cond_lbl(c, taken_cc, br_lbl);
                        a64_b_lbl(c, fall_lbl);

                        tb_bind_label(c, non_i32_lbl);
                        a64_call_stub_ptr(c, jrt, cb_st);
                        a64_cmp_ri(c, 0, A64_X0, 0);
                        a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                        a64_b_cond_lbl(c, is_false ? A64_CC_EQ : A64_CC_NE, br_lbl);
                        a64_b_lbl(c, fall_lbl);

                        tb_bind_label(c, post_slow_lbl);
                        a64_ldr32(c, A64_X0, A64_TJIT_SP, -16);
                        a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        if (is_false)
                            a64_cbz_lbl(c, 0, A64_X0, br_lbl);
                        else
                            a64_cbnz_lbl(c, 0, A64_X0, br_lbl);

                        tb_bind_label(c, fall_lbl);
                        next_pos += (uint32_t)tc_opcode_size(nop);
                        break;
                    }
                }
            }
            a64_emit_cmp_op(cu, pos, op);
            break;
        }
        case OP_neg: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t try_f64 = tb_new_label(c);
            int32_t neg_zero = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_binop, OP_neg, 0, NULL);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_cbnz_lbl(c, 0, A64_X1, try_f64);
            a64_cbz_lbl(c, 0, A64_X0, neg_zero);
            a64_negs_r32(c, A64_X2, A64_X0);
            a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
            a64_stp_jsval(c, A64_X2, A64_XZR, A64_TJIT_SP, -16);
            a64_b_lbl(c, cont_lbl);
            tb_bind_label(c, neg_zero);
            a64_mov_ri64(c, A64_X2, 0x8000000000000000ULL);
            a64_mov_ri64(c, A64_X3, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_b_lbl(c, cont_lbl);
            tb_bind_label(c, try_f64);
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
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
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
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl =
                a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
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
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl =
                a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                             (void *)(uintptr_t)tjit_slow_post_inc_dec, (uint32_t)op, 0, NULL);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
            if (op == OP_post_dec)
                a64_subs_ri32(c, A64_X2, A64_X0, 1);
            else
                a64_adds_ri32(c, A64_X2, A64_X0, 1);
            a64_b_cond_lbl(c, A64_CC_VS, slow_lbl);
            a64_stp_jsval(c, A64_X2, A64_XZR, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_plus: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_plus, 0, 0, NULL);
            a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
            a64_cbz_lbl(c, 0, A64_X1, cont_lbl);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_lnot: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_lnot, 0, 0, NULL);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_lsr_ri(c, 0, A64_X2, A64_X1, 1); /* (tag >> 1) == 0 iff INT(0) or BOOL(1) */
            a64_cbnz_lbl(c, 0, A64_X2, slow_lbl);
            a64_cmp_ri(c, 0, A64_X0, 0);
            a64_cset(c, 0, A64_X0, A64_CC_EQ);
            a64_mov_ri64(c, A64_X1, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_is_undefined:
        case OP_is_null:
        case OP_is_undefined_or_null: {
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            if (op == OP_is_undefined_or_null) {
                a64_sub_ri(c, 0, A64_X2, A64_X1, JS_TAG_NULL); /* NULL=2, UNDEFINED=3 */
                a64_cmp_ri(c, 0, A64_X2, 1);
                a64_cset(c, 0, A64_X2, A64_CC_LS);
            } else {
                a64_cmp_ri(c, 0, A64_X1, (op == OP_is_undefined) ? JS_TAG_UNDEFINED : JS_TAG_NULL);
                a64_cset(c, 0, A64_X2, A64_CC_EQ);
            }
            a64_mov_ri64(c, A64_X3, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X2, A64_X3, A64_TJIT_SP, -16);
            a64_emit_free_jsval(cu, pos, A64_X0, A64_X1, A64_X4);
            break;
        }
        case OP_typeof:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_typeof, 1);
            break;
        case OP_typeof_is_undefined:
        case OP_typeof_is_function:
            a64_mov_ri32(c, A64_X1, (op == OP_typeof_is_function) ? 1 : 0);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_typeof_is, 1);
            break;
        case OP_in: {
            uint8_t *in_st = jrt ? tjit_a64_ensure_in_fast_stub(jrt) : NULL;
            if (in_st) {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                                (void *)(uintptr_t)tjit_slow_in, 0, 0, NULL);
                a64_call_stub_ptr(c, jrt, in_st);
                a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_in, 1);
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
                int32_t io_sl = a64_add_cold(cu, A64_COLD_HELPER0_PTR, pos, io_ok,
                                             (void *)(uintptr_t)tjit_slow_instanceof, 0, 0, io_c);
                a64_emit_inline_instanceof_ic(c, ctx, io_c, io_sl, io_ok);
                break;
            }
#endif
            a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)io_c);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_instanceof, 1);
            break;
        }

        /* ---- Branches & Control Flow ---- */
        case OP_goto8:
        case OP_goto16:
        case OP_goto: {
            int32_t tgt = tc_branch_target(bc, pos, op);
            a64_b_lbl(c, cu->pc_labels[tgt]);
            break;
        }
        case OP_if_false8:
        case OP_if_false:
        case OP_if_true8:
        case OP_if_true: {
            int is_false = (op == OP_if_false8 || op == OP_if_false);
            int32_t tgt = tc_branch_target(bc, pos, op);
            int32_t br_lbl = cu->pc_labels[tgt];
            int32_t fall_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_TO_BOOL_BR, pos, fall_lbl,
                                            (void *)(uintptr_t)tjit_slow_to_bool, 0, 0, NULL);
            cu->stubs[cu->stub_cnt - 1u].branch_lbl = br_lbl;
            cu->stubs[cu->stub_cnt - 1u].is_false_br = (uint8_t)is_false;

            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_lsr_ri(c, 0, A64_X2, A64_X1, 1); /* INT(0) or BOOL(1) */
            a64_cbnz_lbl(c, 0, A64_X2, slow_lbl);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            if (is_false)
                a64_cbz_lbl(c, 0, A64_X0, br_lbl);
            else
                a64_cbnz_lbl(c, 0, A64_X0, br_lbl);
            tb_bind_label(c, fall_lbl);
            break;
        }

        /* ---- Property & Element Access (1-Way Inline DataIC + Shared Poly/Mega RX Stub + Cold Helper) ---- */
        case OP_get_field:
        case OP_get_field2: {
            uint32_t atom = get_u32(bc + pos + 1);
            int is_f2 = (op == OP_get_field2);
#ifdef QJS_PROPERTY_IC
#endif
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl =
                a64_add_cold(cu, A64_COLD_HELPER2_U32, pos, cont_lbl,
                             (void *)(uintptr_t)tjit_slow_get_field, atom, (uint32_t)is_f2, NULL);
#ifdef QJS_PROPERTY_IC
            uint8_t *pget_stub =
                (ctx->rt->property_ic_mode == 1) ? tjit_a64_ensure_poly_get_stub(jrt) : NULL;
            if (ctx->rt->property_ic_mode == 1) {
                int32_t poly_lbl = slow_lbl;
                if (pget_stub) {
                    poly_lbl =
                        a64_add_cold(cu, A64_COLD_POLY_GET, pos, cont_lbl,
                                     (void *)(uintptr_t)pget_stub, atom, (uint32_t)is_f2, NULL);
                    if (poly_lbl >= 0)
                        cu->stubs[cu->stub_cnt - 1u].branch_lbl = slow_lbl;
                    else
                        poly_lbl = slow_lbl;
                }
                TJitStrProtoInfo t1_sp;
                memset(&t1_sp, 0, sizeof(t1_sp));
                int t1_str_len = (!is_f2 && atom == JS_ATOM_length);
                if (!t1_str_len)
                    tc_classify_str_proto(ctx, atom, &t1_sp);
                int32_t t1_try_str = (t1_str_len || t1_sp.mode) ? tb_new_label(c) : slow_lbl;
                a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -16);
                a64_cmn_ri(c, 0, A64_X1, 1); /* JS_TAG_OBJECT == -1 */
                a64_b_cond_lbl(c, A64_CC_NE, t1_try_str);
                if (!is_f2) {
                    a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_cmp_ri(c, 0, A64_X2, 1);
                    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                }
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
                int known_mega = a64_emit_load_ic_site_ex(c, ctx, b, bc, pos, slow_lbl, poly_lbl);
                if (!known_mega) {
                    a64_ldr64(c, A64_X12, A64_X11,
                              (int64_t)offsetof(JSPropertyICSite, primary.shape));
                    a64_cmp_rr(c, 1, A64_X10, A64_X12);
                    a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                    a64_ldr32(c, A64_X13, A64_X11,
                              (int64_t)offsetof(JSPropertyICSite, primary.kind));
                    a64_cmp_ri(c, 0, A64_X13, JS_IC_OWN);
                    a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);

                    /* 1-way JS_IC_OWN inline fast hit */
                    a64_ldr32(c, A64_X12, A64_X11,
                              (int64_t)offsetof(JSPropertyICSite, primary.slot));
                    a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
                    a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X3);
                    if (is_f2) {
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    } else {
                        a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                        a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
                        a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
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
                if (t1_str_len || t1_sp.mode) {
                    a64_b_lbl(c, cont_lbl);
                    tb_bind_label(c, t1_try_str);
                    a64_add_ri(c, 0, A64_X2, A64_X1, 7);
                    a64_cmp_ri(c, 0, A64_X2, 1);
                    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
                    if (t1_str_len) {
                        a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                        a64_cmp_ri(c, 0, A64_X2, 1);
                        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                        a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
                        a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                        a64_ldr32(c, A64_X0, A64_X8, 0);
                        a64_lsl_ri(c, 0, A64_X0, A64_X0, 1);
                        a64_lsr_ri(c, 0, A64_X0, A64_X0, 1);
                        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
                    } else {
                        if (!is_f2) {
                            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                            a64_cmp_ri(c, 0, A64_X2, 1);
                            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                        }
                        a64_mov_ri64(c, A64_X9, (uint64_t)(uintptr_t)t1_sp.sproto);
                        a64_ldr64(c, A64_X10, A64_X9, (int64_t)offsetof(JSObject, shape));
                        a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)t1_sp.sproto_sh);
                        a64_cmp_rr(c, 1, A64_X10, A64_X11);
                        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                        a64_ldr32(c, A64_X12, A64_X10, (int64_t)(t1_sp.prs_off + 4u));
                        a64_mov_ri32(c, A64_X13, (int32_t)atom);
                        a64_cmp_rr(c, 0, A64_X12, A64_X13);
                        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                        a64_ldr32(c, A64_X12, A64_X10, (int64_t)t1_sp.prs_off);
                        a64_lsr_ri(c, 0, A64_X12, A64_X12, 26);
                        a64_mov_ri32(c, A64_X13, JS_PROP_TMASK);
                        a64_tst_rr(c, 0, A64_X12, A64_X13);
                        a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                        a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSObject, prop));
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9,
                                      (int32_t)(t1_sp.slot * (int32_t)sizeof(JSProperty) +
                                                (int32_t)offsetof(JSProperty, u.value)));
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X3);
                        if (is_f2) {
                            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        } else {
                            a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                            a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
                            a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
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
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_put_field, atom, 0, NULL);
#ifdef QJS_PROPERTY_IC
            uint8_t *pput_stub =
                (ctx->rt->property_ic_mode == 1) ? tjit_a64_ensure_poly_put_stub(jrt) : NULL;
            if (ctx->rt->property_ic_mode == 1) {
                int32_t poly_lbl = slow_lbl;
                if (pput_stub) {
                    poly_lbl = a64_add_cold(cu, A64_COLD_POLY_PUT, pos, cont_lbl,
                                            (void *)(uintptr_t)pput_stub, atom, 0, NULL);
                    if (poly_lbl >= 0)
                        cu->stubs[cu->stub_cnt - 1u].branch_lbl = slow_lbl;
                    else
                        poly_lbl = slow_lbl;
                }
                a64_ldp_jsval(c, A64_X8, A64_X1, A64_TJIT_SP, -32);
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_cmp_ri(c, 0, A64_X2, 1);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, shape));
                int known_mega = a64_emit_load_ic_site_ex(c, ctx, b, bc, pos, slow_lbl, poly_lbl);
                if (!known_mega) {
                    int32_t old_ok_lbl = tb_new_label(c);
                    a64_ldr64(c, A64_X12, A64_X11,
                              (int64_t)offsetof(JSPropertyICSite, primary.shape));
                    a64_cmp_rr(c, 1, A64_X10, A64_X12);
                    a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                    a64_ldr32(c, A64_X13, A64_X11,
                              (int64_t)offsetof(JSPropertyICSite, primary.kind));
                    a64_cmp_ri(c, 0, A64_X13, JS_IC_REPLACE);
                    a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                    a64_ldr32(c, A64_X12, A64_X11,
                              (int64_t)offsetof(JSPropertyICSite, primary.slot));
                    a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
                    a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
                    a64_ldp_jsval(c, A64_X3, A64_X4, A64_X14, 0);
                    a64_cmn_ri(c, 0, A64_X4, 9);
                    a64_b_cond_lbl(c, A64_CC_LO, old_ok_lbl);
                    a64_ldr32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
                    a64_cmp_ri(c, 0, A64_X5, 1);
                    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                    {
                        int32_t not_self_pf_lbl = tb_new_label(c);
                        a64_cmp_rr(c, 1, A64_X3, A64_X8);
                        a64_b_cond_lbl(c, A64_CC_NE, not_self_pf_lbl);
                        a64_cmp_ri(c, 0, A64_X5, 2);
                        a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                        tb_bind_label(c, not_self_pf_lbl);
                    }
                    a64_sub_ri(c, 0, A64_X5, A64_X5, 1);
                    a64_str32(c, A64_X5, A64_X3, A64_QJS_REF_COUNT_OFF);
                    tb_bind_label(c, old_ok_lbl);
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_X14, 0);
                    a64_ldr32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_sub_ri(c, 0, A64_X2, A64_X2, 1);
                    a64_str32(c, A64_X2, A64_X8, A64_QJS_REF_COUNT_OFF);
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                } else if (pput_stub) {
                    a64_mov_ri32(c, A64_X3, (int32_t)atom);
                    a64_call_stub_ptr(c, jrt, pput_stub);
                    a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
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
        case OP_get_array_el: {
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_get_array_el, 0, 0, NULL);
            a64_ldp_jsval(c, A64_X8, A64_X2, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X9, A64_X3, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_cbnz_lbl(c, 0, A64_X3, slow_lbl);
            a64_ldr32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            int32_t ge_ta_lbl = tb_new_label(c), ge_i32_lbl = tb_new_label(c);
            int32_t ge_u8_lbl = tb_new_label(c), ge_commit_lbl = tb_new_label(c);
            a64_ldr32(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, A64_X9, A64_X5);
            a64_b_cond_lbl(c, A64_CC_HS, slow_lbl);
            a64_uxtw(c, A64_X9, A64_X9);
            int32_t ge_fast_vals = tb_new_label(c);
            a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_EQ, ge_fast_vals);
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARGUMENTS);
            a64_b_cond_lbl(c, A64_CC_NE, ge_ta_lbl);
            tb_bind_label(c, ge_fast_vals);
            a64_ldrb(c, A64_X5, A64_X8, (int64_t)fa_o);
            a64_mov_ri32(c, A64_X6, fa_m);
            a64_tst_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X5);
            a64_b_lbl(c, ge_commit_lbl);
            tb_bind_label(c, ge_ta_lbl);
            a64_sub_ri(c, 0, A64_X6, A64_X5, JS_CLASS_UINT8C_ARRAY);
            a64_cmp_ri(c, 0, A64_X6, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
            a64_cbz_lbl(c, 1, A64_X10, slow_lbl);
            a64_ldrb(c, A64_X6, A64_X10, (int64_t)offsetof(JSTypedArray, track_rab));
            a64_cbnz_lbl(c, 0, A64_X6, slow_lbl);
            {
                int32_t ge_f64_s = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_FLOAT32_ARRAY);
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
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_FLOAT64_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, ge_i32_lbl);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
            a64_ldr64(c, A64_X0, A64_X10, 0);
            a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
            a64_b_lbl(c, ge_commit_lbl);
            tb_bind_label(c, ge_i32_lbl);
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_INT32_ARRAY);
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
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_UINT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, u8_ok);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_UINT8C_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_u32_lbl);
                tb_bind_label(c, u8_ok);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_ldrb(c, A64_X0, A64_X10, 0);
                a64_movz(c, 1, A64_X1, 0, 0);
                a64_b_lbl(c, ge_commit_lbl);
                tb_bind_label(c, ge_u32_lbl);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_UINT32_ARRAY);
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
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_INT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_u16_lbl);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_ldrb(c, A64_X0, A64_X10, 0);
                a64_sxtb(c, 0, A64_X0, A64_X0);
                a64_movz(c, 1, A64_X1, 0, 0);
                a64_b_lbl(c, ge_commit_lbl);
                tb_bind_label(c, ge_u16_lbl);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_UINT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, ge_i16_lbl);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                a64_ldrh(c, A64_X0, A64_X10, 0);
                a64_movz(c, 1, A64_X1, 0, 0);
                a64_b_lbl(c, ge_commit_lbl);
                tb_bind_label(c, ge_i16_lbl);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_INT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.int16_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                a64_ldrh(c, A64_X0, A64_X10, 0);
                a64_sbfm(c, 0, A64_X0, A64_X0, 0, 15);
                a64_movz(c, 1, A64_X1, 0, 0);
            }
            tb_bind_label(c, ge_commit_lbl);
            a64_ldr32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_get_array_el2: {
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_get_array_el2, 0, 0, NULL);
            a64_ldp_jsval(c, A64_X8, A64_X2, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X9, A64_X3, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_cbnz_lbl(c, 0, A64_X3, slow_lbl);
            int32_t ge2_fast_vals = tb_new_label(c);
            a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_EQ, ge2_fast_vals);
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARGUMENTS);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            tb_bind_label(c, ge2_fast_vals);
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
        case OP_put_array_el: {
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
            int32_t cont_lbl = tb_new_label(c);
            int32_t el_ok_lbl = tb_new_label(c);
            int32_t pe_ta_lbl = tb_new_label(c), pe_i32_lbl = tb_new_label(c);
            int32_t pe_u8_lbl = tb_new_label(c), pe_u8c_lbl = tb_new_label(c),
                    pe_ta_done = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_put_array_el, 0, 0, NULL);
            a64_ldp_jsval(c, A64_X8, A64_X2, A64_TJIT_SP, -48);
            a64_ldp_jsval(c, A64_X9, A64_X3, A64_TJIT_SP, -32);
            a64_cmn_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            a64_cbnz_lbl(c, 0, A64_X3, slow_lbl);
            a64_ldr32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, pe_ta_lbl);
            a64_ldrb(c, A64_X5, A64_X8, (int64_t)fa_o);
            a64_mov_ri32(c, A64_X6, fa_m);
            a64_tst_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            int32_t try_app_lbl = tb_new_label(c);
            a64_ldr32(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, A64_X9, A64_X5);
            a64_b_cond_lbl(c, A64_CC_EQ, try_app_lbl);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            a64_uxtw(c, A64_X9, A64_X9);
            a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 4);
            a64_ldp_jsval(c, A64_X11, A64_X12, A64_X10, 0);
            a64_cmn_ri(c, 0, A64_X12, 9);
            a64_b_cond_lbl(c, A64_CC_LO, el_ok_lbl);
            a64_ldr32(c, A64_X13, A64_X11, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X13, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            {
                int32_t not_self_pae_lbl = tb_new_label(c);
                a64_cmp_rr(c, 1, A64_X11, A64_X8);
                a64_b_cond_lbl(c, A64_CC_NE, not_self_pae_lbl);
                a64_cmp_ri(c, 0, A64_X13, 2);
                a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                tb_bind_label(c, not_self_pae_lbl);
            }
            a64_sub_ri(c, 0, A64_X13, A64_X13, 1);
            a64_str32(c, A64_X13, A64_X11, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, el_ok_lbl);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
            a64_ldr32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
            a64_b_lbl(c, cont_lbl);
            tb_bind_label(c, try_app_lbl);
            {
                size_t ext_o = tjit_bf_layout()->obj_ext_off;
                uint8_t ext_m = tjit_bf_layout()->obj_ext_mask;
                size_t sap_o = tjit_bf_layout()->ctx_sap_off;
                uint8_t sap_m = tjit_bf_layout()->ctx_sap_mask;
                int32_t skip_len_upd = tb_new_label(c);
                a64_ldr32(c, A64_X6, A64_X8, (int64_t)offsetof(JSObject, u.array.u1.size));
                a64_cmp_rr(c, 0, A64_X5, A64_X6);
                a64_b_cond_lbl(c, A64_CC_HS, slow_lbl);
                a64_ldrb(c, A64_X6, A64_X8, (int64_t)ext_o);
                a64_mov_ri32(c, A64_X7, ext_m);
                a64_tst_rr(c, 0, A64_X6, A64_X7);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                a64_ldrb(c, A64_X6, A64_TJIT_CTX, (int64_t)sap_o);
                a64_mov_ri32(c, A64_X7, sap_m);
                a64_tst_rr(c, 0, A64_X6, A64_X7);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                a64_ldr64(c, A64_X6, A64_X8, (int64_t)offsetof(JSObject, shape));
                a64_ldr64(c, A64_X7, A64_TJIT_CTX, (int64_t)offsetof(JSContext, array_shape));
                a64_cmp_rr(c, 1, A64_X6, A64_X7);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr64(c, A64_X6, A64_X8, (int64_t)offsetof(JSObject, prop));
                a64_ldr32(c, A64_X7, A64_X6, 8);
                a64_cbnz_lbl(c, 0, A64_X7, slow_lbl);
                a64_ldr32(c, A64_X7, A64_X6, 0);
                a64_cmp_rr(c, 0, A64_X5, A64_X7);
                a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
                a64_add_ri(c, 0, A64_X11, A64_X5, 1);
                a64_b_cond_lbl(c, A64_CC_NE, skip_len_upd);
                a64_str32(c, A64_X11, A64_X6, 0);
                tb_bind_label(c, skip_len_upd);
                a64_str32(c, A64_X11, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
                a64_uxtw(c, A64_X5, A64_X5);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.values));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X5, 4);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_X10, 0);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
                a64_b_lbl(c, cont_lbl);
            }
            tb_bind_label(c, pe_ta_lbl);
            a64_sub_ri(c, 0, A64_X6, A64_X5, JS_CLASS_UINT8C_ARRAY);
            a64_cmp_ri(c, 0, A64_X6, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            a64_ldr32(c, A64_X6, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
            a64_cmp_rr(c, 0, A64_X9, A64_X6);
            a64_b_cond_lbl(c, A64_CC_HS, slow_lbl);
            a64_uxtw(c, A64_X9, A64_X9);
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
                int32_t pe_f64_s = tb_new_label(c), vf32_f = tb_new_label(c),
                        vf32_st = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_FLOAT32_ARRAY);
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
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_FLOAT64_ARRAY);
            a64_b_cond_lbl(c, A64_CC_NE, pe_i32_lbl);
            {
                int32_t vf_f = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_EQ, vf_f);
                a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
                a64_scvtf_dx32(c, A64_D0, A64_X0);
                a64_fmov_xd(c, A64_X0, A64_D0);
                tb_bind_label(c, vf_f);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.double_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
                a64_str64(c, A64_X0, A64_X10, 0);
                a64_b_lbl(c, pe_ta_done);
            }
            tb_bind_label(c, pe_i32_lbl);
            a64_cbnz_lbl(c, 0, A64_X1, slow_lbl);
            {
                int32_t pe_i32_ok = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_INT32_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, pe_i32_ok);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_UINT32_ARRAY);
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
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_UINT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, pe_u8_ok);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_INT8_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, pe_u16_lbl);
                tb_bind_label(c, pe_u8_ok);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                a64_strb(c, A64_X0, A64_X10, 0);
                a64_b_lbl(c, pe_ta_done);
                tb_bind_label(c, pe_u16_lbl);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_UINT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_EQ, pe_u16_ok);
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_INT16_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, pe_u8c_lbl);
                tb_bind_label(c, pe_u16_ok);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                a64_strh(c, A64_X0, A64_X10, 0);
                a64_b_lbl(c, pe_ta_done);
            }
            tb_bind_label(c, pe_u8c_lbl);
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_UINT8C_ARRAY);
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
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_get_length: {
            size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
            uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
            int32_t cont_lbl = tb_new_label(c), str_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_get_length, 0, 0, NULL);
            a64_ldp_jsval(c, A64_X8, A64_X2, A64_TJIT_SP, -16);
            a64_cmn_ri(c, 0, A64_X2, 1);
            a64_b_cond_lbl(c, A64_CC_NE, str_lbl);
            a64_ldr32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            int32_t ge2_fast_vals = tb_new_label(c);
            int ta_len_armed = (jrt && tjit_ta_proto_intact(cu->ctx, jrt));
            int32_t ge2_try_ta = ta_len_armed ? tb_new_label(c) : slow_lbl;
            a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
            a64_b_cond_lbl(c, A64_CC_EQ, ge2_fast_vals);
            a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARGUMENTS);
            a64_b_cond_lbl(c, A64_CC_NE, ge2_try_ta);
            {
                const int32_t gl_ht_p1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;
                a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, shape));
                a64_cbz_lbl(c, 1, A64_X9, slow_lbl);
                a64_ldr32(c, A64_X5, A64_X9, (int64_t)offsetof(JSShape, prop_count));
                a64_cmp_ri(c, 0, A64_X5, 1);
                a64_b_cond_lbl(c, A64_CC_LO, slow_lbl);
                a64_ldr32(c, A64_X5, A64_X9, (int64_t)offsetof(JSShape, prop_hash_mask));
                a64_add_ri(c, 1, A64_X5, A64_X5, gl_ht_p1);
                a64_add_ext64(c, A64_X9, A64_X9, A64_X5, 2);
                a64_ldr32(c, A64_X5, A64_X9, 4);
                a64_mov_ri32(c, A64_X6, JS_ATOM_length);
                a64_cmp_rr(c, 0, A64_X5, A64_X6);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr32(c, A64_X5, A64_X9, 0);
                a64_lsr_ri(c, 0, A64_X5, A64_X5, 26);
                a64_mov_ri32(c, A64_X6, JS_PROP_TMASK);
                a64_tst_rr(c, 0, A64_X5, A64_X6);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            }
            tb_bind_label(c, ge2_fast_vals);
            a64_ldrb(c, A64_X5, A64_X8, (int64_t)fa_o);
            a64_mov_ri32(c, A64_X6, fa_m);
            a64_tst_rr(c, 0, A64_X5, A64_X6);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
            a64_cbnz_lbl(c, 0, A64_X1, slow_lbl); /* prop[0] length must be JS_TAG_INT */
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_mov_rr(c, 0, A64_X0, A64_X0);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
            a64_b_lbl(c, cont_lbl);

            if (ta_len_armed) {
                tb_bind_label(c, ge2_try_ta);
                a64_sub_ri(c, 0, A64_X6, A64_X5, JS_CLASS_UINT8C_ARRAY);
                a64_cmp_ri(c, 0, A64_X6, JS_CLASS_FLOAT64_ARRAY - JS_CLASS_UINT8C_ARRAY);
                a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
                a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, shape));
                a64_cbz_lbl(c, 1, A64_X9, slow_lbl);
                a64_ldr32(c, A64_X6, A64_X9, (int64_t)offsetof(JSShape, prop_count));
                a64_cbnz_lbl(c, 0, A64_X6, slow_lbl);
                a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)&cu->ctx->rt->property_ic_epoch);
                a64_ldr64(c, A64_X10, A64_X10, 0);
                a64_mov_ri64(c, A64_X11, jrt->ta_proto_epoch);
                a64_cmp_rr(c, 1, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr64(c, A64_X10, A64_TJIT_CTX, (int64_t)offsetof(JSContext, class_proto));
                a64_add_ext64(c, A64_X10, A64_X10, A64_X5, 4);
                a64_ldr64(c, A64_X10, A64_X10, 0);
                a64_cbz_lbl(c, 1, A64_X10, slow_lbl);
                a64_ldr64(c, A64_X11, A64_X9, (int64_t)offsetof(JSShape, proto));
                a64_cmp_rr(c, 1, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldr64(c, A64_X10, A64_X8, (int64_t)offsetof(JSObject, u.typed_array));
                a64_cbz_lbl(c, 1, A64_X10, slow_lbl);
                a64_ldrb(c, A64_X11, A64_X10, (int64_t)offsetof(JSTypedArray, track_rab));
                a64_cbnz_lbl(c, 0, A64_X11, slow_lbl);
                a64_ldr64(c, A64_X10, A64_X10, (int64_t)offsetof(JSTypedArray, buffer));
                a64_ldr64(c, A64_X10, A64_X10, (int64_t)offsetof(JSObject, u.array_buffer));
                a64_ldrb(c, A64_X11, A64_X10, (int64_t)offsetof(JSArrayBuffer, detached));
                a64_cbnz_lbl(c, 0, A64_X11, slow_lbl);
                a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSArrayBuffer, max_byte_length));
                a64_cmp_ri(c, 0, A64_X11, 0);
                a64_b_cond_lbl(c, A64_CC_GE, slow_lbl);
                a64_ldr32(c, A64_X0, A64_X8, (int64_t)offsetof(JSObject, u.array.count));
                a64_cmp_ri(c, 0, A64_X0, 0);
                a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
                a64_str32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
                a64_b_lbl(c, cont_lbl);
            }

            tb_bind_label(c, str_lbl);
            a64_add_ri(c, 0, A64_X3, A64_X2, 7); /* JS_TAG_STRING(-7) / JS_TAG_STRING_ROPE(-6) */
            a64_cmp_ri(c, 0, A64_X3, 1);
            a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
            a64_ldr32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X4, 1);
            a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
            a64_sub_ri(c, 0, A64_X4, A64_X4, 1);
            a64_str32(c, A64_X4, A64_X8, A64_QJS_REF_COUNT_OFF);
            a64_ldr32(c, A64_X0, A64_X8, 0);
            a64_ubfm(c, 0, A64_X0, A64_X0, 0, 30);
            a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, -16);
            tb_bind_label(c, cont_lbl);
            break;
        }

        /* ---- Calls, Tail Calls, Constructors & Returns ---- */
        case OP_call0:
        case OP_call1:
        case OP_call2:
        case OP_call3:
        case OP_call:
        case OP_call_method: {
            int is_m = (op == OP_call_method);
            uint32_t argc = (op >= OP_call0 && op <= OP_call3) ? (uint32_t)(op - OP_call0)
                                                               : get_u16(bc + pos + 1);
            TJitCallICSite *cic = NULL;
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
            uint8_t *dcall_stub = tjit_a64_ensure_direct_call_stub(jrt);
            if (dcall_stub) {
#ifndef QJS_DEBUGGER
                if (cic && argc <= 8u && (cu->has_loop_backedge || bc_len <= 4096u)) {
                    int32_t t1_miss = tb_new_label(c), t1_ok = tb_new_label(c);
                    int32_t t1_try_cf = tb_new_label(c), t1_probe = tb_new_label(c);
                    int32_t t1_w1 = tb_new_label(c), t1_w2 = tb_new_label(c),
                            t1_w3 = tb_new_label(c), t1_hit = tb_new_label(c);
                    int32_t t1_hit_cf = tb_new_label(c), t1_fce = tb_new_label(c),
                            t1_go = tb_new_label(c);
                    if (argc == 0u)
                        a64_mov_rr(c, 1, A64_X9, A64_TJIT_SP);
                    else
                        a64_sub_ri(c, 1, A64_X9, A64_TJIT_SP, (int64_t)(argc * 16u));
                    a64_ldp_jsval(c, A64_X10, A64_X13, A64_X9, -16);
                    a64_cmn_ri(c, 0, A64_X13, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, t1_miss);
                    a64_ldrh(c, A64_X7, A64_X10, (int64_t)offsetof(JSObject, class_id));
                    a64_cmp_ri(c, 0, A64_X7, JS_CLASS_BYTECODE_FUNCTION);
                    a64_b_cond_lbl(c, A64_CC_NE, jrt->dcs_cfunc_fast_entry ? t1_try_cf : t1_miss);
                    a64_ldr64(c, A64_X11, A64_X10,
                              (int64_t)offsetof(JSObject, u.func.function_bytecode));
                    if (jrt->dcs_cfunc_fast_entry) {
                        a64_b_lbl(c, t1_probe);
                        tb_bind_label(c, t1_try_cf);
                        a64_cmp_ri(c, 0, A64_X7, JS_CLASS_C_FUNCTION);
                        a64_b_cond_lbl(c, A64_CC_NE, t1_miss);
                        a64_ldr64(c, A64_X11, A64_X10,
                                  (int64_t)offsetof(JSObject, u.cfunc.c_function));
                        a64_cbz_lbl(c, 1, A64_X11, t1_miss);
                        a64_tbnz_lbl(c, A64_X11, 0, t1_miss);
                        a64_mov_ri32(c, A64_X12, 1);
                        a64_orr_rr(c, 1, A64_X11, A64_X11, A64_X12);
                    }
                    tb_bind_label(c, t1_probe);
                    a64_mov_ri64(c, A64_X4, (uint64_t)(uintptr_t)cic);
                    a64_ldrb(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, megamorphic));
                    a64_cbnz_lbl(c, 0, A64_X12, t1_miss);
                    a64_ldrh(c, A64_X12, A64_X4, (int64_t)offsetof(TJitCallICSite, count));
                    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
                    a64_cmp_ri(c, 0, A64_X12, 3);
                    a64_b_cond_lbl(c, A64_CC_HI, t1_miss);
                    a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 0);
                    a64_cmp_rr(c, 1, A64_X13, A64_X11);
                    a64_b_cond_lbl(c, A64_CC_NE, t1_w1);
                    a64_ldr32(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 0);
                    a64_cmp_ri(c, 0, A64_X13, 2);
                    a64_b_cond_lbl(c, A64_CC_LO, t1_miss);
                    a64_cmp_ri(c, 0, A64_X13, 1024);
                    a64_b_cond_lbl(c, A64_CC_HS, t1_hit);
                    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
                    a64_str32(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 0);
                    a64_b_lbl(c, t1_hit);

                    tb_bind_label(c, t1_w1);
                    a64_cbz_lbl(c, 0, A64_X12, t1_miss);
                    a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 8);
                    a64_cmp_rr(c, 1, A64_X13, A64_X11);
                    a64_b_cond_lbl(c, A64_CC_NE, t1_w2);
                    a64_ldr32(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 4);
                    a64_cmp_ri(c, 0, A64_X13, 2);
                    a64_b_cond_lbl(c, A64_CC_LO, t1_miss);
                    a64_cmp_ri(c, 0, A64_X13, 1024);
                    a64_b_cond_lbl(c, A64_CC_HS, t1_hit);
                    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
                    a64_str32(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 4);
                    a64_b_lbl(c, t1_hit);

                    tb_bind_label(c, t1_w2);
                    a64_cmp_ri(c, 0, A64_X12, 2);
                    a64_b_cond_lbl(c, A64_CC_LO, t1_miss);
                    a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 16);
                    a64_cmp_rr(c, 1, A64_X13, A64_X11);
                    a64_b_cond_lbl(c, A64_CC_NE, t1_w3);
                    a64_ldr32(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 8);
                    a64_cmp_ri(c, 0, A64_X13, 2);
                    a64_b_cond_lbl(c, A64_CC_LO, t1_miss);
                    a64_cmp_ri(c, 0, A64_X13, 1024);
                    a64_b_cond_lbl(c, A64_CC_HS, t1_hit);
                    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
                    a64_str32(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 8);
                    a64_b_lbl(c, t1_hit);

                    tb_bind_label(c, t1_w3);
                    a64_cmp_ri(c, 0, A64_X12, 3);
                    a64_b_cond_lbl(c, A64_CC_LO, t1_miss);
                    a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, targets) + 24);
                    a64_cmp_rr(c, 1, A64_X13, A64_X11);
                    a64_b_cond_lbl(c, A64_CC_NE, t1_miss);
                    a64_ldr32(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 12);
                    a64_cmp_ri(c, 0, A64_X13, 2);
                    a64_b_cond_lbl(c, A64_CC_LO, t1_miss);
                    a64_cmp_ri(c, 0, A64_X13, 1024);
                    a64_b_cond_lbl(c, A64_CC_HS, t1_hit);
                    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
                    a64_str32(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, hits) + 12);

                    tb_bind_label(c, t1_hit);
                    a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)&jrt->bc_free_epoch);
                    a64_ldr64(c, A64_X12, A64_X12, 0);
                    a64_ldr64(c, A64_X13, A64_X4, (int64_t)offsetof(TJitCallICSite, epoch));
                    a64_cmp_rr(c, 1, A64_X12, A64_X13);
                    a64_b_cond_lbl(c, A64_CC_NE, t1_miss);
                    if (jrt->dcs_cfunc_fast_entry)
                        a64_tbnz_lbl(c, A64_X11, 0, t1_hit_cf);
                    a64_ldr64(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, realm));
                    a64_cmp_rr(c, 1, A64_X12, A64_TJIT_CTX);
                    a64_b_cond_lbl(c, A64_CC_NE, t1_miss);
                    a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
                    a64_cbz_lbl(c, 1, A64_X8, t1_miss);
                    a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
                    a64_mov_ri32(c, A64_X1, (int32_t)argc);
                    a64_mov_ri32(c, A64_X2, is_m);
                    a64_ldrh(c, A64_X12, A64_X11, (int64_t)offsetof(JSFunctionBytecode, arg_count));
                    a64_cmp_ri(c, 0, A64_X12, (int64_t)argc);
                    a64_b_cond_lbl(c, A64_CC_HI, t1_fce);
                    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, direct_entry));
                    a64_b_lbl(c, t1_go);
                    tb_bind_label(c, t1_fce);
                    a64_ldr64(c, A64_X15, A64_X8, (int64_t)offsetof(TJitCode, fast_call_entry));
                    tb_bind_label(c, t1_go);
                    a64_blr(c, A64_X15);
                    a64_b_lbl(c, t1_ok);

                    if (jrt->dcs_cfunc_fast_entry) {
                        tb_bind_label(c, t1_hit_cf);
                        a64_add_ri(c, 1, A64_X5, A64_TJIT_BC, (int64_t)pos);
                        a64_mov_ri32(c, A64_X1, (int32_t)argc);
                        a64_mov_ri32(c, A64_X2, is_m);
                        a64_mov_ri32(c, A64_X3, (int32_t)pos);
                        a64_call_stub_ptr(c, jrt, jrt->dcs_cfunc_fast_entry);
                        a64_b_lbl(c, t1_ok);
                    }

                    tb_bind_label(c, t1_miss);
                    a64_mov_ri32(c, A64_X1, (int32_t)argc);
                    a64_mov_ri32(c, A64_X2, is_m);
                    a64_mov_ri32(c, A64_X3, (int32_t)pos);
                    a64_mov_ri64(c, A64_X4, (uint64_t)(uintptr_t)cic);
                    a64_call_stub_ptr(c, jrt, dcall_stub);
                    tb_bind_label(c, t1_ok);
                    a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                } else
#endif
                {
                    a64_mov_ri32(c, A64_X1, (int32_t)argc);
                    a64_mov_ri32(c, A64_X2, is_m);
                    a64_mov_ri32(c, A64_X3, (int32_t)pos);
                    a64_mov_ri64(c, A64_X4, (uint64_t)(uintptr_t)cic);
                    a64_call_stub_ptr(c, jrt, dcall_stub);
                    a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                }
            } else {
                a64_mov_ri32(c, A64_X1, (int32_t)argc);
                a64_mov_ri32(c, A64_X2, is_m);
                a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_call, 1);
            }
            break;
        }
        case OP_tail_call:
        case OP_tail_call_method: {
            int is_m = (op == OP_tail_call_method);
            uint32_t argc = get_u16(bc + pos + 1);
            TJitCallICSite *cic = NULL;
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
            uint8_t *dcall_stub = tjit_a64_ensure_direct_call_stub(jrt);
            if (dcall_stub) {
                a64_mov_ri32(c, A64_X1, (int32_t)argc);
                a64_mov_ri32(c, A64_X2, is_m);
                a64_mov_ri32(c, A64_X3, (int32_t)pos);
                a64_mov_ri64(c, A64_X4, (uint64_t)(uintptr_t)cic);
                a64_call_stub_ptr(c, jrt, dcall_stub);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int64_t)offsetof(TJitState, result));
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            } else {
                a64_mov_ri32(c, A64_X1, (int32_t)argc);
                a64_mov_ri32(c, A64_X2, is_m);
                a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_call_tail, 1);
            }
            a64_mov_ri32(c, A64_X9, TJIT_EXIT_RETURN);
            a64_str32(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
            a64_b_lbl(c, cu->exit_return_clean_lbl);
            break;
        }
        case OP_call_constructor: {
            uint32_t argc = get_u16(bc + pos + 1);
            TJitCtorCache *cc = NULL;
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
                a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_call_ctor, 1);
            }
            break;
        }
        case OP_return:
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_str32(c, A64_XZR, A64_TJIT_ST,
                      (int64_t)offsetof(TJitState, exit_kind)); /* TJIT_EXIT_RETURN == 0 */
            a64_b_lbl(c, cu->exit_return_clean_lbl);
            break;
        case OP_return_undef:
            a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
            a64_b_lbl(c, cu->exit_return_clean_lbl);
            break;

        /* ---- Coroutines (Generators / Async Functions / Async Generators) ---- */
        case OP_initial_yield:
        case OP_return_async:
        case OP_yield:
        case OP_yield_star:
        case OP_async_yield_star:
        case OP_await: {
            if (!cu->is_coro) {
                cu->has_bailout = 1;
                a64_emit_bailout(cu, pos);
                break;
            }
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_mov_ri32(c, A64_X9, (int32_t)next_pos);
            a64_add_rr(c, 1, A64_X9, A64_TJIT_BC, A64_X9);
            a64_str64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
            if (op == OP_initial_yield || op == OP_return_async) {
                a64_mov_ri64(c, A64_X1, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, result));
            } else {
                int32_t y_code = (op == OP_yield)   ? FUNC_RET_YIELD
                                 : (op == OP_await) ? FUNC_RET_AWAIT
                                                    : FUNC_RET_YIELD_STAR;
                a64_mov_ri32(c, A64_X0, y_code);
                a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, result));
            }
            a64_mov_ri32(c, A64_X9, TJIT_EXIT_YIELD);
            a64_str32(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
            a64_b_lbl(c, cu->exit_return_lbl);
            break;
        }

        /* ---- Exceptions, Try/Catch/Finally ---- */
        case OP_catch: {
            int32_t catch_tgt = (int32_t)pos + 1 + (int32_t)get_u32(bc + pos + 1);
            a64_adr_lbl(c, A64_X0, cu->pc_labels[catch_tgt]);
            a64_mov_ri64(c, A64_X1,
                         (uint64_t)(int64_t)(int32_t)(TJIT_TAG_CATCH_BASE | (uint32_t)catch_tgt));
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            break;
        }
        case OP_gosub: {
            int32_t tgt = (int32_t)pos + 1 + (int32_t)get_u32(bc + pos + 1);
            a64_adr_lbl(c, A64_X0, cu->pc_labels[next_pos]);
            a64_mov_ri64(c, A64_X1, (uint64_t)(int64_t)(int32_t)(TJIT_TAG_GOSUB_BASE | next_pos));
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
            a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_b_lbl(c, cu->pc_labels[tgt]);
            break;
        }
        case OP_ret: {
            int32_t ok_lbl = tb_new_label(c);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_mov_ri32(c, A64_X2, (int32_t)~0x1ffffu);
            a64_and_rr(c, 0, A64_X2, A64_X1, A64_X2);
            a64_mov_ri32(c, A64_X3, (int32_t)TJIT_TAG_GOSUB_BASE);
            a64_cmp_rr(c, 0, A64_X2, A64_X3);
            a64_b_cond_lbl(c, A64_CC_EQ, ok_lbl);
            a64_emit_bailout(cu, pos);
            tb_bind_label(c, ok_lbl);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            a64_br(c, A64_X0);
            break;
        }
        case OP_nip_catch: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t do_nip_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_nip_catch, 0, 0, NULL);
            a64_ldr32(c, A64_X1, A64_TJIT_SP, -24);
            a64_mov_ri32(c, A64_X2, (int32_t)~0x1ffffu);
            a64_and_rr(c, 0, A64_X2, A64_X1, A64_X2);
            a64_mov_ri32(c, A64_X3, (int32_t)TJIT_TAG_CATCH_BASE);
            a64_cmp_rr(c, 0, A64_X2, A64_X3);
            a64_b_cond_lbl(c, A64_CC_EQ, do_nip_lbl);
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_CATCH_OFFSET);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            tb_bind_label(c, do_nip_lbl);
            a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_throw:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_throw, 1);
            a64_b_lbl(c, cu->exit_exception_lbl);
            break;
        case OP_throw_error:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_throw_error, 1);
            a64_b_lbl(c, cu->exit_exception_lbl);
            break;

        /* ---- Objects, Literals, Closures, Classes, Iterators & ES2022 #Private ---- */
        case OP_object: {
            TJitObjLitSite *matched_site = NULL;
            const TJitObjLitPlan *matched_plan = NULL;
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
                    }
                }
#endif
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_add_cold(cu, A64_COLD_HELPER0_PTR, pos, cont_lbl,
                                 (void *)(uintptr_t)tjit_fast_objlit_alloc, 0, 0, matched_site);
                uint8_t *ol_st = tjit_a64_ensure_objlit_alloc_stub(jrt);
                if (can_fuse_all) {
                    matched_site->fused_all_pure = 1u;
                    uint8_t *ol_nz = (ol_st && jrt) ? jrt->objlit_alloc_nozero_stub : NULL;
                    if (ol_nz) {
                        a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)matched_site);
                        a64_call_stub_ptr(c, jrt, ol_nz);
                        a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                        for (uint32_t fk = 0; fk < matched_plan->count; fk++) {
                            int32_t pdst =
                                (int32_t)(fk * sizeof(JSProperty) + offsetof(JSProperty, u.value));
                            const TJitObjLitFieldSpec *fs = &fspecs[fk];
                            if (fs->kind == 1 || fs->kind == 2) {
                                int breg = (fs->kind == 2) ? A64_TJIT_ARG : A64_TJIT_LOC;
                                a64_ldp_jsval(c, A64_X8, A64_X9, breg, (int32_t)(fs->slot * 16u));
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
                                    a64_mov_ri64(c, A64_X8, (uint64_t)(int64_t)(int32_t)fs->bits);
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
                    next_pos = matched_plan->def_pos[matched_plan->count - 1u] + 5u;
                    break;
                }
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
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_object, 1);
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
                    a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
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
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_define_field, 1);
            break;
        }
        case OP_define_array_el:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_define_array_el, 1);
            break;
        case OP_array_from: {
            uint32_t af_argc = get_u16(bc + pos + 1);
            a64_mov_ri32(c, A64_X1, (int32_t)af_argc);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_array_from, 1);
            break;
        }
        case OP_append:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_append, 1);
            break;
        case OP_apply:
            a64_mov_ri32(c, A64_X1, (int32_t)get_u16(bc + pos + 1));
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_apply, 1);
            break;
        case OP_regexp:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_regexp, 1);
            break;
        case OP_fclosure8:
        case OP_fclosure: {
            uint32_t fidx = (op == OP_fclosure8) ? bc[pos + 1] : get_u32(bc + pos + 1);
            if (!cu->is_coro && cu->b->cpool && fidx < (uint32_t)cu->b->cpool_count) {
                JSValue cval = cu->b->cpool[fidx];
                if (JS_VALUE_GET_TAG(cval) == JS_TAG_FUNCTION_BYTECODE) {
                    JSFunctionBytecode *ccb = (JSFunctionBytecode *)JS_VALUE_GET_PTR(cval);
                    if (tc_can_fast_fclosure_refs(ccb)) {
                        int32_t cont_lbl = tb_new_label(c);
                        int32_t slow_lbl =
                            a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                                         (void *)(uintptr_t)tjit_slow_fclosure, fidx, 0, NULL);
                        TJitClosSite *csite = jrt ? tjit_alloc_clos_site(jrt, cu->b, ccb) : NULL;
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
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_fclosure, 1);
            break;
        }
        case OP_close_loc: {
            uint32_t idx = get_u16(bc + pos + 1);
            int vri = (b->vardefs && idx < (uint32_t)b->var_count)
                          ? b->vardefs[b->arg_count + idx].var_ref_idx
                          : -1;
            if (vri >= 0 && vri < b->var_ref_count && vri < 4096) {
                int32_t skip_lbl = tb_new_label(c);
                a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
                a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                a64_ldr64(c, A64_X0, A64_X0, (int64_t)offsetof(JSStackFrame, var_refs));
                a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                a64_ldr64(c, A64_X0, A64_X0, (int64_t)vri * 8);
                a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                a64_mov_ri32(c, A64_X1, (int32_t)idx);
                a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_close_loc, 1);
                tb_bind_label(c, skip_lbl);
                break;
            }
            a64_mov_ri32(c, A64_X1, (int32_t)idx);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_close_loc, 1);
            break;
        }
        case OP_set_name:
            a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_set_name, 1);
            break;
        case OP_special_object: {
            uint8_t sarg = bc[pos + 1];
            if (sarg == OP_SPECIAL_OBJECT_THIS_FUNC && !cu->is_coro) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, func_obj));
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            }
            if (sarg == OP_SPECIAL_OBJECT_NEW_TARGET && !cu->is_coro) {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, new_target));
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X2);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            }
            if (sarg == OP_SPECIAL_OBJECT_NULL_PROTO) {
                a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_null_proto, 1);
                break;
            }
            a64_mov_ri32(c, A64_X1, sarg);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_special_object, 1);
            break;
        }
        case OP_rest:
            a64_mov_ri32(c, A64_X1, (int32_t)get_u16(bc + pos + 1));
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_rest, 1);
            break;
        case OP_check_ctor: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_check_ctor, 0, 0, NULL);
            a64_ldr32(c, A64_X1, A64_TJIT_ST, (int64_t)(offsetof(TJitState, new_target) + 8));
            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
            a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_init_ctor:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_init_ctor, 1);
            break;
        case OP_check_ctor_return: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t push_true_lbl = tb_new_label(c);
            int32_t slow_lbl =
                a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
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
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_get_super, 1);
            break;
        case OP_get_super_value:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_get_super_value, 1);
            break;
        case OP_check_object: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_check_object, 0, 0, NULL);
            a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
            a64_cmn_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_to_object: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_to_object, 0, 0, NULL);
            a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
            a64_cmn_ri(c, 0, A64_X1, 1);
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_to_propkey: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                            (void *)(uintptr_t)tjit_slow_to_propkey, 0, 0, NULL);
            a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
            a64_cbz_lbl(c, 0, A64_X1, cont_lbl);
            a64_cmn_ri(c, 0, A64_X1, 7); /* JS_TAG_STRING == -7 */
            a64_b_cond_lbl(c, A64_CC_EQ, cont_lbl);
            a64_cmn_ri(c, 0, A64_X1, 8); /* JS_TAG_SYMBOL == -8 */
            a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_to_propkey2: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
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
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_copy_data_props, 1);
            break;
        case OP_define_method:
            a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
            a64_mov_ri32(c, A64_X2, bc[pos + 5]);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_define_method, 1);
            break;
        case OP_define_method_computed:
            a64_mov_ri32(c, A64_X1, 0);
            a64_mov_ri32(c, A64_X2, (int32_t)(bc[pos + 1] | 0x100u));
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_define_method, 1);
            break;
        case OP_define_class:
        case OP_define_class_computed:
            a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
            a64_mov_ri32(c, A64_X2,
                         (int32_t)(bc[pos + 5] | (op == OP_define_class_computed ? 0x100u : 0u)));
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_define_class, 1);
            break;
        case OP_delete:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_delete, 1);
            break;

        /* ---- Sync & Async Iterators ---- */
        case OP_for_in_start:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_for_in_start, 1);
            break;
        case OP_for_in_next: {
            uint8_t *fi_st = jrt ? tjit_a64_ensure_for_in_next_stub(jrt) : NULL;
            if (fi_st) {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
                                 (void *)(uintptr_t)tjit_slow_for_in_next, 0, 0, NULL);
                a64_call_stub_ptr(c, jrt, fi_st);
                a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_for_in_next, 1);
            break;
        }
        case OP_for_of_start:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_for_of_start, 1);
            break;
        case OP_for_of_next: {
            uint32_t depth = bc[pos + 1];
            int32_t off_b = (-3 - (int32_t)depth) * 16;
            int32_t cont_lbl = tb_new_label(c);
            int32_t check_done_lbl = tb_new_label(c);
            int32_t already_done_lbl = tb_new_label(c);
            int32_t try_gen_lbl = tb_new_label(c);
            int32_t slow_lbl =
                a64_add_cold(cu, A64_COLD_HELPER0_U32, pos, cont_lbl,
                             (void *)(uintptr_t)tjit_slow_for_of_next, depth, 0, NULL);
            int32_t fused_body_lbl = -1;
            if (next_pos < bc_len && !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                cu->pc_labels[next_pos] < 0 &&
                (bc[next_pos] == OP_if_false8 || bc[next_pos] == OP_if_false)) {
                int32_t btgt = tc_branch_target(bc, next_pos, bc[next_pos]);
                if (btgt >= 0 && (uint32_t)btgt < bc_len && cu->pc_labels[btgt] >= 0)
                    fused_body_lbl = cu->pc_labels[btgt];
            }

            /* 1) Dense Fast-Array Iterator inline step */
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

            /* 2) Zero-C-Frame Sync Generator Resume Stub */
            tb_bind_label(c, try_gen_lbl);
            {
                int32_t gen_done_true = tb_new_label(c), stub_gen_exc = tb_new_label(c);
                a64_ldp_jsval(c, A64_X0, A64_X10, A64_TJIT_SP, off_b);
                a64_cmn_ri(c, 0, A64_X10, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                int32_t try_ms_t1_lbl = tb_new_label(c), ms_done_t1_lbl = tb_new_label(c);
                a64_ldrh(c, A64_X11, A64_X0, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X11, JS_CLASS_GENERATOR);
                a64_b_cond_lbl(c, A64_CC_NE, try_ms_t1_lbl);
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

                    tb_bind_label(c, stub_gen_exc);
                    a64_add_ri(c, 1, A64_X9, A64_TJIT_BC, (int64_t)pos);
                    a64_str64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
                    a64_b_lbl(c, cu->exit_exception_lbl);
                } else {
                    a64_b_lbl(c, slow_lbl);
                }
                tb_bind_label(c, try_ms_t1_lbl);
                a64_sub_ri(c, 0, A64_X11, A64_X11, JS_CLASS_MAP_ITERATOR);
                a64_cmp_ri(c, 0, A64_X11, 1);
                a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                a64_add_ri(c, 1, A64_X1, A64_TJIT_SP, off_b);
                a64_mov_rr(c, 1, A64_X2, A64_TJIT_SP);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_for_of_next_map_set_direct);
                a64_cmp_ri(c, 0, A64_X0, 0);
                a64_b_cond_lbl(c, A64_CC_LT, stub_gen_exc);
                a64_b_cond_lbl(c, A64_CC_NE, ms_done_t1_lbl);
                if (fused_body_lbl >= 0) {
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_b_lbl(c, fused_body_lbl);
                } else {
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                    a64_b_lbl(c, cont_lbl);
                }
                tb_bind_label(c, ms_done_t1_lbl);
                a64_cmp_ri(c, 0, A64_X0, 2);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                a64_b_lbl(c, cont_lbl);
            }
            tb_bind_label(c, cont_lbl);
            break;
        }
        case OP_for_await_of_start:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_for_await_of_start, 1);
            break;
        case OP_iterator_next:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_iterator_next, 1);
            break;
        case OP_iterator_get_value_done:
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_iterator_get_value_done,
                                   1);
            break;
        case OP_iterator_call:
            a64_mov_ri32(c, A64_X1, bc[pos + 1]);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_iterator_call, 1);
            break;
        case OP_iterator_close: {
            int32_t cont_lbl = tb_new_label(c);
            int32_t drop_done_lbl = tb_new_label(c);
            int32_t chk_fast_lbl = tb_new_label(c);
            int32_t slow_lbl =
                a64_add_cold(cu, A64_COLD_HELPER0, pos, cont_lbl,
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

        /* ---- ES2022 Private Fields / Brand Checks (with Zero-Box Fusion) ---- */
        case OP_private_symbol: {
            uint32_t patom = get_u32(bc + pos + 1);
            a64_mov_ri32(c, A64_X1, op);
            a64_mov_ri32(c, A64_X2, (int32_t)patom);
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_private_op, 1);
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
            a64_emit_helper_invoke(cu, pos, (void *)(uintptr_t)tjit_slow_private_op, 1);
            break;

        /* ---- Rare Script/Eval/Using Opcodes: Exact Mid-PC Bailout ---- */
        default:
            cu->has_bailout = 1;
            a64_emit_bailout(cu, pos);
            break;
        }

        pos = next_pos;
    }

    if ((cu->is_coro || cu->elide.elide_rest_loc >= 0 || cu->elide.elide_args_loc >= 0) &&
        cu->has_bailout)
        return 0;
    return !c->oom;
}

static int a64_prove_no_ref_locals(const JSFunctionBytecode *b, uint64_t aliased_loc_mask,
                                   int has_high_loc_alias);

static int a64_emit_pass2_and_publish(A64CompileCtx *cu)
{
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->code;

    const int pre_nr =
        (!cu->is_coro && !cu->has_bailout && cu->elide.elide_args_loc < 0 &&
         cu->elide.elide_rest_loc < 0)
            ? a64_prove_no_ref_locals(b, cu->aliased_loc_mask, cu->has_high_loc_alias)
            : 0;
    if (!cu->is_coro && !cu->has_bailout && !cu->has_special_obj && cu->elide.elide_rest_loc < 0 &&
        (!cu->has_fclosure || (!cu->has_define_class && b->var_ref_count <= 8)) &&
        b->stack_size <= 32 && b->var_count <= 64 && b->arg_count <= 8) {
        int need_vr = (cu->has_fclosure && b->var_ref_count > 0) ? 1 : 0;
        int want_inl =
            (cu->tier >= 2) ||
            (bc_len <= 144u && b->var_count <= 6 &&
             (cu->has_loop_backedge || (cu->jc->call_ic_cnt <= 2u && jrt->compiled_funcs < 64u)));
        if (want_inl) {
            cu->has_folded_entry = a64_emit_folded_direct_frame_common(
                c, jrt, b, 1, 0, cu->uses_this, cu->has_fclosure, cu->elide.elide_args_is_mapped,
                pre_nr, cu->has_arg_mut, cu->body_start_lbl, &cu->folded_entry_lbl,
                &cu->folded_epilogue_lbl, &cu->folded_cst_off);
        } else {
            int bkt = tjit_pick_folded_bucket(b->stack_size, b->arg_count, b->var_count, need_vr);
            if (bkt >= 0 && tjit_a64_ensure_folded_prologues(jrt) &&
                jrt->folded_shared_epilogue_stub) {
                int32_t b_stk = 0, b_pad = 0, b_var = 0, b_cst = 0, b_sz = 0;
                tjit_folded_bucket_layout(bkt, 64, 208, &b_stk, &b_pad, &b_var, &b_cst, &b_sz);
                cu->has_folded_entry = 1;
                cu->folded_bkt = (uint8_t)(bkt + 1);
                cu->folded_cst_off = b_cst;
                cu->folded_sz = b_sz;
                cu->folded_entry_lbl = -1;
                cu->folded_epilogue_lbl = -1;
            }
        }
    }

    /* 1. Out-of-line Cold Slow Stubs */
    for (uint32_t i = 0; i < cu->stub_cnt; i++) {
        const A64ColdStub *s = &cu->stubs[i];
        tb_bind_label(c, s->stub_lbl);
        switch (s->kind) {
        case A64_COLD_FREE_VAL: {
            if (s->tag_reg == A64_X1 && s->u_reg != A64_X1) {
                a64_mov_rr(c, 0, A64_X2, A64_X1);
                a64_mov_rr(c, 1, A64_X1, s->u_reg);
            } else {
                a64_mov_rr(c, 1, A64_X1, s->u_reg);
                a64_mov_rr(c, 0, A64_X2, s->tag_reg);
            }
            uint8_t *fv_st = jrt ? tjit_a64_ensure_free_val_stub(jrt) : NULL;
            if (fv_st) {
                a64_call_stub_ptr(c, jrt, fv_st);
            } else {
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_val_ctx);
            }
            a64_b_lbl(c, s->resume_lbl);
            break;
        }
        case A64_COLD_HELPER0:
            if (s->fn_ptr == (void *)(uintptr_t)tjit_slow_get_array_el) {
                uint8_t *fstub = tjit_a64_ensure_str_key_get_stub(jrt);
                if (fstub) {
                    a64_call_stub_ptr(c, jrt, fstub);
                    a64_cbz_lbl(c, 0, A64_X0, s->resume_lbl);
                }
            } else if (s->fn_ptr == (void *)(uintptr_t)tjit_slow_get_array_el2) {
                uint8_t *fstub = tjit_a64_ensure_get_el2_stub(jrt);
                if (fstub) {
                    a64_call_stub_ptr(c, jrt, fstub);
                    a64_cbz_lbl(c, 0, A64_X0, s->resume_lbl);
                }
            } else if (s->fn_ptr == (void *)(uintptr_t)tjit_slow_put_array_el) {
                uint8_t *fstub = tjit_a64_ensure_put_el_tail_stub(jrt);
                if (fstub) {
                    a64_call_stub_ptr(c, jrt, fstub);
                    a64_cbz_lbl(c, 0, A64_X0, s->resume_lbl);
                }
            }
            a64_emit_helper_invoke(cu, s->pc_off, s->fn_ptr, 1);
            a64_b_lbl(c, s->resume_lbl);
            break;
        case A64_COLD_HELPER0_U32:
            a64_mov_ri32(c, A64_X1, (int32_t)s->arg1);
            a64_emit_helper_invoke(cu, s->pc_off, s->fn_ptr, 1);
            a64_b_lbl(c, s->resume_lbl);
            break;
        case A64_COLD_HELPER0_PTR:
            a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)s->ptr_arg);
            a64_emit_helper_invoke(cu, s->pc_off, s->fn_ptr, 1);
            a64_b_lbl(c, s->resume_lbl);
            break;
        case A64_COLD_HELPER2_U32:
            a64_mov_ri32(c, A64_X1, (int32_t)s->arg1);
            a64_mov_ri32(c, A64_X2, (int32_t)s->arg2);
            a64_emit_helper_invoke(cu, s->pc_off, s->fn_ptr, 1);
            a64_b_lbl(c, s->resume_lbl);
            break;
        case A64_COLD_HELPER2_U32_PTR:
            a64_mov_ri32(c, A64_X1, (int32_t)s->arg1);
            a64_mov_ri64(c, A64_X2, (uint64_t)(uintptr_t)s->ptr_arg);
            a64_emit_helper_invoke(cu, s->pc_off, s->fn_ptr, 1);
            a64_b_lbl(c, s->resume_lbl);
            break;
        case A64_COLD_HELPER3_VAR:
            a64_mov_ri32(c, A64_X1, (int32_t)s->arg1);
            a64_mov_ri32(c, A64_X2, (int32_t)s->arg2);
            a64_mov_ri64(c, A64_X3, (uint64_t)(uintptr_t)s->ptr_arg);
            a64_emit_helper_invoke(cu, s->pc_off, s->fn_ptr, 1);
            a64_b_lbl(c, s->resume_lbl);
            break;
        case A64_COLD_INTERRUPT:
            a64_emit_helper_invoke(cu, s->pc_off, s->fn_ptr, 0);
            a64_cbz_lbl(c, 0, A64_X0, s->resume_lbl);
            a64_cmp_ri(c, 0, A64_X0, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, cu->exit_return_lbl);
            a64_b_lbl(c, cu->exit_exception_lbl);
            break;
        case A64_COLD_TO_BOOL_BR:
            a64_emit_helper_invoke(cu, s->pc_off, s->fn_ptr, 0);
            if (s->is_false_br)
                a64_cbz_lbl(c, 0, A64_X0, s->branch_lbl);
            else
                a64_cbnz_lbl(c, 0, A64_X0, s->branch_lbl);
            a64_b_lbl(c, s->resume_lbl);
            break;
        case A64_COLD_POLY_GET:
            a64_mov_ri32(c, A64_X3, (int32_t)s->arg1);
            a64_mov_ri32(c, A64_X4, (int32_t)s->arg2);
            a64_call_stub_ptr(c, jrt, (uint8_t *)(uintptr_t)s->fn_ptr);
            a64_cbz_lbl(c, 0, A64_X0, s->resume_lbl);
            a64_b_lbl(c, s->branch_lbl);
            break;
        case A64_COLD_POLY_PUT:
            a64_mov_ri32(c, A64_X3, (int32_t)s->arg1);
            a64_call_stub_ptr(c, jrt, (uint8_t *)(uintptr_t)s->fn_ptr);
            a64_cbz_lbl(c, 0, A64_X0, s->resume_lbl);
            a64_b_lbl(c, s->branch_lbl);
            break;
        }
    }

    /* 2. Exception Unwind Epilogue (handles intra-function OP_catch via ADR+BR!) */
    tb_bind_label(c, cu->exit_exception_lbl);
    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    if (cu->has_catch_op) {
        int32_t uncaught_lbl = tb_new_label(c);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
        a64_call_abs(c, (uint64_t)(uintptr_t)tjit_unwind_to_catch);
        a64_cbz_lbl(c, 1, A64_X0, uncaught_lbl);
        a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_br(c, A64_X0);
        tb_bind_label(c, uncaught_lbl);
    }
    a64_mov_ri32(c, A64_X9, TJIT_EXIT_EXCEPTION);
    a64_str32(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_b_lbl(c, cu->exit_return_lbl);

    /* 3. Clean Return Drain Epilogue (drains residual [stack_buf .. sp) values if any) */
    tb_bind_label(c, cu->exit_return_clean_lbl);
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
        int32_t not_fold = tb_new_label(c);
        a64_add_ri(c, 1, A64_X12, A64_SP, cu->folded_cst_off);
        a64_cmp_rr(c, 1, A64_TJIT_ST, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, not_fold);
        a64_mov_sp(c, A64_X12, A64_SP);
        a64_mvn_rr(c, 1, A64_X12, A64_X12);
        a64_ldr64(c, A64_X13, A64_TJIT_ST, 200);
        a64_cmp_rr(c, 1, A64_X13, A64_X12);
        if (cu->folded_epilogue_lbl >= 0) {
            a64_b_cond_lbl(c, A64_CC_EQ, cu->folded_epilogue_lbl);
        } else {
            a64_b_cond_lbl(c, A64_CC_NE, not_fold);
            a64_ldr64(c, A64_X26, A64_SP, 48);
            a64_mov_ri32(c, A64_X6, cu->folded_sz);
            if (tjit_ptr_in_arena_res(jrt, jrt->folded_shared_epilogue_stub)) {
                a64_b_ext(c, (uint64_t)(uintptr_t)jrt->folded_shared_epilogue_stub);
            } else {
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)jrt->folded_shared_epilogue_stub);
                a64_br(c, A64_IP0);
            }
        }
        tb_bind_label(c, not_fold);
    }
    a64_emit_tjit_tier1_epilogue(c, cu->frame_bytes);

    /* 4. Secondary Loop-Backedge / Speculative-Deopt OSR Entry Trampoline */
    int32_t osr_tramp_lbl = -1;
    if (!cu->is_coro && (cu->has_loop_backedge || cu->force_no_spec) &&
        cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0) {
        osr_tramp_lbl = tb_new_label(c);
        tb_bind_label(c, osr_tramp_lbl);
        a64_emit_tjit_tier1_prologue(c, 0);
        a64_emit_load_pinned_state(c);
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_br(c, A64_X9);
    }

    if (!tb_link(c) || c->oom)
        return 0;

    uint16_t uninit_pic_cnt = 0;
#ifdef QJS_PROPERTY_IC
    if (cu->tier == 1 && !cu->is_coro && bc_len <= 65536u && cu->ctx->rt->property_ic_mode == 1 &&
        b->property_ic != JS_IC_DISABLED) {
        if (js_property_ic_is_ptr(b->property_ic)) {
            const JSPropertyIC *pic_end = b->property_ic;
            for (uint32_t mi = 0; mi < pic_end->site_count; mi++) {
                const JSPropertyICSite *ms = &pic_end->sites[mi];
                if (!ms->megamorphic && ms->count == 0 && uninit_pic_cnt < 0xffffu)
                    uninit_pic_cnt++;
            }
        } else {
            uninit_pic_cnt = 1;
        }
    }
#endif
    uint32_t init_t2_cd = 0u;
    if (cu->tier == 1 && !cu->is_coro && !cu->has_bailout && !cu->has_catch &&
        !cu->has_special_obj && bc_len <= 16384u && !tjit_tier2_env_disabled()) {
        if (cu->has_loop_backedge) {
            init_t2_cd = (jrt->threshold <= 1u) ? 2u : 4u;
        } else if (bc_len <= 4096u) {
            uint32_t sc_n =
                cu->has_js_call
                    ? tjit_prescan_self_call_sites(b, cu->bc, bc_len, cu->boundaries, cu->pc_labels,
                                                   NULL, NULL, 0, NULL, NULL, NULL, NULL, NULL)
                    : 0u;
            if (sc_n > 0u) {
                init_t2_cd = (jrt->threshold <= 1u) ? 4u : 8u;
            } else if (bc_len <= 640u) {
                init_t2_cd =
                    (jrt->threshold <= 1u)
                        ? 4u
                        : ((!jrt->threshold_custom && jrt->compiled_funcs >= 120u) ? 96u : 24u);
            }
        }
    }

    uint8_t *rx = tjit_arena_publish_buf_ex(jrt, c, init_t2_cd > 0);
    if (!rx)
        return 0;

    TJitCode *jc = cu->jc;
    jc->entry = rx;
    jc->tier = (uint8_t)(cu->force_no_spec ? 2 : cu->tier);
    jc->tier2_countdown = init_t2_cd;
    jc->uninit_pic_cnt = uninit_pic_cnt;
    jc->code_size = c->len;
    jc->bytecode_len = bc_len;
    jc->flags =
        (cu->has_loop_backedge ? TJIT_FLAG_HAS_LOOP : 0u) |
        (cu->has_fclosure ? TJIT_FLAG_HAS_FCLOSURE : 0u) |
        ((!cu->has_arg_mut && !(cu->elide.elide_rest_loc >= 0 && cu->elide.elide_rest_kind == 1))
             ? TJIT_FLAG_NO_PUT_ARG
             : 0u) |
        (cu->uses_this ? TJIT_FLAG_USES_THIS : 0u) | (cu->force_no_spec ? TJIT_FLAG_NO_SPEC : 0u);
    jc->owner_bc = (void *)b;
    jc->folded_entry_off =
        (cu->has_folded_entry && cu->folded_entry_lbl >= 0 && c->labels[cu->folded_entry_lbl] > 0)
            ? (uint32_t)c->labels[cu->folded_entry_lbl]
            : 0u;
    jc->body_entry_off = (cu->body_start_lbl >= 0 && c->labels[cu->body_start_lbl] > 0 &&
                          c->labels[cu->body_start_lbl] <= 65535)
                             ? (uint16_t)c->labels[cu->body_start_lbl]
                             : 0u;
    jc->folded_bkt = (jc->body_entry_off > 0u) ? cu->folded_bkt : 0u;
    jc->last_resume_pc_off = UINT32_MAX;
    jc->osr_entry_off = (osr_tramp_lbl >= 0 && c->labels[osr_tramp_lbl] >= 0)
                            ? (uint32_t)c->labels[osr_tramp_lbl]
                            : 0u;
    jc->dcs_lane_idx = 5;
    jc->pcs_lane_idx = 3;

    if (cu->is_coro && cu->resume_cnt > 0 && cu->resume_cnt <= 65535u) {
        TJitResumeEntry *rtab = (TJitResumeEntry *)malloc(cu->resume_cnt * sizeof(TJitResumeEntry));
        if (!rtab)
            return 0;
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
        jc->resume_cnt = (uint16_t)ucnt;
        jc->resume_tab = rtab;
    } else if (!cu->is_coro && jc->osr_entry_off > 0) {
        uint32_t osr_cnt = 0;
        for (uint32_t h = 0; h < bc_len; h++) {
            int want_e = cu->force_no_spec ? (cu->pc_labels[h] >= 0)
                                           : ((cu->backedge_tgts[h >> 3] & (1u << (h & 7u))) != 0);
            if (want_e && cu->pc_labels[h] >= 0 && c->labels[cu->pc_labels[h]] >= 0)
                osr_cnt++;
        }
        if (osr_cnt > 0 && osr_cnt <= 65535u) {
            TJitResumeEntry *rtab = (TJitResumeEntry *)malloc(osr_cnt * sizeof(TJitResumeEntry));
            if (rtab) {
                uint32_t wi = 0;
                for (uint32_t h = 0; h < bc_len; h++) {
                    int want_e = cu->force_no_spec
                                     ? (cu->pc_labels[h] >= 0)
                                     : ((cu->backedge_tgts[h >> 3] & (1u << (h & 7u))) != 0);
                    if (want_e && cu->pc_labels[h] >= 0 && c->labels[cu->pc_labels[h]] >= 0) {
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

    if (cu->obj_sites && cu->obj_plan_cnt <= 65535u) {
        jc->obj_sites = cu->obj_sites;
        jc->obj_site_cnt = (uint16_t)cu->obj_plan_cnt;
        cu->obj_sites = NULL;
    } else if (cu->obj_sites) {
        free(cu->obj_sites);
        cu->obj_sites = NULL;
    }

    if (cu->is_coro || jc->obj_sites != NULL) {
        jc->next_code = jrt->code_list;
        if (jrt->code_list)
            jrt->code_list->prev_code = jc;
        jrt->code_list = jc;
    }
    if (cu->is_coro) {
        if (!cu->has_catch) {
            int has_complex_close = 0;
            for (uint32_t cp0 = 0; cp0 < bc_len;) {
                int cop = cu->bc[cp0];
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
                jc->flags |= TJIT_FLAG_CORO_SIMPLE_CLOSE;
        }
    }

    if (cu->elide.elide_args_loc >= 0) {
        jc->flags |= TJIT_FLAG_ELIDED_ARGS;
        cu->jrt->has_elided_args_code = 1;
    }
    if (!cu->is_coro && !cu->has_bailout && b->var_count <= 256 && b->stack_size <= 128 &&
        b->arg_count <= 16 && b->var_ref_count <= 32) {
        const int no_ref_locs = pre_nr;
        jc->flags |= TJIT_FLAG_FAST_CALL;
        if (no_ref_locs)
            jc->flags |= TJIT_FLAG_NO_REF_LOCALS;
        if (cu->has_special_obj) {
            jc->flags |= TJIT_FLAG_NEEDS_FULL_STATE;
        } else {
            if (cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0 && !cu->has_js_call &&
                !cu->has_fclosure && !b->need_home_object && !cu->has_catch && b->var_count <= 8 &&
                b->arg_count <= 8 && b->stack_size <= 20)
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
    }

    (void)tjit_a64_ensure_direct_call_stub(jrt);
    (void)tjit_a64_ensure_light_call_stub(jrt);
    tjit_sync_code_call_entries(jrt, jc);
    if (jrt->perf_map_fp) {
        char fn_buf[128], file_buf[128];
        fn_buf[0] = '\0';
        file_buf[0] = '\0';
        if (cu->b->func_name != JS_ATOM_NULL)
            (void)JS_AtomGetStrRT(cu->rt, fn_buf, (int)sizeof(fn_buf), cu->b->func_name);
        if (cu->b->filename != JS_ATOM_NULL)
            (void)JS_AtomGetStrRT(cu->rt, file_buf, (int)sizeof(file_buf), cu->b->filename);
        fprintf((FILE *)jrt->perf_map_fp, "%lx %x tjit_T%d:%s@%s:%d:%d:bc%d\n",
                (unsigned long)(uintptr_t)rx, c->len, (int)jc->tier,
                fn_buf[0] ? fn_buf : "<anonymous>", file_buf[0] ? file_buf : "<eval>",
                cu->b->line_num, cu->b->col_num, cu->b->byte_code_len);
        fflush((FILE *)jrt->perf_map_fp);
    }
    jrt->compiled_funcs++;
    return 1;
}

#include "tjit_aarch64_tier2.inc"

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
