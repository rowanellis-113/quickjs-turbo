/*
 * QuickJS-Turbo Shared Static Bytecode Analysis Layer (4-Backend Unified)
 *
 * Pure architecture-independent C bytecode metadata & static analysis shared by:
 *   - Native Tier-1 / Tier-2 JIT backends
 *   - WebAssembly Layer-1 / Layer-2 WJIT backend
 */
#ifndef QJS_TJIT_BC_ANALYSIS_INC
#define QJS_TJIT_BC_ANALYSIS_INC

static JSValue js_object_get___proto__(JSContext *ctx, JSValueConst this_val);

static inline int tjit_object_proto_has_no_user_accessors(JSContext *ctx)
{
    if (unlikely(!ctx || !JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT])))
        return 0;
    JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
    if (unlikely(op->is_exotic || !op->shape || op->shape->proto != NULL))
        return 0;
    JSShape *sh = op->shape;
    JSShapeProperty *prs = get_shape_prop(sh);
    for (int i = 0; i < sh->prop_count; i++) {
        if (prs[i].atom == JS_ATOM_NULL)
            continue;
        uint8_t tm = prs[i].flags & JS_PROP_TMASK;
        if (tm == JS_PROP_NORMAL || tm == JS_PROP_AUTOINIT)
            continue;
        if (prs[i].atom == JS_ATOM___proto__ && tm == JS_PROP_GETSET) {
            JSObject *g = op->prop[i].u.getset.getter;
            if (!g || (g->class_id == JS_CLASS_C_FUNCTION && g->u.cfunc.cproto == JS_CFUNC_getter &&
                       g->u.cfunc.c_function.getter == js_object_get___proto__))
                continue;
        }
        return 0;
    }
    return 1;
}

static const uint8_t tjit_op_size[256] = {
#define DEF(id, size, n_pop, n_push, f) size,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

static const uint8_t tc_op_npop[256] = {
#define DEF(id, size, n_pop, n_push, f) n_pop,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

static const uint8_t tc_op_npush[256] = {
#define DEF(id, size, n_pop, n_push, f) n_push,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

static inline int tc_opcode_size(int op)
{
    return (op >= 0 && op < OP_COUNT) ? tjit_op_size[op] : 0;
}

static inline int32_t tc_branch_target(const uint8_t *bc, uint32_t pos, int op)
{
    switch (op) {
    case OP_goto8:
    case OP_if_false8:
    case OP_if_true8:
        return (int32_t)pos + 1 + (int8_t)bc[pos + 1];
    case OP_goto16:
        return (int32_t)pos + 1 + (int16_t)get_u16(bc + pos + 1);
    case OP_goto:
    case OP_if_false:
    case OP_if_true:
    case OP_catch:
    case OP_gosub:
        return (int32_t)pos + 1 + (int32_t)get_u32(bc + pos + 1);
    default:
        return -1;
    }
}

static inline int tjit_bc_has_backedge(const uint8_t *lbc, uint32_t llen)
{
    if (!lbc || llen == 0)
        return 0;
    for (uint32_t p0 = 0; p0 < llen;) {
        int lop = lbc[p0];
        int lsz = tc_opcode_size(lop);
        if (lsz <= 0 || p0 + (uint32_t)lsz > llen)
            break;
        int32_t ltgt = tc_branch_target(lbc, p0, lop);
        if (ltgt >= 0 && (uint32_t)ltgt < p0)
            return 1;
        p0 += (uint32_t)lsz;
    }
    return 0;
}

static inline int tjit_bc_is_boundary(const uint8_t *boundaries, uint32_t pos)
{
    return (boundaries[pos >> 3] & (1u << (pos & 7u))) != 0;
}

static __maybe_unused int tjit_child_bc_mutates_vref_mask(const JSFunctionBytecode *ccb,
                                                          uint64_t vref_mask, int depth)
{
    if (!ccb || !vref_mask)
        return 0;
    if (depth > 4 || !ccb->byte_code_buf || ccb->byte_code_len <= 0)
        return 1;
    const uint8_t *bc = ccb->byte_code_buf;
    uint32_t bc_len = (uint32_t)ccb->byte_code_len;
    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            return 1;
        if (op == OP_eval || op == OP_apply_eval ||
            (op >= OP_with_get_var && op <= OP_with_get_ref_undef))
            return 1;
        if (op >= OP_put_var_ref0 && op <= OP_put_var_ref3) {
            uint32_t vi = (uint32_t)(op - OP_put_var_ref0);
            if ((vref_mask >> vi) & 1ULL)
                return 1;
        } else if (op >= OP_set_var_ref0 && op <= OP_set_var_ref3) {
            uint32_t vi = (uint32_t)(op - OP_set_var_ref0);
            if ((vref_mask >> vi) & 1ULL)
                return 1;
        } else if (op == OP_put_var_ref || op == OP_set_var_ref || op == OP_put_var_ref_check ||
                   op == OP_put_var_ref_check_init) {
            uint32_t vi = get_u16(bc + p + 1);
            if (vi >= 64u || ((vref_mask >> vi) & 1ULL))
                return 1;
        } else if (op == OP_make_var_ref_ref) {
            uint32_t vi = get_u16(bc + p + 5);
            if (vi >= 64u || ((vref_mask >> vi) & 1ULL))
                return 1;
        }
        p += (uint32_t)sz;
    }
    if (ccb->cpool) {
        for (int ci = 0; ci < ccb->cpool_count; ci++) {
            JSValue cv = ccb->cpool[ci];
            if (JS_VALUE_GET_TAG(cv) != JS_TAG_FUNCTION_BYTECODE)
                continue;
            const JSFunctionBytecode *gccb = (const JSFunctionBytecode *)JS_VALUE_GET_PTR(cv);
            if (!gccb || gccb->closure_var_count <= 0 || !gccb->closure_var)
                continue;
            uint64_t gmask = 0;
            for (int gk = 0; gk < gccb->closure_var_count; gk++) {
                if (gccb->closure_var[gk].closure_type == JS_CLOSURE_REF) {
                    uint32_t pvi = gccb->closure_var[gk].var_idx;
                    if (pvi >= 64u || ((vref_mask >> pvi) & 1ULL)) {
                        if (gk >= 64)
                            return 1;
                        gmask |= (1ULL << gk);
                    }
                }
            }
            if (gmask && tjit_child_bc_mutates_vref_mask(gccb, gmask, depth + 1))
                return 1;
        }
    }
    return 0;
}

static __maybe_unused int tjit_callee_child_mutates_captured_arg(const JSFunctionBytecode *b)
{
    if (!b || b->var_ref_count <= 0 || b->arg_count <= 0 || !b->cpool)
        return 0;
    for (int ci = 0; ci < b->cpool_count; ci++) {
        JSValue cv = b->cpool[ci];
        if (JS_VALUE_GET_TAG(cv) != JS_TAG_FUNCTION_BYTECODE)
            continue;
        const JSFunctionBytecode *ccb = (const JSFunctionBytecode *)JS_VALUE_GET_PTR(cv);
        if (!ccb || ccb->closure_var_count <= 0 || !ccb->closure_var)
            continue;
        uint64_t amask = 0;
        for (int k = 0; k < ccb->closure_var_count; k++) {
            if (ccb->closure_var[k].closure_type == JS_CLOSURE_ARG) {
                if (k >= 64)
                    return 1;
                amask |= (1ULL << k);
            }
        }
        if (amask && tjit_child_bc_mutates_vref_mask(ccb, amask, 1))
            return 1;
    }
    return 0;
}

/* Unified rest-spread and non-escaping `arguments` scalar-replacement analysis plan. */
typedef struct TJitElidePlan {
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
} TJitElidePlan;

static __maybe_unused void tjit_bc_detect_elide_rest_and_args(
    JSContext *ctx, const JSFunctionBytecode *b, const uint8_t *bc, uint32_t bc_len,
    const uint8_t *boundaries, int is_coro, int force_no_spec, int has_loop_backedge,
    int has_fclosure, int has_catch, int has_op_rest, uint32_t args_special_cnt, int raw_arg_mut,
    int *p_has_mapped_args, int *p_has_arg_mut, TJitElidePlan *out)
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
    while (rstart < bc_len && !tjit_bc_is_boundary(boundaries, rstart)) {
        uint8_t pr_op = bc[rstart];
        if (pr_op == OP_set_loc_uninitialized && rstart + 3u <= bc_len) {
            uint32_t u_idx = get_u16(bc + rstart + 1u);
            if (u_idx < 30u)
                prolog_loc_mask |= (1 << u_idx);
            else
                prolog_loc_mask = -1;
            rstart += 3u;
        } else if (pr_op == OP_push_this && rstart + 2u <= bc_len &&
                   !tjit_bc_is_boundary(boundaries, rstart + 1u)) {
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
    if (rstart + 10u <= bc_len && bc[rstart] == OP_rest &&
        !tjit_bc_is_boundary(boundaries, rstart) && !tjit_bc_is_boundary(boundaries, rstart + 3u)) {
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
            if (tjit_bc_is_boundary(boundaries, kb))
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
                    if (p1 + 1u < bc_len && !tjit_bc_is_boundary(boundaries, p1) &&
                        bc[p1] == OP_push_0) {
                        uint32_t p2 = p1 + 1u;
                        if (p2 < bc_len && !tjit_bc_is_boundary(boundaries, p2)) {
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
                                !tjit_bc_is_boundary(boundaries, p3) && bc[p3] == OP_append &&
                                !tjit_bc_is_boundary(boundaries, p3 + 1u) &&
                                bc[p3 + 1u] == OP_drop) {
                                uint32_t p4 = p3 + 2u;
                                if (p4 + 5u <= bc_len && !tjit_bc_is_boundary(boundaries, p4) &&
                                    bc[p4] == OP_undefined &&
                                    !tjit_bc_is_boundary(boundaries, p4 + 1u) &&
                                    bc[p4 + 1u] == OP_swap &&
                                    !tjit_bc_is_boundary(boundaries, p4 + 2u) &&
                                    bc[p4 + 2u] == OP_apply && get_u16(bc + p4 + 3u) == 0u) {
                                    spread_src_pos = p2;
                                    spread_seq_start = sp_pos;
                                    spread_seq_end = p4 + 5u;
                                    spread_is_method = 0u;
                                } else if (p4 + 4u <= bc_len &&
                                           !tjit_bc_is_boundary(boundaries, p4) &&
                                           bc[p4] == OP_perm3 &&
                                           !tjit_bc_is_boundary(boundaries, p4 + 1u) &&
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
        bc[rstart] == OP_special_object && !tjit_bc_is_boundary(boundaries, rstart) &&
        !tjit_bc_is_boundary(boundaries, rstart + 2u)) {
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
                if (tjit_bc_is_boundary(boundaries, kb))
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
                        if (p1 >= bc_len || tjit_bc_is_boundary(boundaries, p1)) {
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
                            !tjit_bc_is_boundary(boundaries, p2) && bc[p2] == OP_get_array_el) {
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

/* Unified whole-function proof that var_buf[0 .. var_count - 1] only ever holds non-refcounted
 * tags (up to 64 locals, zero aliased locals, and sound OP_catch / iterator / dispose rejection),
 * enabling zero-decref epilogues identically across all native JIT backends. */
static __maybe_unused int tjit_bc_prove_no_ref_locals(const JSFunctionBytecode *b,
                                                      uint64_t aliased_loc_mask,
                                                      int has_high_loc_alias)
{
    if (!b || b->var_count == 0)
        return 1;
    if (b->var_count > 64 || aliased_loc_mask != 0 || has_high_loc_alias || !b->byte_code_buf ||
        b->byte_code_len <= 0)
        return 0;
    const uint8_t *bc = b->byte_code_buf;
    uint32_t bc_len = (uint32_t)b->byte_code_len;
    uint8_t *is_tgt = (uint8_t *)calloc(bc_len + 1u, 1);
    if (!is_tgt)
        return 0;
    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len) {
            free(is_tgt);
            return 0;
        }
        int32_t bt = tc_branch_target(bc, p, op);
        if (bt >= 0 && (uint32_t)bt < bc_len)
            is_tgt[bt] = 1;
        if (op == OP_gosub && p + (uint32_t)sz < bc_len)
            is_tgt[p + (uint32_t)sz] = 1;
        p += (uint32_t)sz;
    }
    /* st_nr[k]: 1=numeric nonref (int/bool/f64), 2=other nonref (null/undef), 0=maybe-ref */
    uint8_t st_nr[32];
    int sp = 0;
    int ok = 1;
    for (uint32_t p = 0; p < bc_len && ok;) {
        if (is_tgt[p])
            sp = 0;
        int op = bc[p];
        int sz = tc_opcode_size(op);
        switch (op) {
        case OP_nop:
#ifdef QJS_DEBUGGER
            ok = 0;
#endif
            break;
        case OP_catch:
        case OP_eval:
        case OP_apply_eval:
        case OP_with_get_var:
        case OP_with_put_var:
        case OP_with_delete_var:
        case OP_with_make_ref:
        case OP_with_get_ref:
        case OP_with_get_ref_undef:
        case OP_using_dispose:
        case OP_using_dispose_async:
        case OP_for_in_start:
        case OP_for_of_start:
        case OP_for_await_of_start:
        case OP_close_loc:
        case OP_make_loc_ref:
            ok = 0;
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
        case OP_push_i8:
        case OP_push_i16:
        case OP_push_i32:
        case OP_push_false:
        case OP_push_true:
            if (sp < 32)
                st_nr[sp++] = 1;
            break;
        case OP_undefined:
        case OP_null:
            if (sp < 32)
                st_nr[sp++] = 2;
            break;
        case OP_gosub:
            sp = 0;
            break;
        case OP_push_const8:
        case OP_push_const: {
            uint32_t cidx = (op == OP_push_const8) ? bc[p + 1] : get_u32(bc + p + 1);
            uint8_t nr = 0;
            if (b->cpool && cidx < (uint32_t)b->cpool_count) {
                JSValue cv = b->cpool[cidx];
                int32_t ct = JS_VALUE_GET_TAG(cv);
                if (ct == JS_TAG_INT || ct == JS_TAG_FLOAT64 || ct == JS_TAG_BOOL)
                    nr = 1;
                else if (ct == JS_TAG_NULL || ct == JS_TAG_UNDEFINED)
                    nr = 2;
            }
            if (sp < 32)
                st_nr[sp++] = nr;
            break;
        }
        case OP_get_loc0:
        case OP_get_loc1:
        case OP_get_loc2:
        case OP_get_loc3:
        case OP_get_loc8:
        case OP_get_loc:
        case OP_get_loc_check:
            if (sp < 32)
                st_nr[sp++] = 2;
            break;
        case OP_get_loc0_loc1:
            if (sp + 1 < 32) {
                st_nr[sp++] = 2;
                st_nr[sp++] = 2;
            } else
                sp = 0;
            break;
        case OP_dup:
            if (sp >= 1 && sp < 32) {
                st_nr[sp] = st_nr[sp - 1];
                sp++;
            } else
                sp = 0;
            break;
        case OP_drop:
            if (sp > 0)
                sp--;
            break;
        case OP_nip:
            if (sp >= 2) {
                st_nr[sp - 2] = st_nr[sp - 1];
                sp--;
            } else
                sp = 0;
            break;
        case OP_swap:
            if (sp >= 2) {
                uint8_t t = st_nr[sp - 1];
                st_nr[sp - 1] = st_nr[sp - 2];
                st_nr[sp - 2] = t;
            } else
                sp = 0;
            break;
        case OP_sub:
        case OP_mul:
        case OP_div:
        case OP_mod:
        case OP_pow:
        case OP_shl:
        case OP_sar:
        case OP_shr:
        case OP_and:
        case OP_or:
        case OP_xor:
            if (op == OP_shr) {
                if (sp >= 2) {
                    sp--;
                    st_nr[sp - 1] = 1;
                } else {
                    sp = 1;
                    st_nr[0] = 1;
                }
            } else if (sp >= 2 && st_nr[sp - 1] == 1 && st_nr[sp - 2] == 1) {
                sp--;
                st_nr[sp - 1] = 1;
            } else {
                if (sp >= 2) {
                    sp--;
                    st_nr[sp - 1] = 0;
                } else
                    sp = 0;
            }
            break;
        case OP_add:
            if (sp >= 2 && st_nr[sp - 1] == 1 && st_nr[sp - 2] == 1) {
                sp--;
                st_nr[sp - 1] = 1;
            } else {
                if (sp >= 2) {
                    sp--;
                    st_nr[sp - 1] = 0;
                } else
                    sp = 0;
            }
            break;
        case OP_neg:
        case OP_inc:
        case OP_dec:
        case OP_not:
            if (sp >= 1 && st_nr[sp - 1] == 1)
                st_nr[sp - 1] = 1;
            else if (sp >= 1)
                st_nr[sp - 1] = 0;
            break;
        case OP_plus:
        case OP_lnot:
        case OP_is_undefined:
        case OP_is_null:
        case OP_is_undefined_or_null:
        case OP_typeof_is_undefined:
        case OP_typeof_is_function:
            if (sp >= 1)
                st_nr[sp - 1] = 1;
            else {
                sp = 1;
                st_nr[0] = 1;
            }
            break;
        case OP_lt:
        case OP_lte:
        case OP_gt:
        case OP_gte:
        case OP_eq:
        case OP_neq:
        case OP_strict_eq:
        case OP_strict_neq:
        case OP_in:
        case OP_instanceof:
        case OP_private_in:
            if (sp >= 2) {
                sp--;
                st_nr[sp - 1] = 1;
            } else {
                sp = 1;
                st_nr[0] = 1;
            }
            break;
        case OP_if_false8:
        case OP_if_true8:
        case OP_if_false:
        case OP_if_true:
            if (sp > 0)
                sp--;
            break;
        case OP_set_loc_uninitialized:
        case OP_inc_loc:
        case OP_dec_loc:
            break;
        case OP_add_loc:
            if (sp >= 1 && st_nr[sp - 1] == 1)
                sp--;
            else
                ok = 0;
            break;
        case OP_put_loc0:
        case OP_put_loc1:
        case OP_put_loc2:
        case OP_put_loc3:
        case OP_put_loc8:
        case OP_put_loc:
        case OP_put_loc_check:
        case OP_put_loc_check_init:
            if (sp >= 1 && st_nr[sp - 1] != 0)
                sp--;
            else
                ok = 0;
            break;
        case OP_set_loc0:
        case OP_set_loc1:
        case OP_set_loc2:
        case OP_set_loc3:
        case OP_set_loc8:
        case OP_set_loc:
            if (!(sp >= 1 && st_nr[sp - 1] != 0))
                ok = 0;
            break;
        default:
            if ((op == OP_fclosure || op == OP_fclosure8) && b->var_ref_count > 0)
                ok = 0;
            sp = 0;
            break;
        }
        p += (uint32_t)sz;
    }
    free(is_tgt);
    return ok;
}

#endif /* QJS_TJIT_BC_ANALYSIS_INC */
