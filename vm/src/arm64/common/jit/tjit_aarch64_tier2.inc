/*
 * QuickJS-Turbo Three-Tier Light-JIT — AArch64 (ARM64 / AAPCS64) Tier-2 Optimizing Compiler
 *
 * Optimizes hot normal JS functions promoted from Tier-1 using four synergistic passes:
 *   1. Native AAPCS64 Callee-Saved Scalar & Float64 Register Allocation:
 *      - 4 callee-saved scalar GPRs (X24, X26, X27, X28) for unboxed int32_t & JSObject* receivers
 *      - 8 callee-saved IEEE-754 Float64 FPRs (D8..D15) for unboxed double slots & hoisted constants
 *      - Dirty-in-register loop promotion (0 var_buf/arg_buf memory writes per iteration in call-free
 *        inner loops, sinking write-backs to loop-exit shims & cold slow/interrupt/deopt stubs)
 *   2. Orthogonal Virtual Expression Stack (VStack):
 *      - 6 caller-saved temporary GPRs (X2..X7) + 6 caller-saved temporary FPRs (D2..D7), 100% disjoint
 *        from instruction-local scratches (X0, X1, X8..X15 and D0, D1) and pinned VM/loop registers
 *      - Eliminates 16-byte JSValue operand-stack push/pop and refcount churn across intra-block trees
 *   3. Sound + Profile-Guided Speculative Type Specialization & Super-Instructions:
 *      - Zero-box Int32 & IEEE-754 Float64 ALU, seamless Int32->Float64 mixed-operand promotion,
 *        wrapping `(a +/- b) | 0` super-ops, and 2-instruction fused Compare + Conditional Branch
 *      - Baked monomorphic JS_IC_OWN / JS_IC_PROTO / JS_IC_REPLACE property access & unboxed stores
 *      - Lossless mid-instruction speculative deoptimization (`tjit_spec_deopt_continue` -> NO_SPEC)
 *   4. Loop-Invariant Code Motion (LICM — Preheader Guard & Constant/Object Hoisting):
 *      - LICM-1: Loop-carried & loop-invariant local/argument tag guards + register preloads
 *      - LICM-2: Constant-pool Float64 immediates hoisted into free D8..D15 registers
 *      - LICM-3: Dominant monomorphic JS_IC_OWN receiver shape/exotic guards hoisted to preheader
 *      - LICM-4: Dominant dense fast-Array class/bitfield/length guards hoisted to preheader
 */

static const uint8_t a64_t2_pin_gprs[4] = {A64_X24, A64_X26, A64_X27, A64_X28};
static const uint8_t a64_t2_pin_fprs[8] = {A64_D8,  A64_D9,  A64_D10, A64_D11,
                                           A64_D12, A64_D13, A64_D14, A64_D15};
static const uint8_t a64_t2_tmp_gprs[6] = {A64_X2, A64_X3, A64_X4, A64_X5, A64_X6, A64_X7};
static const uint8_t a64_t2_tmp_fprs[6] = {A64_D2, A64_D3, A64_D4, A64_D5, A64_D6, A64_D7};

enum {
    A64_KT_TOP = 0,
    A64_KT_INT = 1,
    A64_KT_F64 = 2,
    A64_KT_BOOL = 3,
    A64_KT_NONREF = 4,
    A64_KT_OBJ = 5,
    A64_KT_BOT = 6
};

enum { A64_PIN_NONE = 0, A64_PIN_I32 = 1, A64_PIN_F64 = 2, A64_PIN_OBJ = 3 };

enum {
    A64_VS_IMM_I32 = 1,
    A64_VS_IMM_TAG = 2,
    A64_VS_IMM_F64 = 3,
    A64_VS_PIN_I32 = 4,
    A64_VS_PIN_F64 = 5,
    A64_VS_PIN_OBJ = 6,
    A64_VS_BORROW = 7,
    A64_VS_TMP_I32 = 8,
    A64_VS_TMP_BOOL = 9,
    A64_VS_TMP_F64 = 10,
    A64_VS_BORROW_THIS = 11
};

enum {
    A64_T2_COLD_SPEC_DEOPT = 0,
    A64_T2_COLD_FREE_VAL,
    A64_T2_COLD_HELPER0,
    A64_T2_COLD_HELPER0_U32,
    A64_T2_COLD_HELPER0_PTR,
    A64_T2_COLD_HELPER2_U32,
    A64_T2_COLD_HELPER3_VAR,
    A64_T2_COLD_INTERRUPT,
    A64_T2_COLD_TO_BOOL_BR,
    A64_T2_COLD_POLY_GET,
    A64_T2_COLD_POLY_PUT
};

#define A64_T2_VS_MAX 8
#define A64_T2_MAX_LOOPS 8
#define A64_T2_MAX_PIN_SLOTS 10
#define A64_T2_MAX_FCONST 4

typedef struct A64T2VSlot {
    uint8_t kind;
    uint8_t reg; /* hardware GPR/FPR or Temp index encoded via reg */
    uint8_t sid; /* 0..11 for pinned/borrowed slot, 0xFF if none */
    uint8_t is_arg;
    uint16_t idx;
    int32_t imm32;
    int32_t tag;
    uint64_t u64;
} A64T2VSlot;

typedef struct A64T2PinSlot {
    uint8_t sid; /* 0..7 = loc[0..7], 8..11 = arg[0..3] */
    uint8_t is_arg;
    uint8_t kind;           /* A64_PIN_I32, A64_PIN_F64, A64_PIN_OBJ */
    uint8_t reg;            /* A64_X24..X28 or A64_D8..D15 */
    uint8_t is_dirty;       /* mutated inside loop */
    uint8_t write_through;  /* 1 when loop contains JS calls; 0 for pure register-only loop */
    uint8_t hoist_fast_arr; /* LICM-4: preheader verified JS_CLASS_ARRAY + fast_array + dense len */
    uint8_t hoist_chk_proto;
    uint8_t hoist_chk_ta_len;
    uint16_t idx;
    JSShape *hoist_shape; /* LICM-3: preheader verified !is_exotic && shape == hoist_shape */
} A64T2PinSlot;

typedef struct A64T2HoistFConst {
    uint32_t cidx;
    uint8_t fpr;
    uint64_t bits;
} A64T2HoistFConst;

typedef struct A64T2LoopPlan {
    uint32_t hdr_pc;
    uint32_t end_pc;
    int32_t orig_hdr_lbl;
    int32_t inner_hdr_lbl;
    uint8_t call_free;
    uint8_t pure_f64_arr;
    uint8_t pure_i32_arr;
    uint8_t nslots;
    uint8_t nfconsts;
    const uint64_t *ta_epoch_ptr;
    uint64_t ta_proto_epoch;
    int8_t sid_to_pin[16];
    A64T2PinSlot slots[A64_T2_MAX_PIN_SLOTS];
    A64T2HoistFConst fconsts[A64_T2_MAX_FCONST];
} A64T2LoopPlan;

typedef struct A64T2ExitShim {
    uint8_t lp_idx;
    uint32_t tgt_pc;
    int32_t shim_lbl;
} A64T2ExitShim;

typedef struct A64T2ColdStub {
    uint8_t kind;
    uint8_t u_reg;
    uint8_t tag_reg;
    uint8_t is_false_br;
    uint8_t active_lp1;
    uint8_t vs_cnt;
    int32_t stub_lbl;
    int32_t resume_lbl;
    int32_t branch_lbl;
    uint32_t pc_off;
    uint32_t resume_pc_off;
    uint32_t branch_pc_off;
    uint32_t arg1;
    uint32_t arg2;
    void *ptr_arg;
    void *fn_ptr;
    A64T2VSlot vs_snap[A64_T2_VS_MAX];
} A64T2ColdStub;

typedef struct A64T2Ctx {
    JSContext *ctx;
    JSRuntime *rt;
    TJitRuntime *jrt;
    JSFunctionBytecode *b;
    JSVarRef **live_var_refs;
    const TJitCode *prev_jc;
    const uint8_t *bc;
    uint32_t bc_len;
    uint8_t *helper_stub;
    uint8_t *leaf_helper_stub;

    TJitBuf code;
    TJitCode *jc;
    int32_t *pc_labels;
    uint8_t *boundaries;
    uint8_t *backedge_tgts;
    int16_t *sp_h;
    uint8_t *sound_kt; /* [bc_len * 12] */

    uint16_t slot_ok;
    int has_loop_backedge;
    int has_js_call;
    int uses_this;
    int has_special_obj;
    int has_fclosure;
    int has_define_class;
    int has_arg_mut;
    int has_op_rest;
    int has_mapped_args;
    uint64_t aliased_loc_mask;
    uint64_t aliased_arg_mask;
    int has_high_loc_alias;
    int has_high_arg_alias;
    A64ElidePlan elide;

    A64T2LoopPlan loops[A64_T2_MAX_LOOPS];
    uint8_t loop_cnt;
    uint8_t cur_lp1;

    A64T2VSlot vs[A64_T2_VS_MAX];
    uint8_t vs_depth;
    uint8_t used_gpr_mask;
    uint8_t used_fpr_mask;

    A64T2ColdStub *stubs;
    uint32_t stub_cnt;
    uint32_t stub_cap;

    A64T2ExitShim *exit_shims;
    uint32_t exit_shim_cnt;
    uint32_t exit_shim_cap;

    A64ObjLitPlan *obj_plans;
    TJitObjLitSite *obj_sites;
    uint32_t obj_plan_cnt;
    uint8_t *sw_visited;
    uint8_t *borrow_push_pcs;
    uint8_t *borrow_call_modes;
    uint8_t *self_push_pcs;
    uint8_t *self_call_modes;
    int has_inline_sites;

    int32_t exit_return_lbl;
    int32_t exit_return_clean_lbl;
    int32_t exit_exception_lbl;
    int32_t body_start_lbl;
    int32_t folded_entry_lbl;
    int32_t folded_epilogue_lbl;
    int32_t fast_ret_dispatch_lbl;
    int32_t self_fast_entry_lbl;
    int32_t self_tco_lbl;
    int32_t thin_mat_lbl;
    int32_t folded_cst_off;
    int has_folded_entry;
    int has_self_fast_entry;
    int use_thin_self_st;
    int slim_std_frame;
    uint32_t frame_bytes;
} A64T2Ctx;

static int a64_t2_will_inline_call_site(const A64T2Ctx *cu, uint32_t pos, uint32_t argc,
                                        int is_method);

static void a64_t2_cleanup(A64T2Ctx *cu, int failed)
{
    if (failed) {
        free(cu->jc);
        free(cu->obj_sites);
    }
    free(cu->obj_plans);
    free(cu->sw_visited);
    free(cu->borrow_push_pcs);
    free(cu->borrow_call_modes);
    free(cu->self_push_pcs);
    free(cu->self_call_modes);
    free(cu->pc_labels);
    free(cu->boundaries);
    free(cu->backedge_tgts);
    free(cu->sp_h);
    free(cu->sound_kt);
    free(cu->stubs);
    free(cu->exit_shims);
    tb_free(&cu->code);
}

static inline int a64_t2_opcode_npop_npush(const uint8_t *bc, uint32_t pos, int op, int *out_pop,
                                           int *out_push)
{
    int npop = tc_op_npop[op];
    int npush = tc_op_npush[op];
    if (op >= OP_call0 && op <= OP_call3) {
        npop += (op - OP_call0);
    } else if (op == OP_call || op == OP_tail_call || op == OP_call_method ||
               op == OP_tail_call_method || op == OP_call_constructor || op == OP_array_from) {
        npop += (int)get_u16(bc + pos + 1);
    }
    *out_pop = npop;
    *out_push = npush;
    return 1;
}

static inline int a64_t2_decode_slot_op(const uint8_t *bc, uint32_t pos, int *out_kind,
                                        int *out_is_arg, uint32_t *out_idx)
{
    int op = bc[pos];
    switch (op) {
    case OP_get_loc0:
    case OP_get_loc1:
    case OP_get_loc2:
    case OP_get_loc3:
        *out_kind = 0;
        *out_is_arg = 0;
        *out_idx = (uint32_t)(op - OP_get_loc0);
        return 1;
    case OP_get_loc8:
        *out_kind = 0;
        *out_is_arg = 0;
        *out_idx = bc[pos + 1];
        return 1;
    case OP_get_loc:
        *out_kind = 0;
        *out_is_arg = 0;
        *out_idx = get_u16(bc + pos + 1);
        return 1;
    case OP_get_arg0:
    case OP_get_arg1:
    case OP_get_arg2:
    case OP_get_arg3:
        *out_kind = 0;
        *out_is_arg = 1;
        *out_idx = (uint32_t)(op - OP_get_arg0);
        return 1;
    case OP_get_arg:
        *out_kind = 0;
        *out_is_arg = 1;
        *out_idx = get_u16(bc + pos + 1);
        return 1;
    case OP_put_loc0:
    case OP_put_loc1:
    case OP_put_loc2:
    case OP_put_loc3:
        *out_kind = 1;
        *out_is_arg = 0;
        *out_idx = (uint32_t)(op - OP_put_loc0);
        return 1;
    case OP_put_loc8:
        *out_kind = 1;
        *out_is_arg = 0;
        *out_idx = bc[pos + 1];
        return 1;
    case OP_put_loc:
        *out_kind = 1;
        *out_is_arg = 0;
        *out_idx = get_u16(bc + pos + 1);
        return 1;
    case OP_put_arg0:
    case OP_put_arg1:
    case OP_put_arg2:
    case OP_put_arg3:
        *out_kind = 1;
        *out_is_arg = 1;
        *out_idx = (uint32_t)(op - OP_put_arg0);
        return 1;
    case OP_put_arg:
        *out_kind = 1;
        *out_is_arg = 1;
        *out_idx = get_u16(bc + pos + 1);
        return 1;
    case OP_set_loc0:
    case OP_set_loc1:
    case OP_set_loc2:
    case OP_set_loc3:
        *out_kind = 2;
        *out_is_arg = 0;
        *out_idx = (uint32_t)(op - OP_set_loc0);
        return 1;
    case OP_set_loc8:
        *out_kind = 2;
        *out_is_arg = 0;
        *out_idx = bc[pos + 1];
        return 1;
    case OP_set_loc:
        *out_kind = 2;
        *out_is_arg = 0;
        *out_idx = get_u16(bc + pos + 1);
        return 1;
    case OP_set_arg0:
    case OP_set_arg1:
    case OP_set_arg2:
    case OP_set_arg3:
        *out_kind = 2;
        *out_is_arg = 1;
        *out_idx = (uint32_t)(op - OP_set_arg0);
        return 1;
    case OP_set_arg:
        *out_kind = 2;
        *out_is_arg = 1;
        *out_idx = get_u16(bc + pos + 1);
        return 1;
    default:
        return 0;
    }
}

static inline uint8_t a64_t2_kt_is_nonref(uint8_t kt)
{
    return kt == A64_KT_INT || kt == A64_KT_F64 || kt == A64_KT_BOOL || kt == A64_KT_NONREF;
}

static inline uint8_t a64_t2_kt_meet(uint8_t a, uint8_t b)
{
    if (a == A64_KT_TOP)
        return b;
    if (b == A64_KT_TOP || a == b)
        return a;
    if (a64_t2_kt_is_nonref(a) && a64_t2_kt_is_nonref(b))
        return A64_KT_NONREF;
    return A64_KT_BOT;
}

/* ============================================================================
 * Pass 0: CFG, Exact Stack Height, Forward Type Analysis & 4-Way LICM Planner
 * ============================================================================ */
static int a64_t2_analyze(A64T2Ctx *cu)
{
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    JSFunctionBytecode *b = cu->b;
    TJitBuf *c = &cu->code;

    uint64_t tdz_loc_mask = 0;
    int has_high_tdz = 0;
    uint32_t args_special_cnt = 0;

    for (uint32_t pos = 0; pos < bc_len;) {
        int op = bc[pos];
        if (op >= OP_COUNT || op == OP_eval || op == OP_apply_eval || op == OP_catch ||
            op == OP_gosub || op == OP_ret || op == OP_using_dispose ||
            op == OP_using_dispose_async || op == OP_using_dispose_init ||
            op == OP_using_dispose_merge || op == OP_using_dispose_end || op == OP_using_check ||
            (op >= OP_with_get_var && op <= OP_with_get_ref_undef))
            return 0;
        int sz = tc_opcode_size(op);
        if (sz <= 0 || pos + (uint32_t)sz > bc_len)
            return 0;

        int32_t tgt = tc_branch_target(bc, pos, op);
        if (tgt >= 0) {
            if ((uint32_t)tgt >= bc_len)
                return 0;
            cu->boundaries[tgt >> 3] |= (uint8_t)(1u << (tgt & 7u));
            if ((uint32_t)tgt <= pos) {
                int is_destr = ((op == OP_goto8 || op == OP_goto16 || op == OP_goto) &&
                                (uint32_t)tgt + 2u <= bc_len && bc[tgt] == OP_dup &&
                                bc[tgt + 1] == OP_to_object);
                if (!is_destr) {
                    cu->backedge_tgts[tgt >> 3] |= (uint8_t)(1u << (tgt & 7u));
                    cu->has_loop_backedge = 1;
                }
            }
            if (cu->pc_labels[tgt] < 0)
                cu->pc_labels[tgt] = tb_new_label(c);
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
        } else if (op == OP_set_loc_uninitialized || op == OP_get_loc_check ||
                   op == OP_put_loc_check || op == OP_put_loc_check_init) {
            uint32_t tidx = get_u16(bc + pos + 1);
            if (tidx < 64u)
                tdz_loc_mask |= (1ULL << tidx);
            else
                has_high_tdz = 1;
        } else if (op == OP_special_object) {
            uint8_t sarg = bc[pos + 1];
            if (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
                cu->has_mapped_args = 1;
            if (sarg == OP_SPECIAL_OBJECT_ARGUMENTS || sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
                args_special_cnt++;
            else if (sarg == OP_SPECIAL_OBJECT_NEW_TARGET)
                cu->has_special_obj = 1;
            else if (sarg != OP_SPECIAL_OBJECT_THIS_FUNC && sarg != OP_SPECIAL_OBJECT_NULL_PROTO)
                return 0;
        } else if (op == OP_check_ctor || op == OP_check_ctor_return) {
            cu->has_special_obj = 1;
        } else if (op == OP_init_ctor) {
            return 0;
        }
        if (op == OP_call0 || op == OP_call1 || op == OP_call2 || op == OP_call3 || op == OP_call ||
            op == OP_call_method || op == OP_tail_call || op == OP_tail_call_method ||
            op == OP_call_constructor || op == OP_apply)
            cu->has_js_call = 1;

        pos += (uint32_t)sz;
    }

    if (!cu->has_arg_mut && b->vardefs && cu->has_fclosure) {
        for (int ai = 0; ai < b->arg_count; ai++) {
            if (b->vardefs[ai].is_captured) {
                cu->has_arg_mut = 1;
                break;
            }
        }
    }
    if (!cu->has_arg_mut && tjit_callee_child_mutates_captured_arg(b))
        cu->has_arg_mut = 1;
    if (!cu->has_arg_mut && (!b->vardefs && cu->has_fclosure))
        cu->has_arg_mut = 1;
    int raw_arg_mut = cu->has_arg_mut;
    if (!cu->has_arg_mut && cu->has_mapped_args)
        cu->has_arg_mut = 1;
    a64_detect_elide_rest_and_args(cu->ctx, b, bc, bc_len, cu->boundaries, 0, 0,
                                   cu->has_loop_backedge, cu->has_fclosure, 0, cu->has_op_rest,
                                   args_special_cnt, raw_arg_mut, &cu->has_mapped_args,
                                   &cu->has_arg_mut, &cu->elide);
    if (args_special_cnt > (uint32_t)(cu->elide.elide_args_loc >= 0 ? 1u : 0u))
        return 0;
    (void)has_high_tdz;
    cu->slot_ok = 0;
    if (!cu->has_high_loc_alias && (b->vardefs || !cu->has_fclosure)) {
        for (uint32_t i = 0; i < 8u && i < (uint32_t)b->var_count; i++) {
            if ((cu->aliased_loc_mask & (1ULL << i)) || (tdz_loc_mask & (1ULL << i)))
                continue;
            if (cu->elide.elide_args_loc == (int32_t)i)
                continue;
            if (cu->elide.elide_rest_loc == (int32_t)i && cu->elide.elide_rest_kind == 0)
                continue;
            if (b->vardefs && b->vardefs[b->arg_count + i].is_captured)
                continue;
            cu->slot_ok |= (uint16_t)(1u << i);
        }
    }
    if (!cu->has_mapped_args && !cu->has_op_rest && !cu->has_high_arg_alias &&
        (b->vardefs || !cu->has_fclosure)) {
        for (uint32_t j = 0; j < 8u && j < (uint32_t)b->arg_count; j++) {
            if (cu->aliased_arg_mask & (1ULL << j))
                continue;
            if (cu->elide.elide_rest_loc == (int32_t)j && cu->elide.elide_rest_kind == 1)
                continue;
            if (cu->has_fclosure && b->vardefs && b->vardefs[j].is_captured)
                continue;
            cu->slot_ok |= (uint16_t)(1u << (8u + j));
        }
    }

    /* Compute exact operand-stack height at every reachable instruction via worklist */
    for (uint32_t i = 0; i < bc_len; i++)
        cu->sp_h[i] = -1;
    uint32_t *wl = (uint32_t *)malloc(bc_len * sizeof(uint32_t));
    if (!wl)
        return 0;
    uint32_t wl_n = 0;
    cu->sp_h[0] = 0;
    wl[wl_n++] = 0;
    while (wl_n > 0) {
        uint32_t p = wl[--wl_n];
        while (p < bc_len) {
            int op = bc[p];
            int sz = tc_opcode_size(op);
            int npop = 0, npush = 0;
            a64_t2_opcode_npop_npush(bc, p, op, &npop, &npush);
            int32_t cur_h = cu->sp_h[p];
            if (cur_h < npop || cur_h - npop + npush > (int32_t)b->stack_size + 4) {
                free(wl);
                return 0;
            }
            int32_t next_h = cur_h - npop + npush;
            int32_t bt = tc_branch_target(bc, p, op);
            if (bt >= 0) {
                if (cu->sp_h[bt] < 0) {
                    cu->sp_h[bt] = (int16_t)next_h;
                    wl[wl_n++] = (uint32_t)bt;
                } else if (cu->sp_h[bt] != next_h) {
                    free(wl);
                    return 0;
                }
            }
            if (op == OP_goto8 || op == OP_goto16 || op == OP_goto || op == OP_return ||
                op == OP_return_undef || op == OP_throw || op == OP_throw_error ||
                op == OP_tail_call || op == OP_tail_call_method)
                break;
            uint32_t np = p + (uint32_t)sz;
            if (np >= bc_len)
                break;
            if (cu->sp_h[np] < 0) {
                cu->sp_h[np] = (int16_t)next_h;
                p = np;
            } else if (cu->sp_h[np] == next_h) {
                break;
            } else {
                free(wl);
                return 0;
            }
        }
    }
    free(wl);

    /* Forward sound abstract type pass over slot_ok (identifies provably non-refcounted slots) */
    uint8_t *reached = (uint8_t *)calloc(bc_len, 1);
    uint8_t *stk_kt = (uint8_t *)calloc((size_t)bc_len * 8u, 1);
    if (!reached || !stk_kt) {
        free(reached);
        free(stk_kt);
        return 0;
    }
    reached[0] = 1;
    for (uint32_t s = 0; s < 16u; s++)
        cu->sound_kt[s] = (s < 8u && (cu->slot_ok & (1u << s))) ? A64_KT_NONREF : A64_KT_BOT;

    int changed = 1;
    int iter = 0;
    while (changed && iter++ < 24) {
        changed = 0;
        for (uint32_t p = 0; p < bc_len;) {
            int op = bc[p];
            int sz = tc_opcode_size(op);
            if (!reached[p]) {
                p += (uint32_t)sz;
                continue;
            }
            uint8_t cur_kt[16];
            memcpy(cur_kt, &cu->sound_kt[(size_t)p * 16u], 16u);
            uint8_t st[16];
            int32_t h = cu->sp_h[p];
            for (int k = 0; k < 16; k++)
                st[k] = (k < h && k < 8) ? stk_kt[(size_t)p * 8u + (size_t)k] : A64_KT_BOT;

            int npop = 0, npush = 0;
            a64_t2_opcode_npop_npush(bc, p, op, &npop, &npush);
            uint8_t top0 = (h >= 1 && h - 1 < 16) ? st[h - 1] : A64_KT_BOT;
            uint8_t top1 = (h >= 2 && h - 2 < 16) ? st[h - 2] : A64_KT_BOT;
            int32_t nh = h - npop;

            int sk_kind = 0, sk_arg = 0;
            uint32_t sk_idx = 0;
            if (a64_t2_decode_slot_op(bc, p, &sk_kind, &sk_arg, &sk_idx)) {
                uint32_t sid = sk_arg ? (8u + sk_idx) : sk_idx;
                int ok_s = (sk_idx < 8u) && (cu->slot_ok & (1u << sid));
                if (sk_kind == 0) {
                    if (nh >= 0 && nh < 16)
                        st[nh] = ok_s ? cur_kt[sid] : A64_KT_BOT;
                } else if (sk_kind == 1) {
                    if (ok_s)
                        cur_kt[sid] = top0;
                } else {
                    if (ok_s)
                        cur_kt[sid] = top0;
                    if (nh >= 0 && nh < 16)
                        st[nh] = top0;
                }
            } else if (op == OP_get_loc0_loc1) {
                for (uint32_t li = 0; li < 2u; li++) {
                    int ok_s = (cu->slot_ok & (1u << li)) != 0;
                    if (nh + (int32_t)li >= 0 && nh + (int32_t)li < 16)
                        st[nh + (int32_t)li] = ok_s ? cur_kt[li] : A64_KT_BOT;
                }
            } else {
                for (int k = 0; k < npush && nh + k < 16; k++)
                    st[nh + k] = A64_KT_BOT;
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
                    if (nh < 16)
                        st[nh] = A64_KT_INT;
                    break;
                case OP_push_false:
                case OP_push_true:
                    if (nh < 16)
                        st[nh] = A64_KT_BOOL;
                    break;
                case OP_undefined:
                case OP_null:
                case OP_push_bigint_i32:
                    if (nh < 16)
                        st[nh] = A64_KT_NONREF;
                    break;
                case OP_push_const8:
                case OP_push_const: {
                    uint32_t cidx = (op == OP_push_const8) ? bc[p + 1] : get_u32(bc + p + 1);
                    if (b->cpool && cidx < (uint32_t)b->cpool_count && nh < 16) {
                        int32_t ctag = JS_VALUE_GET_TAG(b->cpool[cidx]);
                        if (ctag == JS_TAG_INT)
                            st[nh] = A64_KT_INT;
                        else if (ctag == JS_TAG_FLOAT64)
                            st[nh] = A64_KT_F64;
                        else if (ctag == JS_TAG_BOOL)
                            st[nh] = A64_KT_BOOL;
                        else if (!JS_VALUE_HAS_REF_COUNT(b->cpool[cidx]))
                            st[nh] = A64_KT_NONREF;
                    }
                    break;
                }
                case OP_dup:
                    if (nh + 1 < 16) {
                        st[nh] = top0;
                        st[nh + 1] = top0;
                    }
                    break;
                case OP_add:
                    if (nh < 16 &&
                        (top0 == A64_KT_INT || top0 == A64_KT_F64 || top0 == A64_KT_BOOL) &&
                        (top1 == A64_KT_INT || top1 == A64_KT_F64 || top1 == A64_KT_BOOL))
                        st[nh] =
                            (top0 == A64_KT_F64 || top1 == A64_KT_F64) ? A64_KT_F64 : A64_KT_NONREF;
                    break;
                case OP_sub:
                case OP_mul:
                    if (nh < 16 &&
                        (top0 == A64_KT_INT || top0 == A64_KT_F64 || top0 == A64_KT_BOOL) &&
                        (top1 == A64_KT_INT || top1 == A64_KT_F64 || top1 == A64_KT_BOOL))
                        st[nh] =
                            (top0 == A64_KT_F64 || top1 == A64_KT_F64) ? A64_KT_F64 : A64_KT_NONREF;
                    break;
                case OP_div:
                    if (nh < 16 && (top0 == A64_KT_INT || top0 == A64_KT_F64) &&
                        (top1 == A64_KT_INT || top1 == A64_KT_F64))
                        st[nh] = A64_KT_F64;
                    break;
                case OP_and:
                case OP_or:
                case OP_xor:
                case OP_shl:
                case OP_sar:
                    if (nh < 16 &&
                        (top0 == A64_KT_INT || top0 == A64_KT_F64 || top0 == A64_KT_BOOL) &&
                        (top1 == A64_KT_INT || top1 == A64_KT_F64 || top1 == A64_KT_BOOL))
                        st[nh] = A64_KT_INT;
                    break;
                case OP_not:
                    if (nh < 16 &&
                        (top0 == A64_KT_INT || top0 == A64_KT_F64 || top0 == A64_KT_BOOL))
                        st[nh] = A64_KT_INT;
                    break;
                case OP_lt:
                case OP_lte:
                case OP_gt:
                case OP_gte:
                case OP_eq:
                case OP_neq:
                case OP_strict_eq:
                case OP_strict_neq:
                case OP_lnot:
                case OP_is_undefined:
                case OP_is_null:
                case OP_is_undefined_or_null:
                    if (nh < 16)
                        st[nh] = A64_KT_BOOL;
                    break;
                case OP_inc_loc:
                case OP_dec_loc: {
                    uint32_t lidx = bc[p + 1];
                    if (lidx < 8u && (cu->slot_ok & (1u << lidx)))
                        cur_kt[lidx] = (cur_kt[lidx] == A64_KT_INT || cur_kt[lidx] == A64_KT_F64 ||
                                        cur_kt[lidx] == A64_KT_BOOL)
                                           ? A64_KT_NONREF
                                           : A64_KT_BOT;
                    break;
                }
                case OP_add_loc: {
                    uint32_t lidx = bc[p + 1];
                    if (lidx < 8u && (cu->slot_ok & (1u << lidx))) {
                        cur_kt[lidx] =
                            ((cur_kt[lidx] == A64_KT_INT || cur_kt[lidx] == A64_KT_F64) &&
                             (top0 == A64_KT_INT || top0 == A64_KT_F64))
                                ? A64_KT_NONREF
                                : A64_KT_BOT;
                    }
                    break;
                }
#ifdef QJS_DEBUGGER
                case OP_nop:
                    for (int s = 0; s < 16; s++)
                        cur_kt[s] = A64_KT_BOT;
                    for (int k = 0; k < h && k < 16; k++)
                        st[k] = A64_KT_BOT;
                    break;
#endif
                default:
                    break;
                }
            }

            int32_t nh_out = h - npop + npush;
            uint32_t tgts[2];
            uint32_t nt = 0;
            int32_t bt = tc_branch_target(bc, p, op);
            if (bt >= 0)
                tgts[nt++] = (uint32_t)bt;
            if (!(op == OP_goto8 || op == OP_goto16 || op == OP_goto || op == OP_return ||
                  op == OP_return_undef || op == OP_throw || op == OP_throw_error ||
                  op == OP_tail_call || op == OP_tail_call_method) &&
                p + (uint32_t)sz < bc_len)
                tgts[nt++] = p + (uint32_t)sz;

            for (uint32_t ti = 0; ti < nt; ti++) {
                uint32_t t = tgts[ti];
                if (!reached[t]) {
                    reached[t] = 1;
                    memcpy(&cu->sound_kt[(size_t)t * 16u], cur_kt, 16u);
                    for (int k = 0; k < 8; k++)
                        stk_kt[(size_t)t * 8u + (size_t)k] = (k < nh_out) ? st[k] : A64_KT_BOT;
                    changed = 1;
                } else {
                    uint8_t *dkt = &cu->sound_kt[(size_t)t * 16u];
                    for (int s = 0; s < 16; s++) {
                        uint8_t m = a64_t2_kt_meet(dkt[s], cur_kt[s]);
                        if (m != dkt[s]) {
                            dkt[s] = m;
                            changed = 1;
                        }
                    }
                    uint8_t *dst = &stk_kt[(size_t)t * 8u];
                    for (int k = 0; k < 8 && k < nh_out; k++) {
                        uint8_t m = a64_t2_kt_meet(dst[k], st[k]);
                        if (m != dst[k]) {
                            dst[k] = m;
                            changed = 1;
                        }
                    }
                }
            }
            p += (uint32_t)sz;
        }
    }
    if (changed)
        memset(cu->sound_kt, A64_KT_BOT, (size_t)bc_len * 16u);

    /* Discover innermost non-overlapping natural loops [hdr_pc, end_pc) for Register Allocation & LICM */
    uint32_t cand_h[16], cand_e[16];
    uint32_t ncand = 0;
    for (uint32_t h = 0; h < bc_len && ncand < 16u; h++) {
        if (!(cu->backedge_tgts[h >> 3] & (1u << (h & 7u))))
            continue;
        if (!reached[h] || cu->sp_h[h] != 0)
            continue;
        uint32_t end_pc = 0;
        for (uint32_t p = h; p < bc_len;) {
            int op = bc[p], sz = tc_opcode_size(op);
            if (tc_branch_target(bc, p, op) == (int32_t)h)
                end_pc = p + (uint32_t)sz;
            p += (uint32_t)sz;
        }
        if (end_pc > h) {
            cand_h[ncand] = h;
            cand_e[ncand] = end_pc;
            ncand++;
        }
    }

    for (uint32_t i = 0; i < ncand && cu->loop_cnt < A64_T2_MAX_LOOPS; i++) {
        uint32_t h = cand_h[i], e = cand_e[i];
        int has_inner = 0;
        for (uint32_t j = 0; j < ncand; j++) {
            if (j != i && cand_h[j] >= h && cand_e[j] <= e) {
                has_inner = 1;
                break;
            }
        }
        if (has_inner)
            continue;
        int overlaps = 0;
        for (uint8_t k = 0; k < cu->loop_cnt; k++) {
            if (!(e <= cu->loops[k].hdr_pc || h >= cu->loops[k].end_pc))
                overlaps = 1;
        }
        if (overlaps)
            continue;

        /* Verify no external branch jumps into the middle (h, e) */
        int clean_entry = 1;
        for (uint32_t p = 0; p < bc_len;) {
            int op = bc[p], sz = tc_opcode_size(op);
            if (p < h || p >= e) {
                int32_t bt = tc_branch_target(bc, p, op);
                if (bt > (int32_t)h && bt < (int32_t)e) {
                    clean_entry = 0;
                    break;
                }
            }
            p += (uint32_t)sz;
        }
        if (!clean_entry)
            continue;

        /* Scan loop body [h, e) for call-freeness, dominant header prefix, slot types & F64 constants */
        int call_free = 1;
        int has_any_put_field = 0;
        int has_any_get_field = 0;
        int has_non_replace_put = 0;
        int has_arr_shape_hazard = 0;
        uint32_t dom_limit =
            e; /* first forward branch target inside (h, e], bounds unconditional prefix */

        uint16_t read_cnt[16] = {0};
        uint16_t write_cnt[16] = {0};
        uint8_t has_f64_src[16] = {0};
        uint8_t has_i32_src[16] = {0};
        uint8_t has_mul_use[16] = {0};
        uint8_t has_nonnum_src[16] = {0};
        uint8_t dom_arr_use[16] = {0};
        uint8_t dom_get_len_use[16] = {0};
        uint8_t has_put_arr_use[16] = {0};
        JSShape *dom_obj_shape[16] = {NULL};
        uint8_t obj_shape_conflict[16] = {0};
        uint8_t slot_put_replace[16] = {0};

        uint32_t fc_idx[8] = {0};
        uint16_t fc_cnt[8] = {0};
        uint8_t fc_n = 0;

        /* Check pre-loop assignments [0, h) for initial slot type hints (e.g. `let s = 0.5;` vs `let i = 0;`) */
        uint8_t pre_f64_hint[16] = {0};
        uint8_t pre_i32_hint[16] = {0};
        uint16_t pre_written = 0;
        uint8_t last_push_f64 = 0, last_push_i32 = 0;
        for (uint32_t p = 0; p < h;) {
            int op = bc[p], sz = tc_opcode_size(op);
            int sk_k = 0, sk_a = 0;
            uint32_t sk_i = 0;
            if (a64_t2_decode_slot_op(bc, p, &sk_k, &sk_a, &sk_i)) {
                uint32_t sid = sk_a ? (8u + sk_i) : sk_i;
                int ok_s = (sk_i < 8u && (cu->slot_ok & (1u << sid)));
                if (sk_k == 0) {
                    last_push_f64 = ok_s ? pre_f64_hint[sid] : 0;
                    last_push_i32 = ok_s ? pre_i32_hint[sid] : 0;
                } else {
                    if (ok_s) {
                        pre_written |= (uint16_t)(1u << sid);
                        if (last_push_f64) {
                            pre_f64_hint[sid] = 1;
                            pre_i32_hint[sid] = 0;
                        } else if (last_push_i32) {
                            pre_i32_hint[sid] = 1;
                            pre_f64_hint[sid] = 0;
                        }
                    }
                    if (sk_k == 1)
                        last_push_f64 = last_push_i32 = 0;
                }
            } else if ((op == OP_inc_loc || op == OP_dec_loc || op == OP_add_loc) &&
                       bc[p + 1] < 8u) {
                pre_written |= (uint16_t)(1u << bc[p + 1]);
                last_push_f64 = last_push_i32 = 0;
            } else if ((op >= OP_push_minus1 && op <= OP_push_7) || op == OP_push_i8 ||
                       op == OP_push_i16 || op == OP_push_i32) {
                last_push_i32 = 1;
                last_push_f64 = 0;
            } else if (op == OP_push_const8 || op == OP_push_const) {
                uint32_t cidx = (op == OP_push_const8) ? bc[p + 1] : get_u32(bc + p + 1);
                if (b->cpool && cidx < (uint32_t)b->cpool_count) {
                    int32_t ct = JS_VALUE_GET_TAG(b->cpool[cidx]);
                    last_push_f64 = (ct == JS_TAG_FLOAT64);
                    last_push_i32 = (ct == JS_TAG_INT);
                } else {
                    last_push_f64 = last_push_i32 = 0;
                }
            } else if (op == OP_div) {
                last_push_f64 = 1;
                last_push_i32 = 0;
            } else {
                last_push_f64 = last_push_i32 = 0;
            }
            p += (uint32_t)sz;
        }

        /* Mini abstract operand stack inside [h, e) to track slot producers & receivers.
         * Run 2 passes so loop-carried F64/I32 producers propagate across statements. */
        int8_t mini_sid[16];
        uint8_t mini_ty[16]; /* 0=unk, 1=i32, 2=f64, 3=nonnum_obj_str */
        int mini_sp = 0;
        int loop_has_f64_math = 0;
        int loop_has_bitop = 0;

        for (int scan_pass = 0; scan_pass < 2; scan_pass++) {
            mini_sp = 0;
            if (scan_pass == 1) {
                call_free = 1;
                has_any_put_field = 0;
                has_any_get_field = 0;
                has_non_replace_put = 0;
                has_arr_shape_hazard = 0;
                dom_limit = e;
                loop_has_bitop = 0;
                memset(read_cnt, 0, sizeof(read_cnt));
                memset(write_cnt, 0, sizeof(write_cnt));
                memset(has_mul_use, 0, sizeof(has_mul_use));
                memset(has_nonnum_src, 0, sizeof(has_nonnum_src));
                memset(dom_arr_use, 0, sizeof(dom_arr_use));
                memset(dom_get_len_use, 0, sizeof(dom_get_len_use));
                memset(has_put_arr_use, 0, sizeof(has_put_arr_use));
                memset(dom_obj_shape, 0, sizeof(dom_obj_shape));
                memset(obj_shape_conflict, 0, sizeof(obj_shape_conflict));
                memset(slot_put_replace, 0, sizeof(slot_put_replace));
                memset(fc_idx, 0, sizeof(fc_idx));
                memset(fc_cnt, 0, sizeof(fc_cnt));
                fc_n = 0;
            }
            for (uint32_t p = h; p < e;) {
                int op = bc[p], sz = tc_opcode_size(op);
                if (cu->pc_labels[p] >= 0 && p > h)
                    mini_sp = 0;

                int32_t bt = tc_branch_target(bc, p, op);
                if (bt > (int32_t)p && (uint32_t)bt < e && p < dom_limit)
                    dom_limit =
                        p; /* intra-loop conditional skip ends unconditional loop-body prefix */

                if ((op >= OP_call0 && op <= OP_call3) || op == OP_call || op == OP_call_method ||
                    op == OP_call_constructor || op == OP_tail_call || op == OP_tail_call_method ||
                    op == OP_apply || op == OP_object || op == OP_define_field ||
                    op == OP_define_array_el || op == OP_array_from || op == OP_append ||
                    op == OP_regexp || op == OP_fclosure || op == OP_fclosure8 || op == OP_delete ||
                    op == OP_for_in_start || op == OP_for_in_next || op == OP_for_of_start ||
                    op == OP_for_of_next || op == OP_iterator_next || op == OP_iterator_call ||
                    op == OP_iterator_close || op == OP_put_var || op == OP_put_var_init ||
                    op == OP_private_symbol || op == OP_get_private_field ||
                    op == OP_put_private_field) {
                    call_free = 0;
                    has_arr_shape_hazard = 1;
                }
                if (op == OP_get_field || op == OP_get_field2) {
                    has_any_get_field = 1;
#ifdef QJS_PROPERTY_IC
                    JSPropertyICSite *gs = tc_compile_ic_site(cu->ctx, b, bc + p);
                    if (!gs || gs->megamorphic || gs->count != 1 || gs->primary.kind != JS_IC_OWN ||
                        !gs->primary.shape) {
                        /* Getter or polymorphic site might invoke JS or miss fast own load */
                        if (!gs || gs->megamorphic || gs->primary.kind == JS_IC_GETTER ||
                            gs->primary.kind == JS_IC_GETTER_FIELD ||
                            gs->primary.kind == JS_IC_GETTER_BOOL)
                            call_free = 0;
                    }
#endif
                } else if (op == OP_put_field) {
                    has_any_put_field = 1;
                    has_arr_shape_hazard = 1;
#ifdef QJS_PROPERTY_IC
                    JSPropertyICSite *ps = tc_compile_ic_site(cu->ctx, b, bc + p);
                    if (!ps || ps->megamorphic || ps->count != 1 ||
                        ps->primary.kind != JS_IC_REPLACE || !ps->primary.shape) {
                        has_non_replace_put = 1;
                        call_free = 0;
                    }
#endif
                }

                int sk_k = 0, sk_a = 0;
                uint32_t sk_i = 0;
                if (a64_t2_decode_slot_op(bc, p, &sk_k, &sk_a, &sk_i)) {
                    uint32_t sid = sk_a ? (8u + sk_i) : sk_i;
                    int ok_s = (sk_i < 8u) && (cu->slot_ok & (1u << sid));
                    if (sk_k == 0) {
                        if (ok_s)
                            read_cnt[sid]++;
                        if (mini_sp < 15) {
                            mini_sid[mini_sp] = ok_s ? (int8_t)sid : -1;
                            mini_ty[mini_sp] =
                                (ok_s && (pre_f64_hint[sid] || has_f64_src[sid]))
                                    ? 2u
                                    : ((ok_s && (pre_i32_hint[sid] || has_i32_src[sid])) ? 1u : 0u);
                            mini_sp++;
                        }
                    } else {
                        uint8_t top_t = (mini_sp > 0) ? mini_ty[mini_sp - 1] : 0u;
                        if (sk_k == 1 && mini_sp > 0)
                            mini_sp--;
                        if (ok_s) {
                            write_cnt[sid]++;
                            if (top_t == 2u)
                                has_f64_src[sid] = 1;
                            else if (top_t == 1u)
                                has_i32_src[sid] = 1;
                            else if (top_t == 3u)
                                has_nonnum_src[sid] = 1;
                        }
                    }
                } else if (op == OP_get_loc0_loc1) {
                    for (uint32_t li = 0; li < 2u; li++) {
                        int ok_s = (cu->slot_ok & (1u << li)) != 0;
                        if (ok_s)
                            read_cnt[li]++;
                        if (mini_sp < 15) {
                            mini_sid[mini_sp] = ok_s ? (int8_t)li : -1;
                            mini_ty[mini_sp] =
                                (ok_s && (pre_f64_hint[li] || has_f64_src[li]))
                                    ? 2u
                                    : ((ok_s && (pre_i32_hint[li] || has_i32_src[li])) ? 1u : 0u);
                            mini_sp++;
                        }
                    }
                } else if (op == OP_inc_loc || op == OP_dec_loc) {
                    uint32_t lidx = bc[p + 1];
                    if (lidx < 8u && (cu->slot_ok & (1u << lidx))) {
                        read_cnt[lidx]++;
                        write_cnt[lidx]++;
                        has_i32_src[lidx] = 1;
                    }
                } else if (op == OP_add_loc) {
                    uint32_t lidx = bc[p + 1];
                    uint8_t top_t = (mini_sp > 0) ? mini_ty[--mini_sp] : 0u;
                    if (lidx < 8u && (cu->slot_ok & (1u << lidx))) {
                        read_cnt[lidx]++;
                        write_cnt[lidx]++;
                        if (top_t == 2u || pre_f64_hint[lidx])
                            has_f64_src[lidx] = 1;
                        else if (top_t == 1u)
                            has_i32_src[lidx] = 1;
                    }
                } else if ((op >= OP_push_minus1 && op <= OP_push_7) || op == OP_push_i8 ||
                           op == OP_push_i16 || op == OP_push_i32) {
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 1u;
                        mini_sp++;
                    }
                } else if (op == OP_push_const8 || op == OP_push_const) {
                    uint32_t cidx = (op == OP_push_const8) ? bc[p + 1] : get_u32(bc + p + 1);
                    uint8_t cty = 0u;
                    if (b->cpool && cidx < (uint32_t)b->cpool_count) {
                        int32_t ct = JS_VALUE_GET_TAG(b->cpool[cidx]);
                        if (ct == JS_TAG_FLOAT64) {
                            cty = 2u;
                            loop_has_f64_math = 1;
                            int found_fc = -1;
                            for (uint8_t fi = 0; fi < fc_n; fi++)
                                if (fc_idx[fi] == cidx) {
                                    found_fc = (int)fi;
                                    break;
                                }
                            if (found_fc >= 0)
                                fc_cnt[found_fc]++;
                            else if (fc_n < 8u) {
                                fc_idx[fc_n] = cidx;
                                fc_cnt[fc_n] = 1;
                                fc_n++;
                            }
                        } else if (ct == JS_TAG_INT) {
                            cty = 1u;
                        } else {
                            cty = 3u;
                        }
                    }
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = cty;
                        mini_sp++;
                    }
                } else if (op == OP_push_empty_string || op == OP_push_atom_value ||
                           op == OP_object || op == OP_push_true || op == OP_push_false ||
                           op == OP_null || op == OP_undefined) {
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 3u;
                        mini_sp++;
                    }
                } else if (op == OP_add || op == OP_sub || op == OP_mul) {
                    int8_t rs = (mini_sp > 0) ? mini_sid[mini_sp - 1] : -1;
                    int8_t ls = (mini_sp > 1) ? mini_sid[mini_sp - 2] : -1;
                    uint8_t rt = (mini_sp > 0) ? mini_ty[--mini_sp] : 0u;
                    uint8_t lt = (mini_sp > 0) ? mini_ty[--mini_sp] : 0u;
                    if (op == OP_mul) {
                        if (ls >= 0)
                            has_mul_use[ls] = 1;
                        if (rs >= 0)
                            has_mul_use[rs] = 1;
                    }
                    if (ls >= 0 && rt == 2u)
                        has_f64_src[ls] = 1;
                    if (rs >= 0 && lt == 2u)
                        has_f64_src[rs] = 1;
                    uint8_t ot = (lt == 2u || rt == 2u) ? 2u : ((lt == 1u && rt == 1u) ? 1u : 0u);
                    if (ot == 2u)
                        loop_has_f64_math = 1;
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = ot;
                        mini_sp++;
                    }
                } else if (op == OP_div) {
                    int8_t rs = (mini_sp > 0) ? mini_sid[mini_sp - 1] : -1;
                    int8_t ls = (mini_sp > 1) ? mini_sid[mini_sp - 2] : -1;
                    if (ls >= 0)
                        has_mul_use[ls] = 1;
                    if (rs >= 0)
                        has_mul_use[rs] = 1;
                    if (mini_sp >= 2)
                        mini_sp -= 2;
                    else
                        mini_sp = 0;
                    loop_has_f64_math = 1;
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 2u;
                        mini_sp++;
                    }
                } else if (op == OP_and || op == OP_or || op == OP_xor || op == OP_shl ||
                           op == OP_sar) {
                    loop_has_bitop = 1;
                    int8_t rs = (mini_sp > 0) ? mini_sid[mini_sp - 1] : -1;
                    int8_t ls = (mini_sp > 1) ? mini_sid[mini_sp - 2] : -1;
                    if (rs >= 0 && write_cnt[rs] == 0)
                        has_i32_src[rs] = 1;
                    if (ls >= 0 && write_cnt[ls] == 0)
                        has_i32_src[ls] = 1;
                    if (mini_sp >= 2)
                        mini_sp -= 2;
                    else
                        mini_sp = 0;
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 1u;
                        mini_sp++;
                    }
                } else if (op >= OP_lt && op <= OP_gte) {
                    int8_t rs = (mini_sp > 0) ? mini_sid[mini_sp - 1] : -1;
                    int8_t ls = (mini_sp > 1) ? mini_sid[mini_sp - 2] : -1;
                    uint8_t rt = (mini_sp > 0) ? mini_ty[mini_sp - 1] : 0u;
                    uint8_t lt = (mini_sp > 1) ? mini_ty[mini_sp - 2] : 0u;
                    if (ls >= 0 && rs >= 0) {
                        if (has_i32_src[ls] && !pre_f64_hint[rs] && !has_f64_src[rs])
                            has_i32_src[rs] = 1;
                        if (has_i32_src[rs] && !pre_f64_hint[ls] && !has_f64_src[ls])
                            has_i32_src[ls] = 1;
                    } else if (ls >= 0 && rt == 1u && !pre_f64_hint[ls] && !has_f64_src[ls]) {
                        has_i32_src[ls] = 1;
                    } else if (rs >= 0 && lt == 1u && !pre_f64_hint[rs] && !has_f64_src[rs]) {
                        has_i32_src[rs] = 1;
                    }
                    if (mini_sp >= 2)
                        mini_sp -= 2;
                    else
                        mini_sp = 0;
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 3u;
                        mini_sp++;
                    }
                } else if (op == OP_get_length) {
                    int8_t asid = (mini_sp > 0) ? mini_sid[--mini_sp] : -1;
                    if (asid >= 0) {
                        dom_get_len_use[asid] = 1;
                        if (p < dom_limit)
                            dom_arr_use[asid] = 1;
                    }
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 1u;
                        mini_sp++;
                    }
                } else if (op == OP_get_array_el) {
                    int8_t isid = (mini_sp > 0) ? mini_sid[mini_sp - 1] : -1;
                    int8_t asid = (mini_sp > 1) ? mini_sid[mini_sp - 2] : -1;
                    if (isid >= 0 && !has_f64_src[isid])
                        has_i32_src[isid] = 1;
                    if (asid >= 0 && p < dom_limit)
                        dom_arr_use[asid] = 1;
                    if (mini_sp >= 2)
                        mini_sp -= 2;
                    else
                        mini_sp = 0;
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 0u;
                        mini_sp++;
                    }
                } else if (op == OP_put_array_el) {
                    int8_t isid = (mini_sp > 1) ? mini_sid[mini_sp - 2] : -1;
                    int8_t asid = (mini_sp > 2) ? mini_sid[mini_sp - 3] : -1;
                    if (isid >= 0 && !has_f64_src[isid])
                        has_i32_src[isid] = 1;
                    if (asid >= 0) {
                        has_put_arr_use[asid] = 1;
                        if (p < dom_limit)
                            dom_arr_use[asid] = 1;
                    }
                    if (mini_sp >= 3)
                        mini_sp -= 3;
                    else
                        mini_sp = 0;
                }
#ifdef QJS_PROPERTY_IC
                else if (op == OP_get_field) {
                    int8_t osid = (mini_sp > 0) ? mini_sid[--mini_sp] : -1;
                    JSPropertyICSite *gs = tc_compile_ic_site(cu->ctx, b, bc + p);
                    if (osid >= 0 && gs && !gs->megamorphic && gs->count == 1 &&
                        gs->primary.kind == JS_IC_OWN && gs->primary.shape) {
                        if (p < dom_limit && !dom_obj_shape[osid])
                            dom_obj_shape[osid] = gs->primary.shape;
                        else if (dom_obj_shape[osid] && dom_obj_shape[osid] != gs->primary.shape)
                            obj_shape_conflict[osid] = 1;
                    }
                    if (mini_sp < 15) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 0u;
                        mini_sp++;
                    }
                } else if (op == OP_put_field) {
                    int8_t osid = (mini_sp > 1) ? mini_sid[mini_sp - 2] : -1;
                    JSPropertyICSite *ps = tc_compile_ic_site(cu->ctx, b, bc + p);
                    if (osid >= 0 && ps && !ps->megamorphic && ps->count == 1 &&
                        ps->primary.kind == JS_IC_REPLACE && ps->primary.shape) {
                        slot_put_replace[osid] = 1;
                        if (p < dom_limit && !dom_obj_shape[osid])
                            dom_obj_shape[osid] = ps->primary.shape;
                        else if (dom_obj_shape[osid] && dom_obj_shape[osid] != ps->primary.shape)
                            obj_shape_conflict[osid] = 1;
                    }
                    if (mini_sp >= 2)
                        mini_sp -= 2;
                    else
                        mini_sp = 0;
                }
#endif
                else if (op == OP_dup) {
                    if (mini_sp >= 1 && mini_sp < 15) {
                        mini_sid[mini_sp] = mini_sid[mini_sp - 1];
                        mini_ty[mini_sp] = mini_ty[mini_sp - 1];
                        mini_sp++;
                    } else {
                        mini_sp = 0;
                    }
                } else if (op == OP_insert2) {
                    if (mini_sp >= 2 && mini_sp < 15) {
                        int8_t ts = mini_sid[mini_sp - 1];
                        uint8_t tt = mini_ty[mini_sp - 1];
                        mini_sid[mini_sp] = mini_sid[mini_sp - 1];
                        mini_ty[mini_sp] = mini_ty[mini_sp - 1];
                        mini_sid[mini_sp - 1] = mini_sid[mini_sp - 2];
                        mini_ty[mini_sp - 1] = mini_ty[mini_sp - 2];
                        mini_sid[mini_sp - 2] = ts;
                        mini_ty[mini_sp - 2] = tt;
                        mini_sp++;
                    } else {
                        mini_sp = 0;
                    }
                } else if (op == OP_insert3) {
                    if (mini_sp >= 3 && mini_sp < 15) {
                        int8_t ts = mini_sid[mini_sp - 1];
                        uint8_t tt = mini_ty[mini_sp - 1];
                        mini_sid[mini_sp] = mini_sid[mini_sp - 1];
                        mini_ty[mini_sp] = mini_ty[mini_sp - 1];
                        mini_sid[mini_sp - 1] = mini_sid[mini_sp - 2];
                        mini_ty[mini_sp - 1] = mini_ty[mini_sp - 2];
                        mini_sid[mini_sp - 2] = mini_sid[mini_sp - 3];
                        mini_ty[mini_sp - 2] = mini_ty[mini_sp - 3];
                        mini_sid[mini_sp - 3] = ts;
                        mini_ty[mini_sp - 3] = tt;
                        mini_sp++;
                    } else {
                        mini_sp = 0;
                    }
                } else {
                    int npop = 0, npush = 0;
                    a64_t2_opcode_npop_npush(bc, p, op, &npop, &npush);
                    mini_sp = (mini_sp >= npop) ? (mini_sp - npop) : 0;
                    for (int k = 0; k < npush && mini_sp < 15; k++) {
                        mini_sid[mini_sp] = -1;
                        mini_ty[mini_sp] = 0u;
                        mini_sp++;
                    }
                }
                p += (uint32_t)sz;
            }
        }
        /* Classify candidate slots for this loop by weighted hotness */
        A64T2LoopPlan lp;
        memset(&lp, 0, sizeof(lp));
        lp.hdr_pc = h;
        lp.end_pc = e;
        lp.call_free = (uint8_t)call_free;
        lp.pure_f64_arr =
            (uint8_t)(call_free && !has_any_put_field && !has_any_get_field && loop_has_f64_math);
        lp.pure_i32_arr = (uint8_t)(call_free && !has_any_put_field && !has_any_get_field &&
                                    !loop_has_f64_math && loop_has_bitop);
        for (int s = 0; s < 16; s++)
            lp.sid_to_pin[s] = -1;

        uint8_t cand_kind[16] = {0};
        uint32_t cand_score[16] = {0};
        for (int s = 0; s < 16; s++) {
            if (!(cu->slot_ok & (1u << s)))
                continue;
            if (s < 8 && !(pre_written & (1u << s)))
                continue; /* Uninitialized local at loop header would always fail pin guard */
            uint32_t total_ops = (uint32_t)read_cnt[s] + (uint32_t)write_cnt[s] * 2u;
            if (total_ops == 0)
                continue;
            if (has_nonnum_src[s])
                continue;

            if (write_cnt[s] == 0 && call_free && !has_arr_shape_hazard && dom_arr_use[s] &&
                !dom_obj_shape[s]) {
                cand_kind[s] = A64_PIN_OBJ;
                cand_score[s] = total_ops * 10u + 5u;
            } else if (write_cnt[s] == 0 && call_free && !has_non_replace_put &&
                       dom_obj_shape[s] != NULL && !obj_shape_conflict[s] && !dom_arr_use[s]) {
                cand_kind[s] = A64_PIN_OBJ;
                cand_score[s] = total_ops * 10u + 4u;
            } else if ((has_f64_src[s] || (pre_f64_hint[s] && !has_i32_src[s]) ||
                        (loop_has_f64_math && write_cnt[s] == 0 && has_mul_use[s] &&
                         !has_i32_src[s])) &&
                       !dom_arr_use[s] && !dom_obj_shape[s]) {
                cand_kind[s] = A64_PIN_F64;
                cand_score[s] = total_ops * 12u;
            } else if ((has_i32_src[s] || pre_i32_hint[s]) && !has_f64_src[s] && !dom_arr_use[s] &&
                       !dom_obj_shape[s]) {
                cand_kind[s] = A64_PIN_I32;
                cand_score[s] = total_ops * 12u + (write_cnt[s] > 0 ? 8u : 0u);
            }
        }

        /* Allocate up to 4 GPRs (X24, X26, X27, X28) for PIN_I32 & PIN_OBJ, and up to 8 FPRs (D8..D15) for PIN_F64 */
        uint8_t n_gpr = 0, n_fpr = 0;
        uint16_t picked = 0;
        while (lp.nslots < A64_T2_MAX_PIN_SLOTS) {
            int best_s = -1;
            uint32_t best_sc = 0;
            for (int s = 0; s < 16; s++) {
                if ((picked & (1u << s)) || cand_kind[s] == A64_PIN_NONE)
                    continue;
                if (cand_kind[s] == A64_PIN_F64) {
                    if (n_fpr >= 8u)
                        continue;
                } else {
                    if (n_gpr >= 4u)
                        continue;
                }
                if (cand_score[s] > best_sc) {
                    best_sc = cand_score[s];
                    best_s = s;
                }
            }
            if (best_s < 0)
                break;
            picked |= (uint16_t)(1u << best_s);
            A64T2PinSlot *ps = &lp.slots[lp.nslots];
            ps->sid = (uint8_t)best_s;
            ps->is_arg = (uint8_t)(best_s >= 8 ? 1 : 0);
            ps->idx = (uint16_t)(best_s >= 8 ? (best_s - 8) : best_s);
            ps->kind = cand_kind[best_s];
            ps->is_dirty = (uint8_t)(write_cnt[best_s] > 0);
            ps->write_through = (uint8_t)(!call_free && ps->is_dirty);
            if (ps->kind == A64_PIN_F64) {
                ps->reg = a64_t2_pin_fprs[n_fpr++];
            } else {
                ps->reg = a64_t2_pin_gprs[n_gpr++];
                if (ps->kind == A64_PIN_OBJ) {
                    if (dom_arr_use[best_s]) {
                        int ta_len_ok = (cu->jrt && tjit_ta_proto_intact(cu->ctx, cu->jrt));
                        ps->hoist_fast_arr = lp.pure_i32_arr
                                                 ? 0u
                                                 : ((dom_get_len_use[best_s] && !ta_len_ok)
                                                        ? 1u
                                                        : (has_put_arr_use[best_s] ? 3u : 2u));
                        ps->hoist_chk_ta_len =
                            (uint8_t)(dom_get_len_use[best_s] && ps->hoist_fast_arr >= 2u);
                        if (ps->hoist_chk_ta_len) {
                            lp.ta_epoch_ptr = &cu->ctx->rt->property_ic_epoch;
                            lp.ta_proto_epoch = cu->jrt->ta_proto_epoch;
                        }
                    } else if (dom_obj_shape[best_s]) {
                        ps->hoist_shape = dom_obj_shape[best_s];
                        ps->hoist_chk_proto = slot_put_replace[best_s];
                    }
                }
            }
            lp.sid_to_pin[best_s] = (int8_t)lp.nslots;
            lp.nslots++;
        }

        /* LICM-2: Hoist top Float64 constant-pool values into remaining free D8..D15 registers! */
        for (uint8_t fi = 0; fi < fc_n && n_fpr < 8u && lp.nfconsts < A64_T2_MAX_FCONST; fi++) {
            int best_f = -1;
            uint16_t best_fc = 0;
            for (uint8_t fj = 0; fj < fc_n; fj++) {
                if (fc_cnt[fj] > best_fc) {
                    best_fc = fc_cnt[fj];
                    best_f = (int)fj;
                }
            }
            if (best_f < 0)
                break;
            uint32_t cidx = fc_idx[best_f];
            fc_cnt[best_f] = 0;
            A64T2HoistFConst *hf = &lp.fconsts[lp.nfconsts++];
            hf->cidx = cidx;
            hf->fpr = a64_t2_pin_fprs[n_fpr++];
            hf->bits = b->cpool[cidx].u.uint64;
        }

        if (lp.nslots > 0 || lp.nfconsts > 0) {
            if (cu->pc_labels[h] < 0)
                cu->pc_labels[h] = tb_new_label(c);
            if (e < bc_len) {
                if (cu->pc_labels[e] < 0)
                    cu->pc_labels[e] = tb_new_label(c);
                cu->boundaries[e >> 3] |= (uint8_t)(1u << (e & 7u));
            }
            lp.orig_hdr_lbl = cu->pc_labels[h];
            lp.inner_hdr_lbl = tb_new_label(c);
            cu->loops[cu->loop_cnt++] = lp;
        }
    }

    free(reached);
    free(stk_kt);

    a64_prescan_objlit_sites(bc, bc_len, cu->boundaries, &cu->obj_plans, &cu->obj_sites,
                             &cu->obj_plan_cnt);
    cu->sw_visited = (uint8_t *)calloc(bc_len ? bc_len : 1u, 1);
    for (uint32_t p0 = 0; p0 < bc_len;) {
        int op0 = bc[p0], sz0 = tc_opcode_size(op0);
        if (sz0 <= 0 || p0 + (uint32_t)sz0 > bc_len)
            break;
        if ((op0 >= OP_call0 && op0 <= OP_call3) || op0 == OP_call || op0 == OP_call_method ||
            op0 == OP_tail_call || op0 == OP_tail_call_method || op0 == OP_get_field2)
            cu->has_inline_sites = 1;
        p0 += (uint32_t)sz0;
    }

    cu->exit_return_lbl = tb_new_label(c);
    cu->exit_return_clean_lbl = tb_new_label(c);
    cu->exit_exception_lbl = tb_new_label(c);
    cu->jc = (TJitCode *)calloc(1, sizeof(TJitCode));
    return cu->jc != NULL && cu->sw_visited != NULL;
}

/* ============================================================================
 * Virtual Stack, Loop Write-Back & Cold/Deopt Stub Helpers
 * ============================================================================ */

static void a64_t2_release_vslot_reg(A64T2Ctx *cu, const A64T2VSlot *v)
{
    if (v->kind == A64_VS_TMP_I32 || v->kind == A64_VS_TMP_BOOL) {
        for (uint8_t i = 0; i < 6u; i++)
            if (a64_t2_tmp_gprs[i] == v->reg)
                cu->used_gpr_mask &= (uint8_t)~(1u << i);
    } else if (v->kind == A64_VS_TMP_F64) {
        for (uint8_t i = 0; i < 6u; i++)
            if (a64_t2_tmp_fprs[i] == v->reg)
                cu->used_fpr_mask &= (uint8_t)~(1u << i);
    }
}

/* Materialize a single A64T2VSlot onto physical operand stack [X21] and advance X21 += 16.
 * Clobbers ONLY instruction-local scratches X8, X9, X10! */
static void a64_t2_emit_materialize_vslot(TJitBuf *c, const A64T2VSlot *v, uint8_t cur_sound_kt)
{
    switch (v->kind) {
    case A64_VS_IMM_I32:
        if (v->imm32 == 0) {
            a64_stp_jsval(c, A64_XZR, A64_XZR, A64_TJIT_SP, 0);
        } else {
            a64_mov_ri32(c, A64_X8, v->imm32);
            a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, 0);
        }
        break;
    case A64_VS_IMM_TAG: {
        int u_r = A64_XZR;
        if (v->u64 != 0) {
            a64_mov_ri64(c, A64_X8, v->u64);
            u_r = A64_X8;
        }
        if (v->tag == 0) {
            a64_stp_jsval(c, u_r, A64_XZR, A64_TJIT_SP, 0);
        } else {
            a64_mov_ri64(c, A64_X9, (uint64_t)(int64_t)v->tag);
            a64_stp_jsval(c, u_r, A64_X9, A64_TJIT_SP, 0);
        }
        break;
    }
    case A64_VS_IMM_F64:
        a64_mov_ri64(c, A64_X8, v->u64);
        a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    case A64_VS_PIN_I32:
    case A64_VS_TMP_I32:
        a64_mov_rr(c, 0, A64_X8, v->reg);
        a64_stp_jsval(c, A64_X8, A64_XZR, A64_TJIT_SP, 0);
        break;
    case A64_VS_TMP_BOOL:
        a64_mov_rr(c, 0, A64_X8, v->reg);
        a64_mov_ri64(c, A64_X9, JS_TAG_BOOL);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    case A64_VS_PIN_F64:
    case A64_VS_TMP_F64:
        a64_fmov_xd(c, A64_X8, v->reg);
        a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    case A64_VS_PIN_OBJ:
        a64_ldr32(c, A64_X8, v->reg, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X8, A64_X8, 1);
        a64_str32(c, A64_X8, v->reg, A64_QJS_REF_COUNT_OFF);
        a64_mov_ri64(c, A64_X9, (uint64_t)(int64_t)JS_TAG_OBJECT);
        a64_stp_jsval(c, v->reg, A64_X9, A64_TJIT_SP, 0);
        break;
    case A64_VS_BORROW: {
        int breg = v->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        a64_ldp_jsval(c, A64_X8, A64_X9, breg, (int32_t)(v->idx * 16u));
        if (!a64_t2_kt_is_nonref(cur_sound_kt))
            a64_emit_jsval_dup_inline(c, A64_X8, A64_X9, A64_X10);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    }
    case A64_VS_BORROW_THIS: {
        a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_ST, (int32_t)offsetof(TJitState, this_obj));
        a64_emit_jsval_dup_inline(c, A64_X8, A64_X9, A64_X10);
        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, 0);
        break;
    }
    }
    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
}

static void a64_t2_flush_vs_bottom(A64T2Ctx *cu, uint32_t pos)
{
    if (cu->vs_depth == 0)
        return;
    A64T2VSlot bot = cu->vs[0];
    uint8_t skt = (bot.sid < 16u) ? cu->sound_kt[(size_t)pos * 16u + bot.sid] : A64_KT_BOT;
    a64_t2_emit_materialize_vslot(&cu->code, &bot, skt);
    a64_t2_release_vslot_reg(cu, &bot);
    for (uint8_t i = 1; i < cu->vs_depth; i++)
        cu->vs[i - 1] = cu->vs[i];
    cu->vs_depth--;
}

static void a64_t2_flush_vs(A64T2Ctx *cu, uint32_t pos)
{
    while (cu->vs_depth > 0)
        a64_t2_flush_vs_bottom(cu, pos);
}

static void a64_t2_prepare_push(A64T2Ctx *cu, uint32_t pos)
{
    if (cu->vs_depth >= A64_T2_VS_MAX)
        a64_t2_flush_vs_bottom(cu, pos);
}

static uint8_t a64_t2_alloc_tmp_gpr(A64T2Ctx *cu, uint32_t pos)
{
    for (;;) {
        for (uint8_t i = 0; i < 6u; i++) {
            if (!(cu->used_gpr_mask & (1u << i))) {
                cu->used_gpr_mask |= (uint8_t)(1u << i);
                return a64_t2_tmp_gprs[i];
            }
        }
        a64_t2_flush_vs_bottom(cu, pos);
    }
}

static uint8_t a64_t2_alloc_tmp_fpr(A64T2Ctx *cu, uint32_t pos)
{
    for (;;) {
        for (uint8_t i = 0; i < 6u; i++) {
            if (!(cu->used_fpr_mask & (1u << i))) {
                cu->used_fpr_mask |= (uint8_t)(1u << i);
                return a64_t2_tmp_fprs[i];
            }
        }
        a64_t2_flush_vs_bottom(cu, pos);
    }
}

/* Detach any VStack references to (is_arg, idx) before that slot is mutated! */
static void a64_t2_detach_slot(A64T2Ctx *cu, uint32_t pos, int is_arg, uint32_t idx)
{
    TJitBuf *c = &cu->code;
    uint8_t k = 0;
    while (k < cu->vs_depth) {
        A64T2VSlot *v = &cu->vs[k];
        if (v->kind == A64_VS_PIN_I32 && v->is_arg == (uint8_t)is_arg && v->idx == idx) {
            if ((cu->used_gpr_mask & 0x3Fu) == 0x3Fu) {
                a64_t2_flush_vs(cu, pos);
                return;
            }
            uint8_t tr = a64_t2_alloc_tmp_gpr(cu, pos);
            a64_mov_rr(c, 0, tr, v->reg);
            v->kind = A64_VS_TMP_I32;
            v->reg = tr;
            v->sid = 0xFFu;
        } else if (v->kind == A64_VS_PIN_F64 && v->is_arg == (uint8_t)is_arg && v->idx == idx) {
            if ((cu->used_fpr_mask & 0x3Fu) == 0x3Fu) {
                a64_t2_flush_vs(cu, pos);
                return;
            }
            uint8_t td = a64_t2_alloc_tmp_fpr(cu, pos);
            a64_fmov_dd(c, td, v->reg);
            v->kind = A64_VS_TMP_F64;
            v->reg = td;
            v->sid = 0xFFu;
        } else if ((v->kind == A64_VS_BORROW || v->kind == A64_VS_PIN_OBJ) &&
                   v->is_arg == (uint8_t)is_arg && v->idx == idx) {
            while (cu->vs_depth > k) {
                /* Flush from bottom through k so old slot value is dup'd onto [X21] before overwrite */
                a64_t2_flush_vs_bottom(cu, pos);
                if (k == 0)
                    break;
                k--;
            }
            k = 0;
            continue;
        }
        k++;
    }
}

static inline int a64_has_jscvt(void)
{
#if defined(__APPLE__)
    return 1;
#elif defined(__linux__) || defined(__ANDROID__)
    extern unsigned long getauxval(unsigned long);
    static int cached = -1;
    int v = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (unlikely(v < 0)) {
        v = ((getauxval(16UL) & (1UL << 13)) != 0UL) ? 1 : 0;
        __atomic_store_n(&cached, v, __ATOMIC_RELAXED);
    }
    return v;
#else
    return 0;
#endif
}

static void a64_t2_push_imm_i32(A64T2Ctx *cu, uint32_t pos, int32_t val)
{
    a64_t2_prepare_push(cu, pos);
    A64T2VSlot *v = &cu->vs[cu->vs_depth++];
    memset(v, 0, sizeof(*v));
    v->kind = A64_VS_IMM_I32;
    v->sid = 0xFFu;
    v->imm32 = val;
}

static void a64_t2_push_imm_tag(A64T2Ctx *cu, uint32_t pos, int32_t tag, uint64_t u64)
{
    a64_t2_prepare_push(cu, pos);
    A64T2VSlot *v = &cu->vs[cu->vs_depth++];
    memset(v, 0, sizeof(*v));
    v->kind = (tag == JS_TAG_FLOAT64) ? A64_VS_IMM_F64 : A64_VS_IMM_TAG;
    v->sid = 0xFFu;
    v->tag = tag;
    v->u64 = u64;
}

static void a64_t2_push_tmp(A64T2Ctx *cu, uint32_t pos, uint8_t kind, uint8_t reg)
{
    a64_t2_prepare_push(cu, pos);
    A64T2VSlot *v = &cu->vs[cu->vs_depth++];
    memset(v, 0, sizeof(*v));
    v->kind = kind;
    v->reg = reg;
    v->sid = 0xFFu;
}

static const A64T2PinSlot *a64_t2_find_pin(const A64T2Ctx *cu, int is_arg, uint32_t idx)
{
    if (cu->cur_lp1 == 0)
        return NULL;
    if (idx >= 8u)
        return NULL;
    uint32_t sid = is_arg ? (8u + idx) : idx;
    const A64T2LoopPlan *lp = &cu->loops[cu->cur_lp1 - 1u];
    int8_t pi = lp->sid_to_pin[sid];
    return (pi >= 0) ? &lp->slots[(uint8_t)pi] : NULL;
}

/* Emit dirty pinned register write-backs for loop `lp` into var_buf/arg_buf (clobbers X8, X9) */
static void a64_t2_emit_loop_writeback(TJitBuf *c, const A64T2LoopPlan *lp)
{
    for (uint8_t i = 0; i < lp->nslots; i++) {
        const A64T2PinSlot *ps = &lp->slots[i];
        if (!ps->is_dirty || ps->write_through)
            continue;
        int breg = ps->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        int32_t disp = (int32_t)(ps->idx * 16u);
        if (ps->kind == A64_PIN_I32) {
            a64_mov_rr(c, 0, A64_X8, ps->reg);
            a64_stp_jsval(c, A64_X8, A64_XZR, breg, disp);
        } else if (ps->kind == A64_PIN_F64) {
            a64_fmov_xd(c, A64_X8, ps->reg);
            a64_mov_ri64(c, A64_X9, JS_TAG_FLOAT64);
            a64_stp_jsval(c, A64_X8, A64_X9, breg, disp);
        }
    }
}

/* Emit loop preheader / cold-resume checks & register reloads, jumping to `fail_lbl` if invalidated */
static void a64_t2_emit_loop_preload_and_guards(TJitBuf *c, const A64T2LoopPlan *lp,
                                                int32_t fail_lbl)
{
    size_t exo_o = tjit_bf_layout()->obj_exotic_off;
    uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
    size_t pr_o = tjit_bf_layout()->obj_proto_off;
    uint8_t pr_m = tjit_bf_layout()->obj_proto_mask;
    size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;

    for (uint8_t i = 0; i < lp->nslots; i++) {
        const A64T2PinSlot *ps = &lp->slots[i];
        int breg = ps->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        int32_t disp = (int32_t)(ps->idx * 16u);
        if (ps->kind == A64_PIN_I32) {
            int32_t i32_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, breg, disp);
            a64_mov_rr(c, 0, ps->reg, A64_X8);
            a64_cbz_lbl(c, 0, A64_X9, i32_ok);
            a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
            a64_fmov_dx(c, A64_D0, A64_X8);
            a64_fcvtzs_xd32(c, A64_X10, A64_D0);
            a64_scvtf_dx32(c, A64_D1, A64_X10);
            a64_fcmp_dd(c, A64_D0, A64_D1);
            a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
            a64_mov_rr(c, 0, ps->reg, A64_X10);
            a64_cbnz_lbl(c, 0, A64_X10, i32_ok);
            a64_cbnz_lbl(c, 1, A64_X8, fail_lbl); /* Reject -0.0 (0x8000000000000000) */
            tb_bind_label(c, i32_ok);
        } else if (ps->kind == A64_PIN_F64) {
            int32_t is_f64 = tb_new_label(c);
            int32_t f64_ok = tb_new_label(c);
            a64_ldp_jsval(c, A64_X8, A64_X9, breg, disp);
            a64_cmp_ri(c, 0, A64_X9, JS_TAG_FLOAT64);
            a64_b_cond_lbl(c, A64_CC_EQ, is_f64);
            a64_cbnz_lbl(c, 0, A64_X9, fail_lbl);
            a64_scvtf_dx32(c, ps->reg, A64_X8);
            a64_b_lbl(c, f64_ok);
            tb_bind_label(c, is_f64);
            a64_fmov_dx(c, ps->reg, A64_X8);
            tb_bind_label(c, f64_ok);
        } else if (ps->kind == A64_PIN_OBJ) {
            a64_ldp_jsval(c, ps->reg, A64_X9, breg, disp);
            a64_cmn_ri(c, 0, A64_X9, 1); /* JS_TAG_OBJECT == -1 */
            a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
            if (ps->hoist_shape) {
                a64_ldrb(c, A64_X10, ps->reg, (int64_t)exo_o);
                a64_mov_ri32(c, A64_X11, exo_m);
                a64_tst_rr(c, 0, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                if (ps->hoist_chk_proto) {
                    a64_ldrb(c, A64_X10, ps->reg, (int64_t)pr_o);
                    a64_mov_ri32(c, A64_X11, pr_m);
                    a64_tst_rr(c, 0, A64_X10, A64_X11);
                    a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                }
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, shape));
                a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)ps->hoist_shape);
                a64_cmp_rr(c, 1, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
            } else if (ps->hoist_fast_arr) {
                int32_t try_ta_hdr = (ps->hoist_fast_arr >= 2u) ? tb_new_label(c) : fail_lbl;
                int32_t arr_hdr_ok = tb_new_label(c);
                a64_ldrh(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X10, JS_CLASS_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, try_ta_hdr);
                a64_ldrb(c, A64_X10, ps->reg, (int64_t)fa_o);
                a64_mov_ri32(c, A64_X11, fa_m);
                a64_tst_rr(c, 0, A64_X10, A64_X11);
                a64_b_cond_lbl(c, A64_CC_EQ, fail_lbl);
                a64_ldr64(c, A64_X10, ps->reg, (int64_t)offsetof(JSObject, prop));
                a64_ldp_jsval(c, A64_X11, A64_X12, A64_X10, 0);
                a64_cbnz_lbl(c, 0, A64_X12, fail_lbl);
                a64_ldr32(c, A64_X13, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
                a64_cmp_rr(c, 0, A64_X11, A64_X13);
                a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                if (ps->hoist_fast_arr >= 2u) {
                    int32_t ta_cls_ok = tb_new_label(c);
                    a64_b_lbl(c, arr_hdr_ok);
                    tb_bind_label(c, try_ta_hdr);
                    a64_sub_ri(c, 0, A64_X14, A64_X10, JS_CLASS_UINT8C_ARRAY);
                    a64_cmp_ri(c, 0, A64_X14, JS_CLASS_UINT32_ARRAY - JS_CLASS_UINT8C_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_LS, ta_cls_ok);
                    a64_cmp_ri(c, 0, A64_X10, JS_CLASS_FLOAT32_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_EQ, ta_cls_ok);
                    a64_cmp_ri(c, 0, A64_X10, JS_CLASS_FLOAT64_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                    tb_bind_label(c, ta_cls_ok);
                    if (ps->hoist_chk_ta_len) {
                        a64_ldr64(c, A64_X12, ps->reg, (int64_t)offsetof(JSObject, shape));
                        a64_cbz_lbl(c, 1, A64_X12, fail_lbl);
                        a64_ldr32(c, A64_X13, A64_X12, (int64_t)offsetof(JSShape, prop_count));
                        a64_cbnz_lbl(c, 0, A64_X13, fail_lbl);
                        a64_mov_ri64(c, A64_X13, (uint64_t)(uintptr_t)lp->ta_epoch_ptr);
                        a64_ldr64(c, A64_X13, A64_X13, 0);
                        a64_mov_ri64(c, A64_X14, lp->ta_proto_epoch);
                        a64_cmp_rr(c, 1, A64_X13, A64_X14);
                        a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                        a64_ldr64(c, A64_X13, A64_TJIT_CTX,
                                  (int64_t)offsetof(JSContext, class_proto));
                        a64_add_ext64(c, A64_X13, A64_X13, A64_X10, 4);
                        a64_ldr64(c, A64_X13, A64_X13, 0);
                        a64_cbz_lbl(c, 1, A64_X13, fail_lbl);
                        a64_ldr64(c, A64_X14, A64_X12, (int64_t)offsetof(JSShape, proto));
                        a64_cmp_rr(c, 1, A64_X13, A64_X14);
                        a64_b_cond_lbl(c, A64_CC_NE, fail_lbl);
                        a64_ldr32(c, A64_X13, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
                        a64_cmp_ri(c, 0, A64_X13, 0);
                        a64_b_cond_lbl(c, A64_CC_LT, fail_lbl);
                    }
                    a64_ldr64(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, u.typed_array));
                    a64_cbz_lbl(c, 1, A64_X11, fail_lbl);
                    a64_ldrb(c, A64_X12, A64_X11, (int64_t)offsetof(JSTypedArray, track_rab));
                    a64_cbnz_lbl(c, 0, A64_X12, fail_lbl);
                    if (ps->hoist_fast_arr == 3u || ps->hoist_chk_ta_len) {
                        a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSTypedArray, buffer));
                        a64_ldr64(c, A64_X11, A64_X11, (int64_t)offsetof(JSObject, u.array_buffer));
                        if (ps->hoist_fast_arr == 3u) {
                            a64_ldrb(c, A64_X12, A64_X11,
                                     (int64_t)offsetof(JSArrayBuffer, immutable));
                            a64_cbnz_lbl(c, 0, A64_X12, fail_lbl);
                        }
                        if (ps->hoist_chk_ta_len) {
                            a64_ldrb(c, A64_X12, A64_X11,
                                     (int64_t)offsetof(JSArrayBuffer, detached));
                            a64_cbnz_lbl(c, 0, A64_X12, fail_lbl);
                            a64_ldr32(c, A64_X12, A64_X11,
                                      (int64_t)offsetof(JSArrayBuffer, max_byte_length));
                            a64_cmp_ri(c, 0, A64_X12, 0);
                            a64_b_cond_lbl(c, A64_CC_GE, fail_lbl);
                        }
                    }
                    tb_bind_label(c, arr_hdr_ok);
                }
            }
        }
    }
    for (uint8_t fi = 0; fi < lp->nfconsts; fi++) {
        a64_mov_ri64(c, A64_X8, lp->fconsts[fi].bits);
        a64_fmov_dx(c, lp->fconsts[fi].fpr, A64_X8);
    }
}

static int32_t a64_t2_get_branch_target_lbl(A64T2Ctx *cu, uint32_t tgt_pc)
{
    if (cu->cur_lp1 == 0)
        return cu->pc_labels[tgt_pc];
    uint8_t li = cu->cur_lp1 - 1u;
    const A64T2LoopPlan *lp = &cu->loops[li];
    if (tgt_pc == lp->hdr_pc)
        return lp->inner_hdr_lbl;
    if (tgt_pc > lp->hdr_pc && tgt_pc < lp->end_pc)
        return cu->pc_labels[tgt_pc];

    /* Out-of-loop jump: route through per-(li, tgt_pc) exit write-back shim if any slot is dirty */
    int any_dirty = 0;
    for (uint8_t i = 0; i < lp->nslots; i++)
        if (lp->slots[i].is_dirty && !lp->slots[i].write_through)
            any_dirty = 1;
    if (!any_dirty)
        return cu->pc_labels[tgt_pc];

    for (uint32_t si = 0; si < cu->exit_shim_cnt; si++) {
        if (cu->exit_shims[si].lp_idx == li && cu->exit_shims[si].tgt_pc == tgt_pc)
            return cu->exit_shims[si].shim_lbl;
    }
    if (cu->exit_shim_cnt >= cu->exit_shim_cap) {
        uint32_t ncap = cu->exit_shim_cap ? cu->exit_shim_cap * 2u : 16u;
        A64T2ExitShim *ns = (A64T2ExitShim *)realloc(cu->exit_shims, ncap * sizeof(A64T2ExitShim));
        if (!ns) {
            cu->code.oom = 1;
            return cu->pc_labels[tgt_pc];
        }
        cu->exit_shims = ns;
        cu->exit_shim_cap = ncap;
    }
    int32_t sl = tb_new_label(&cu->code);
    A64T2ExitShim *es = &cu->exit_shims[cu->exit_shim_cnt++];
    es->lp_idx = li;
    es->tgt_pc = tgt_pc;
    es->shim_lbl = sl;
    return sl;
}

static int32_t a64_t2_add_cold(A64T2Ctx *cu, uint8_t kind, uint32_t pc_off, uint32_t resume_pc_off,
                               int32_t resume_lbl, void *fn_ptr, uint32_t arg1, uint32_t arg2,
                               void *ptr_arg)
{
    if (cu->code.oom)
        return -1;
    if (cu->stub_cnt >= cu->stub_cap) {
        uint32_t ncap = cu->stub_cap ? cu->stub_cap * 2u : 64u;
        A64T2ColdStub *ns = (A64T2ColdStub *)realloc(cu->stubs, ncap * sizeof(A64T2ColdStub));
        if (!ns) {
            cu->code.oom = 1;
            return -1;
        }
        cu->stubs = ns;
        cu->stub_cap = ncap;
    }
    int32_t sl = tb_new_label(&cu->code);
    A64T2ColdStub *s = &cu->stubs[cu->stub_cnt++];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->active_lp1 = cu->cur_lp1;
    s->stub_lbl = sl;
    s->resume_lbl = resume_lbl;
    s->branch_lbl = -1;
    s->pc_off = pc_off;
    s->resume_pc_off = resume_pc_off;
    s->arg1 = arg1;
    s->arg2 = arg2;
    s->ptr_arg = ptr_arg;
    s->fn_ptr = fn_ptr;
    return sl;
}

/* Snapshot live VStack + active loop for lossless mid-instruction speculative deopt at `pc_off` */
static int32_t a64_t2_add_deopt(A64T2Ctx *cu, uint32_t pc_off)
{
    int32_t sl = a64_t2_add_cold(cu, A64_T2_COLD_SPEC_DEOPT, pc_off, pc_off, -1, NULL, 0, 0, NULL);
    if (sl >= 0) {
        A64T2ColdStub *s = &cu->stubs[cu->stub_cnt - 1u];
        s->vs_cnt = cu->vs_depth;
        if (cu->vs_depth > 0)
            memcpy(s->vs_snap, cu->vs, cu->vs_depth * sizeof(A64T2VSlot));
    }
    return sl;
}

static inline void a64_t2_emit_free_jsval(A64T2Ctx *cu, uint32_t pos, uint32_t next_pos, int u_reg,
                                          int tag_reg, int scratch_w)
{
    TJitBuf *c = &cu->code;
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_FREE_VAL, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_free_val, 0, 0, NULL);
    if (slow_lbl >= 0) {
        cu->stubs[cu->stub_cnt - 1u].u_reg = (uint8_t)u_reg;
        cu->stubs[cu->stub_cnt - 1u].tag_reg = (uint8_t)tag_reg;
    }
    a64_emit_jsval_free_fast(c, u_reg, tag_reg, scratch_w, slow_lbl);
    tb_bind_label(c, cont_lbl);
}

static inline void a64_t2_emit_free_loc_jsval(A64T2Ctx *cu, uint32_t pos, uint32_t next_pos,
                                              int is_arg, int u_reg, int tag_reg, int scratch_w)
{
    if (is_arg) {
        a64_t2_emit_free_jsval(cu, pos, next_pos, u_reg, tag_reg, scratch_w);
        return;
    }
    TJitBuf *c = &cu->code;
    int32_t cont_lbl = tb_new_label(c);
    int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_FREE_VAL, pos, next_pos, cont_lbl,
                                       (void *)(uintptr_t)tjit_slow_free_val, 0, 0, NULL);
    if (slow_lbl >= 0) {
        cu->stubs[cu->stub_cnt - 1u].u_reg = (uint8_t)u_reg;
        cu->stubs[cu->stub_cnt - 1u].tag_reg = (uint8_t)tag_reg;
    }
    a64_emit_jsval_free_loc_fast(c, u_reg, tag_reg, scratch_w, slow_lbl);
    tb_bind_label(c, cont_lbl);
}

static inline void a64_t2_emit_helper_invoke(A64T2Ctx *cu, uint32_t pos, void *fn_ptr,
                                             int check_exc)
{
    TJitBuf *c = &cu->code;
    if (cu->thin_mat_lbl >= 0)
        a64_bl_lbl(c, cu->thin_mat_lbl);
    uint8_t *tstub = (cu->leaf_helper_stub && tjit_is_leaf_sf_safe_helper(fn_ptr))
                         ? cu->leaf_helper_stub
                         : cu->helper_stub;
    a64_mov_ri32(c, A64_X9, (int32_t)pos);
    a64_mov_ri64(c, A64_X10, (uint64_t)(uintptr_t)fn_ptr);
    a64_call_stub_ptr(c, cu->jrt, tstub);
    if (check_exc)
        a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
}

static inline void a64_t2_emit_synced_helper(A64T2Ctx *cu, uint32_t pos, void *fn_ptr,
                                             int check_exc, int *did_helper)
{
    if (cu->cur_lp1 > 0) {
        a64_t2_emit_loop_writeback(&cu->code, &cu->loops[cu->cur_lp1 - 1u]);
        *did_helper = 1;
    }
    a64_t2_emit_helper_invoke(cu, pos, fn_ptr, check_exc);
}

/* Helpers to inspect VStack operand categories */
static inline int a64_t2_vs_is_i32(const A64T2VSlot *v)
{
    return v->kind == A64_VS_IMM_I32 || v->kind == A64_VS_PIN_I32 || v->kind == A64_VS_TMP_I32;
}

static inline int a64_t2_vs_is_i32_kt(const A64T2Ctx *cu, uint32_t pos, const A64T2VSlot *v)
{
    if (a64_t2_vs_is_i32(v))
        return 1;
    if (v->kind == A64_VS_BORROW && v->sid < 16u &&
        cu->sound_kt[(size_t)pos * 16u + v->sid] == A64_KT_INT)
        return 1;
    return 0;
}

static inline int a64_t2_vs_is_i32_spec(const A64T2Ctx *cu, uint32_t pos, const A64T2VSlot *v)
{
    if (a64_t2_vs_is_i32_kt(cu, pos, v))
        return 1;
    if (v->kind == A64_VS_BORROW && cu->cur_lp1 > 0 && cu->loops[cu->cur_lp1 - 1u].pure_i32_arr)
        return 1;
    return 0;
}

static inline int a64_t2_vs_is_f64(const A64T2VSlot *v)
{
    return v->kind == A64_VS_IMM_F64 || v->kind == A64_VS_PIN_F64 || v->kind == A64_VS_TMP_F64;
}

static inline int a64_t2_vs_is_num(const A64T2VSlot *v)
{
    return a64_t2_vs_is_i32(v) || a64_t2_vs_is_f64(v);
}

static int a64_t2_load_vs_i32_reg(TJitBuf *c, const A64T2VSlot *v, int scratch_gpr)
{
    if (v->kind == A64_VS_PIN_I32 || v->kind == A64_VS_TMP_I32)
        return v->reg;
    if (v->kind == A64_VS_BORROW) {
        int breg = v->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
        a64_ldr32(c, scratch_gpr, breg, (int32_t)(v->idx * 16u));
        return scratch_gpr;
    }
    a64_mov_ri32(c, scratch_gpr, v->imm32);
    return scratch_gpr;
}

static int a64_t2_load_vs_i32_spec(const A64T2Ctx *cu, uint32_t pos, TJitBuf *c,
                                   const A64T2VSlot *v, int scratch_gpr, int tag_scratch,
                                   int32_t deopt_lbl)
{
    if (a64_t2_vs_is_i32_kt(cu, pos, v))
        return a64_t2_load_vs_i32_reg(c, v, scratch_gpr);
    int breg = v->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
    a64_ldp_jsval(c, scratch_gpr, tag_scratch, breg, (int32_t)(v->idx * 16u));
    a64_cbnz_lbl(c, 0, tag_scratch, deopt_lbl);
    return scratch_gpr;
}

/* Inline pure-ASM dict-int JSShape hash probe for sparse Arrays & plain Objects.
 * Inputs: X0 = JSObject *obj (preserved), W8 = non-negative int32 key (preserved).
 * Output: X14 = &obj->prop[slot]. Clobbers X9..X15. Branches to miss_lbl on miss/special. */
static void a64_t2_emit_dict_int_probe(TJitBuf *c, int for_write, int32_t miss_lbl)
{
    const TJitBitfieldLayout *bf = tjit_bf_layout();
    if (for_write) {
        a64_ldrb(c, A64_X11, A64_X0, (int64_t)bf->obj_proto_off);
        a64_mov_ri32(c, A64_X12, bf->obj_proto_mask);
        a64_tst_rr(c, 0, A64_X11, A64_X12);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    }
    a64_ldr64(c, A64_X10, A64_X0, (int64_t)offsetof(JSObject, shape));
    a64_cbz_lbl(c, 1, A64_X10, miss_lbl);
    a64_ldr32(c, A64_X11, A64_X10, (int64_t)offsetof(JSShape, prop_hash_mask));
    a64_cbz_lbl(c, 0, A64_X11, miss_lbl);
    a64_mov_ri32(c, A64_X9, (int32_t)0x80000000u);
    a64_orr_rr(c, 0, A64_X9, A64_X9, A64_X8);
    a64_add_ri(c, 0, A64_X11, A64_X11, 1);
    a64_clz64(c, A64_X13, A64_X11);
    a64_add_ri(c, 0, A64_X13, A64_X13, 1);
    a64_mov_ri64(c, A64_X12, 0x61c8864680b583ebULL);
    a64_mul_rr(c, 1, A64_X12, A64_X12, A64_X9);
    a64_lsrv64(c, A64_X12, A64_X12, A64_X13);
    a64_add_ri(c, 1, A64_X14, A64_X10, (int64_t)offsetof(JSShape, hash_table));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X11, 2);
    a64_add_ri(c, 1, A64_X12, A64_X12, 1);
    a64_addsub_sreg(c, 1, 1, 0, A64_X15, A64_X14, A64_X12, 0, 2);
    a64_ldr32(c, A64_X12, A64_X15, 0);
    a64_cbz_lbl(c, 0, A64_X12, miss_lbl);
    a64_mov_ri32(c, A64_X11, 0x03ffffff);
    int32_t di_lp = tb_new_label(c), di_nxt = tb_new_label(c), di_hit = tb_new_label(c);
    tb_bind_label(c, di_lp);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_add_ext64(c, A64_X15, A64_X14, A64_X12, 3);
    a64_ldr32(c, A64_X13, A64_X15, 4);
    a64_cmp_rr(c, 0, A64_X13, A64_X9);
    a64_b_cond_lbl(c, A64_CC_NE, di_nxt);
    a64_ldr32(c, A64_X13, A64_X15, 0);
    a64_lsr_ri(c, 0, A64_X13, A64_X13, 26);
    if (for_write) {
        a64_mov_ri32(c, A64_X10, JS_PROP_TMASK | JS_PROP_WRITABLE);
        a64_and_rr(c, 0, A64_X13, A64_X13, A64_X10);
        a64_cmp_ri(c, 0, A64_X13, JS_PROP_WRITABLE);
    } else {
        a64_mov_ri32(c, A64_X10, JS_PROP_TMASK);
        a64_tst_rr(c, 0, A64_X13, A64_X10);
    }
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X14, A64_X0, (int64_t)offsetof(JSObject, prop));
    a64_add_ext64(c, A64_X14, A64_X14, A64_X12, 4);
    a64_b_lbl(c, di_hit);
    tb_bind_label(c, di_nxt);
    a64_ldr32(c, A64_X12, A64_X15, 0);
    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X11);
    a64_cbnz_lbl(c, 0, A64_X12, di_lp);
    a64_b_lbl(c, miss_lbl);
    tb_bind_label(c, di_hit);
}

static int a64_t2_load_vs_f64_reg(TJitBuf *c, const A64T2VSlot *v, int scratch_fpr, int scratch_gpr)
{
    if (v->kind == A64_VS_PIN_F64 || v->kind == A64_VS_TMP_F64)
        return v->reg;
    if (v->kind == A64_VS_IMM_F64) {
        a64_mov_ri64(c, scratch_gpr, v->u64);
        a64_fmov_dx(c, scratch_fpr, scratch_gpr);
        return scratch_fpr;
    }
    if (v->kind == A64_VS_PIN_I32 || v->kind == A64_VS_TMP_I32) {
        a64_scvtf_dx32(c, scratch_fpr, v->reg);
        return scratch_fpr;
    }
    /* A64_VS_IMM_I32 */
    a64_mov_ri32(c, scratch_gpr, v->imm32);
    a64_scvtf_dx32(c, scratch_fpr, scratch_gpr);
    return scratch_fpr;
}

/* ============================================================================
 * Pass 1: Optimizing Instruction & Super-Operation Emitter
 * ============================================================================ */

/* ============================================================================
 * Phase 5: Blueprint Constructor Inlining, Acyclic Leaf Callee Inlining &
 *          Prototype-Method Watchpoint Inlining (Native Stack Scratch Layout)
 *
 * Extra Native Stack Scratch Layout when `cu->has_inline_sites != 0` (304B -> 464B frame):
 *   [SP + 160 .. 167] : saved caller_sp (JSValue *)
 *   [SP + 168 .. 183] : inl_this_val    (16B JSValue, borrowed)
 *   [SP + 184 .. 247] : inl_arg_buf[4]  (64B = 4 x 16B JSValue, borrowed / JS_UNDEFINED)
 *   [SP + 248 .. 311] : inl_var_buf[4]  (64B = 4 x 16B JSValue, owned)
 *   [SP + 312 .. 439] : inl_stk_buf[8]  (128B = 8 x 16B JSValue, owned; X21 cursor during body)
 *   [SP + 440 .. 455] : inl_res_slot    (16B JSValue, stashed return value)
 * ============================================================================ */

#define A64_T2_INL_EXTRA_BYTES 304u
#define A64_T2_INL_SAVED_SP 160
#define A64_T2_INL_THIS_OFF 168
#define A64_T2_INL_ARG_OFF 184
#define A64_T2_INL_VAR_OFF 248
#define A64_T2_INL_STK_OFF 312
#define A64_T2_INL_RES_OFF 440

static int a64_t2_try_emit_inline_bp_ctor(A64T2Ctx *cu, const TJitCtorCache *cc, uint32_t argc,
                                          int32_t done_lbl, int32_t miss_lbl)
{
    JSContext *ctx = cu->ctx;
    if (!tc_can_inline_bp_ctor(ctx, cc, argc))
        return 0;

    TJitBuf *c = &cu->code;
    JSShape *fsh = cc->final_shapes[0];
    uint32_t pslot = cc->final_proto_slots[0];
    uint32_t need_cap =
        cc->final_caps[0] > (uint32_t)fsh->prop_size ? cc->final_caps[0] : (uint32_t)fsh->prop_size;
    int bkt = (need_cap <= 2u)    ? 0
              : (need_cap <= 4u)  ? 1
              : (need_cap <= 8u)  ? 2
              : (need_cap <= 16u) ? 3
                                  : 4;
    int32_t fn_off = -((int32_t)argc + 2) * 16;
    int32_t nt_off = -((int32_t)argc + 1) * 16;

    uint8_t arg_uses[8] = {0};
    uint8_t arg_shape_checked[4] = {0};
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        if (cc->bp_ops[k].kind == TJIT_BP_ARG && (uint32_t)cc->bp_ops[k].imm < argc)
            arg_uses[cc->bp_ops[k].imm]++;
    }
    uint32_t unused_cnt = 0;
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0)
            unused_cnt++;
    }

    /* 1. Guard func_obj & new_target (supporting both direct `new C()` and derived `super()` where nt != fn)! */
    {
        size_t ic_off = tjit_bf_layout()->obj_ctor_off, ex_off = tjit_bf_layout()->obj_exotic_off;
        uint8_t ic_mask = tjit_bf_layout()->obj_ctor_mask,
                ex_mask = tjit_bf_layout()->obj_exotic_mask;
        int32_t nt_diff = tb_new_label(c), nt_ok = tb_new_label(c);
        a64_ldp_jsval(c, A64_X10, A64_X12, A64_TJIT_SP, fn_off);
        a64_cmn_ri(c, 0, A64_X12, 1);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldp_jsval(c, A64_X9, A64_X14, A64_TJIT_SP, nt_off);
        a64_cmn_ri(c, 0, A64_X14, 1);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_cmp_rr(c, 1, A64_X10, A64_X9);
        a64_b_cond_lbl(c, A64_CC_NE, nt_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, (int32_t)(2u + unused_cnt));
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
        a64_b_lbl(c, nt_ok);
        tb_bind_label(c, nt_diff);
        a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, (int32_t)(1u + unused_cnt));
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
        a64_ldr32(c, A64_X12, A64_X9, A64_QJS_REF_COUNT_OFF);
        a64_cmp_ri(c, 0, A64_X12, (int32_t)(1u + unused_cnt));
        a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
        a64_ldrh(c, A64_X12, A64_X10, (int64_t)offsetof(JSObject, class_id));
        a64_cmp_ri(c, 0, A64_X12, JS_CLASS_BYTECODE_FUNCTION);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        a64_ldrb(c, A64_X12, A64_X10, (int64_t)ic_off);
        a64_mov_ri32(c, A64_X13, ic_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
        a64_ldrb(c, A64_X12, A64_X9, (int64_t)ic_off);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
        a64_ldrb(c, A64_X12, A64_X9, (int64_t)ex_off);
        a64_mov_ri32(c, A64_X13, ex_mask);
        a64_tst_rr(c, 0, A64_X12, A64_X13);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        tb_bind_label(c, nt_ok);
    }

    a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)cc);
    a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
    a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, property_ic_epoch));
    a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
    a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(TJitCtorCache, final_epoch));
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr64(c, A64_X1, A64_X11, (int64_t)offsetof(TJitCtorCache, final_shapes[0]));
    a64_cbz_lbl(c, 1, A64_X1, miss_lbl);
    a64_ldr64(c, A64_X13, A64_X11, (int64_t)offsetof(TJitCtorCache, final_nt_shapes[0]));
    a64_ldr64(c, A64_X14, A64_X9, (int64_t)offsetof(JSObject, shape));
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    a64_ldr64(c, A64_X13, A64_X10, (int64_t)offsetof(JSObject, u.func.function_bytecode));
    a64_mov_ri64(c, A64_X14, (uint64_t)(uintptr_t)cc->bp_cb);
    a64_cmp_rr(c, 1, A64_X13, A64_X14);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    if (cc->bp_has_field_init_vref) {
        a64_ldr64(c, A64_X13, A64_X10, (int64_t)offsetof(JSObject, u.func.var_refs));
        a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
        a64_ldr64(c, A64_X13, A64_X13, 0);
        a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
        a64_ldr64(c, A64_X13, A64_X13, (int64_t)offsetof(JSVarRef, pvalue));
        a64_ldr32(c, A64_X13, A64_X13, 8);
        a64_cmp_ri(c, 0, A64_X13, JS_TAG_UNDEFINED);
        a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    }

    a64_ldrh(c, A64_X13, A64_X11, (int64_t)offsetof(TJitCtorCache, final_proto_slots[0]));
    a64_cmp_ri(c, 0, A64_X13, (int32_t)pslot);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X14, A64_X9, (int64_t)offsetof(JSObject, prop));
    a64_ldp_jsval(c, A64_X13, A64_X15, A64_X14, (int32_t)(pslot * 16u));
    a64_cmn_ri(c, 0, A64_X15, 1);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
    a64_ldr64(c, A64_X15, A64_X11, (int64_t)offsetof(TJitCtorCache, final_protos[0]));
    a64_cmp_rr(c, 1, A64_X13, A64_X15);
    a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);

    /* 2. Guard TJIT_BP_ARG_PROP argument shapes + arg_mega_epoch and unused refcounted args (rc > 1) */
    {
        int has_bp_ap = 0;
        for (uint32_t k = 0; k < cc->bp_count; k++) {
            if (cc->bp_ops[k].kind == TJIT_BP_ARG_PROP) {
                has_bp_ap = 1;
                break;
            }
        }
        if (has_bp_ap) {
            a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(JSRuntime, property_ic_mega_epoch));
            a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
            a64_ldr64(c, A64_X14, A64_X11, (int64_t)offsetof(TJitCtorCache, arg_mega_epoch));
            a64_cmp_rr(c, 1, A64_X13, A64_X14);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
        }
    }
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        if (cc->bp_ops[k].kind == TJIT_BP_ARG_PROP) {
            uint8_t aidx = cc->bp_ops[k].arg_idx;
            int32_t a_off = -((int32_t)(argc - aidx)) * 16;
            if (!arg_shape_checked[aidx]) {
                arg_shape_checked[aidx] = 1;
                a64_ldp_jsval(c, A64_X8, A64_X13, A64_TJIT_SP, a_off);
                a64_cmn_ri(c, 0, A64_X13, 1);
                a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
                a64_ldr64(
                    c, A64_X13, A64_X11,
                    (int64_t)(offsetof(TJitCtorCache, bp_arg_shapes) + aidx * sizeof(JSShape *)));
                a64_cbz_lbl(c, 1, A64_X13, miss_lbl);
                a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, shape));
                a64_cmp_rr(c, 1, A64_X13, A64_X14);
                a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            } else {
                a64_ldr64(c, A64_X8, A64_TJIT_SP, a_off);
            }
            a64_ldrh(c, A64_X13, A64_X11,
                     (int64_t)(offsetof(TJitCtorCache, bp_ops) + k * sizeof(TJitBpOp) +
                               offsetof(TJitBpOp, cached_slot)));
            a64_cmp_ri(c, 0, A64_X13, (int32_t)cc->bp_ops[k].cached_slot);
            a64_b_cond_lbl(c, A64_CC_NE, miss_lbl);
            a64_ldr64(c, A64_X14, A64_X8, (int64_t)offsetof(JSObject, prop));
            a64_ldr32(c, A64_X15, A64_X14, (int64_t)(cc->bp_ops[k].cached_slot * 16u + 8u));
            a64_cmp_ri(c, 0, A64_X15, JS_TAG_UNINITIALIZED);
            a64_b_cond_lbl(c, A64_CC_EQ, miss_lbl);
        }
    }
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0) {
            int32_t a_off = -((int32_t)(argc - a)) * 16;
            int32_t non_ref = tb_new_label(c);
            a64_ldp_jsval(c, A64_X13, A64_X14, A64_TJIT_SP, a_off);
            a64_cmn_ri(c, 0, A64_X14, 9);
            a64_b_cond_lbl(c, A64_CC_LO, non_ref);
            a64_ldr32(c, A64_X15, A64_X13, A64_QJS_REF_COUNT_OFF);
            a64_cmp_ri(c, 0, A64_X15, (int32_t)(unused_cnt + 2u));
            a64_b_cond_lbl(c, A64_CC_LE, miss_lbl);
            tb_bind_label(c, non_ref);
        }
    }

    /* 3. Pop pooled JSObject* into X8 (X1 = fsh, W2 = bkt | acyc_flag) */
    {
        int can_acyc = (cc->bp_count >= 1u && cc->bp_count == (uint32_t)fsh->prop_count);
        for (uint32_t k = 0; k < cc->bp_count && can_acyc; k++) {
            uint8_t kd = cc->bp_ops[k].kind;
            if (kd == TJIT_BP_UNDEF || kd == TJIT_BP_NULL || kd == TJIT_BP_ARG_PROP) {
                can_acyc = 0;
            } else if (kd == TJIT_BP_CONST) {
                int ctg = JS_VALUE_GET_TAG(cc->bp_cb->cpool[cc->bp_ops[k].imm]);
                if (ctg == JS_TAG_NULL || ctg == JS_TAG_UNDEFINED ||
                    (uint32_t)(ctg - JS_TAG_FUNCTION_BYTECODE) <= 1u)
                    can_acyc = 0;
            } else if (kd == TJIT_BP_ARG && (uint32_t)cc->bp_ops[k].imm >= argc) {
                can_acyc = 0;
            }
        }
        if (can_acyc) {
            int32_t not_acyc_lbl = tb_new_label(c), do_pop_lbl = tb_new_label(c);
            a64_mov_ri32(c, A64_X0, bkt | 8);
            for (uint32_t k = 0; k < cc->bp_count; k++) {
                if (cc->bp_ops[k].kind == TJIT_BP_ARG) {
                    int32_t a_off = -((int32_t)(argc - (uint32_t)cc->bp_ops[k].imm)) * 16;
                    a64_ldr32(c, A64_X13, A64_TJIT_SP, a_off + 8);
                    a64_cmn_ri(c, 0, A64_X13, 1);
                    a64_b_cond_lbl(c, A64_CC_EQ, not_acyc_lbl);
                    a64_cmn_ri(c, 0, A64_X13, 3); /* JS_TAG_FUNCTION_BYTECODE == -3 */
                    a64_b_cond_lbl(c, A64_CC_EQ, not_acyc_lbl);
                    a64_cmp_ri(c, 0, A64_X13, JS_TAG_NULL);
                    a64_b_cond_lbl(c, A64_CC_EQ, not_acyc_lbl);
                    a64_cmp_ri(c, 0, A64_X13, JS_TAG_UNDEFINED);
                    a64_b_cond_lbl(c, A64_CC_EQ, not_acyc_lbl);
                }
            }
            a64_b_lbl(c, do_pop_lbl);
            tb_bind_label(c, not_acyc_lbl);
            a64_mov_ri32(c, A64_X0, bkt);
            tb_bind_label(c, do_pop_lbl);
        } else {
            a64_mov_ri32(c, A64_X0, bkt);
        }
    }

#if !defined(FORCE_GC_AT_MALLOC) && !defined(QJS_TJIT_ASAN_ACTIVE) && !defined(ENABLE_DUMPS) &&    \
    !defined(QJS_DEBUGGER)
    {
        int32_t bp_c_pop = tb_new_label(c), bp_pop_done = tb_new_label(c);
        int32_t bp_link_tail = tb_new_label(c), bp_linked = tb_new_label(c);
        JSMallocBlockHeader dh;
        memset(&dh, 0, sizeof(dh));
        dh.gc_obj_type = JS_GC_OBJ_TYPE_JS_OBJECT;
        int32_t gc_byte_off = (int32_t)offsetof(JSMallocBlockHeader, block_size_idx) + 1 -
                              (int32_t)offsetof(JSMallocBlockHeader, user_data);
        uint8_t gc_byte_val =
            ((const uint8_t *)&dh)[offsetof(JSMallocBlockHeader, block_size_idx) + 1];
        size_t ext_boff = tjit_bf_layout()->obj_ext_off,
               f32_boff = tjit_bf_layout()->obj_tflags32_off;
        uint8_t ext_bval = tjit_bf_layout()->obj_ext_mask,
                f32_bmask = tjit_bf_layout()->obj_tflags32_mask;

        /* X1 = fsh, W0 = bkt_flags; pop inline from jrt->obj_pool[bkt] without touching VStack/FPRs! */
        a64_ldr64(c, A64_X9, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
        a64_ldr64(c, A64_X13, A64_X9, (int64_t)offsetof(JSRuntime, malloc_state.malloc_limit));
        a64_cbnz_lbl(c, 1, A64_X13, bp_c_pop);
        a64_ldr64(c, A64_X11, A64_X9, (int64_t)offsetof(JSRuntime, tjit_rt));
        a64_cbz_lbl(c, 1, A64_X11, bp_c_pop);
        a64_ldr32(c, A64_X12, A64_X11,
                  (int64_t)(offsetof(TJitRuntime, obj_pool_n) + (size_t)bkt * 4u));
        a64_cbz_lbl(c, 0, A64_X12, bp_c_pop);
        a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
        a64_str32(c, A64_X12, A64_X11,
                  (int64_t)(offsetof(TJitRuntime, obj_pool_n) + (size_t)bkt * 4u));
        a64_add_ri(c, 1, A64_X13, A64_X11,
                   (int64_t)(offsetof(TJitRuntime, obj_pool) + (size_t)bkt * 2048u * 8u));
        a64_add_ext64(c, A64_X13, A64_X13, A64_X12, 3);
        a64_ldr64(c, A64_X8, A64_X13, 0);

        a64_mov_ri32(c, A64_X13, gc_byte_val);
        a64_strb(c, A64_X13, A64_X8, gc_byte_off);
        a64_mov_ri32(c, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X8, A64_QJS_REF_COUNT_OFF);
        a64_mov_ri32(c, A64_X13, ext_bval);
        a64_strb(c, A64_X13, A64_X8, (int64_t)ext_boff);
        a64_ldrb(c, A64_X13, A64_X8, (int64_t)f32_boff);
        a64_mov_ri32(c, A64_X14, f32_bmask);
        a64_and_rr(c, 0, A64_X13, A64_X13, A64_X14);
        a64_strb(c, A64_X13, A64_X8, (int64_t)f32_boff);
        a64_mov_ri32(c, A64_X13, JS_CLASS_OBJECT);
        a64_strh(c, A64_X13, A64_X8, (int64_t)offsetof(JSObject, class_id));
#ifdef QJS_PROPERTY_IC
        {
            int32_t pw_ok = tb_new_label(c);
            a64_ldrb(c, A64_X13, A64_X1, (int64_t)offsetof(JSShape, is_hashed));
            a64_tbz_lbl(c, A64_X13, 6, pw_ok);
            a64_mov_ri32(c, A64_X14, (int32_t)(uint8_t)~JS_IC_PROTO_WEAK);
            a64_and_rr(c, 0, A64_X13, A64_X13, A64_X14);
            a64_strb(c, A64_X13, A64_X1, (int64_t)offsetof(JSShape, is_hashed));
            a64_ldr64(c, A64_X14, A64_X1, (int64_t)offsetof(JSShape, proto));
            a64_ldr32(c, A64_X13, A64_X14, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X13, A64_X13, 1);
            a64_str32(c, A64_X13, A64_X14, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, pw_ok);
        }
#endif
        a64_ldr32(c, A64_X13, A64_X1, A64_QJS_REF_COUNT_OFF);
        a64_add_ri(c, 0, A64_X13, A64_X13, 1);
        a64_str32(c, A64_X13, A64_X1, A64_QJS_REF_COUNT_OFF);
        a64_str64(c, A64_X1, A64_X8, (int64_t)offsetof(JSObject, shape));
        a64_str64(c, A64_XZR, A64_X8, (int64_t)offsetof(JSObject, first_weak_ref));
        a64_str64(c, A64_XZR, A64_X8, (int64_t)offsetof(JSObject, u.opaque));

        (void)bp_link_tail;
        (void)bp_linked;
        a64_add_ri(c, 1, A64_X13, A64_X9, (int64_t)offsetof(JSRuntime, gc_obj_list));
        a64_ldr64(c, A64_X14, A64_X13, (int64_t)offsetof(struct list_head, prev));
        a64_str64(c, A64_X13, A64_X8, (int64_t)offsetof(struct list_head, next));
        a64_str64(c, A64_X14, A64_X8, (int64_t)offsetof(struct list_head, prev));
        a64_str64(c, A64_X8, A64_X14, (int64_t)offsetof(struct list_head, next));
        a64_str64(c, A64_X8, A64_X13, (int64_t)offsetof(struct list_head, prev));
        a64_b_lbl(c, bp_pop_done);

        tb_bind_label(c, bp_c_pop);
        a64_mov_rr(c, 0, A64_X2, A64_X0);
        a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
        a64_call_abs(c, (uint64_t)(uintptr_t)a64_fast_pop_bp_obj);
        a64_cbz_lbl(c, 1, A64_X0, miss_lbl);
        a64_mov_rr(c, 1, A64_X8, A64_X0);
        tb_bind_label(c, bp_pop_done);
        a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, prop));
    }
#else
    a64_mov_rr(c, 0, A64_X2, A64_X0);
    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
    a64_call_abs(c, (uint64_t)(uintptr_t)a64_fast_pop_bp_obj);
    a64_cbz_lbl(c, 1, A64_X0, miss_lbl);
    a64_mov_rr(c, 1, A64_X8, A64_X0);
    a64_ldr64(c, A64_X9, A64_X8, (int64_t)offsetof(JSObject, prop));
#endif

    /* 4. Unrolled field stores into obj->prop[0..prop_count-1] with direct ownership transfer */
    JSFunctionBytecode *cb = cc->bp_cb;
    for (uint32_t k = 0; k < cc->bp_count; k++) {
        int32_t pd = (int32_t)(k * 16u);
        uint8_t kd = cc->bp_ops[k].kind;
        int32_t imm = cc->bp_ops[k].imm;
        if (kd == TJIT_BP_UNDEF) {
            a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
            a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, pd);
        } else if (kd == TJIT_BP_NULL) {
            a64_mov_ri64(c, A64_X13, JS_TAG_NULL);
            a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, pd);
        } else if (kd == TJIT_BP_BOOL) {
            a64_mov_ri32(c, A64_X12, imm ? 1 : 0);
            a64_mov_ri64(c, A64_X13, JS_TAG_BOOL);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
        } else if (kd == TJIT_BP_INT32) {
            if (imm == 0) {
                a64_stp_jsval(c, A64_XZR, A64_XZR, A64_X9, pd);
            } else {
                a64_mov_ri32(c, A64_X12, imm);
                a64_stp_jsval(c, A64_X12, A64_XZR, A64_X9, pd);
            }
        } else if (kd == TJIT_BP_EMPTY_STR) {
            JSValue es = js_empty_string(ctx->rt);
            void *sptr = JS_VALUE_GET_PTR(es);
            a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)sptr);
            a64_ldr32(c, A64_X13, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_add_ri(c, 0, A64_X13, A64_X13, 1);
            a64_str32(c, A64_X13, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_mov_ri64(c, A64_X13, JS_TAG_STRING);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            JS_FreeValue(ctx, es);
        } else if (kd == TJIT_BP_CONST) {
            JSValue cv = cb->cpool[imm];
            int ctg = JS_VALUE_GET_TAG(cv);
            if (ctg == JS_TAG_STRING) {
                void *sptr = JS_VALUE_GET_PTR(cv);
                a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)sptr);
                a64_ldr32(c, A64_X13, A64_X12, A64_QJS_REF_COUNT_OFF);
                a64_add_ri(c, 0, A64_X13, A64_X13, 1);
                a64_str32(c, A64_X13, A64_X12, A64_QJS_REF_COUNT_OFF);
                a64_mov_ri64(c, A64_X13, JS_TAG_STRING);
                a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            } else if (ctg == JS_TAG_FLOAT64) {
                a64_mov_ri64(c, A64_X12, cv.u.uint64);
                a64_mov_ri64(c, A64_X13, JS_TAG_FLOAT64);
                a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            } else {
                a64_mov_ri32(c, A64_X12, JS_VALUE_GET_INT(cv));
                a64_mov_ri64(c, A64_X13, (uint64_t)(int64_t)ctg);
                a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            }
        } else if (kd == TJIT_BP_ARG) {
            if ((uint32_t)imm >= argc) {
                a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, pd);
            } else {
                int32_t a_off = -((int32_t)(argc - (uint32_t)imm)) * 16;
                a64_ldp_jsval(c, A64_X12, A64_X13, A64_TJIT_SP, a_off);
                if (arg_uses[imm] > 1) {
                    arg_uses[imm]--;
                    a64_emit_jsval_dup_inline(c, A64_X12, A64_X13, A64_X14);
                }
                a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
            }
        } else { /* TJIT_BP_ARG_PROP */
            uint8_t aidx = cc->bp_ops[k].arg_idx;
            int32_t a_off = -((int32_t)(argc - aidx)) * 16;
            a64_ldr64(c, A64_X14, A64_TJIT_SP, a_off);
            a64_ldr64(c, A64_X14, A64_X14, (int64_t)offsetof(JSObject, prop));
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_X14, (int32_t)(cc->bp_ops[k].cached_slot * 16u));
            a64_emit_jsval_dup_inline(c, A64_X12, A64_X13, A64_X15);
            a64_stp_jsval(c, A64_X12, A64_X13, A64_X9, pd);
        }
    }
    for (uint32_t k = cc->bp_count; k < (uint32_t)fsh->prop_count; k++) {
        a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
        a64_stp_jsval(c, A64_XZR, A64_X13, A64_X9, (int32_t)(k * 16u));
    }

    /* 5. Decref unused args (verified rc > 1) and func_obj + new_target (rc -= 2) */
    for (uint32_t a = 0; a < argc; a++) {
        if (arg_uses[a] == 0) {
            int32_t a_off = -((int32_t)(argc - a)) * 16;
            int32_t nr = tb_new_label(c);
            a64_ldp_jsval(c, A64_X12, A64_X13, A64_TJIT_SP, a_off);
            a64_cmn_ri(c, 0, A64_X13, 9);
            a64_b_cond_lbl(c, A64_CC_LO, nr);
            a64_ldr32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            a64_sub_ri(c, 0, A64_X14, A64_X14, 1);
            a64_str32(c, A64_X14, A64_X12, A64_QJS_REF_COUNT_OFF);
            tb_bind_label(c, nr);
        }
    }
    a64_ldr64(c, A64_X10, A64_TJIT_SP, fn_off);
    a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_ldr64(c, A64_X10, A64_TJIT_SP, nt_off);
    a64_ldr32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);
    a64_sub_ri(c, 0, A64_X12, A64_X12, 1);
    a64_str32(c, A64_X12, A64_X10, A64_QJS_REF_COUNT_OFF);

    a64_mov_ri64(c, A64_X13, JS_TAG_OBJECT);
    a64_stp_jsval(c, A64_X8, A64_X13, A64_TJIT_SP, fn_off);
    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, (int64_t)((argc + 1u) * 16u));
    a64_b_lbl(c, done_lbl);
    return 1;
}

/* Verify acyclic leaf JS callee eligibility for zero-JSStackFrame native-stack inlining */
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

static int a64_t2_emit_pass1(A64T2Ctx *cu)
{
    a64_t2_prescan_call_borrows(cu);
    JSContext *ctx = cu->ctx;
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    const uint8_t *bc = cu->bc;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->code;

    cu->slim_std_frame = (cu->loop_cnt == 0 && !cu->has_inline_sites) ? 1 : 0;
    cu->frame_bytes =
        cu->slim_std_frame
            ? a64_emit_tjit_tier1_prologue(c, 0u)
            : a64_emit_tjit_prologue(c, cu->has_inline_sites ? A64_T2_INL_EXTRA_BYTES : 0u);
    a64_mov_rr(c, 1, A64_TJIT_ST, A64_X0);
    a64_ldr64(c, A64_TJIT_CTX, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
    a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_ldr64(c, A64_TJIT_LOC, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
    a64_ldr64(c, A64_TJIT_ARG, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
    a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
    a64_ldr64(c, A64_TJIT_BC, A64_X9, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
    cu->body_start_lbl = tb_new_label(c);
    tb_bind_label(c, cu->body_start_lbl);
    a64_bti_c(c);

    int prev_uncond = 0;

    for (uint32_t pos = 0; pos < bc_len;) {
        if (cu->elide.elide_rest_loc >= 0 && pos == cu->elide.elide_rest_start) {
            pos = cu->elide.elide_rest_end;
            continue;
        }
        if (cu->elide.elide_args_loc >= 0 && pos == cu->elide.elide_args_start) {
            pos = cu->elide.elide_args_end;
            continue;
        }
        /* Handle fallthrough exit out of a pinned loop right before binding pc_labels[end_pc] */
        if (cu->cur_lp1 > 0) {
            const A64T2LoopPlan *active_lp = &cu->loops[cu->cur_lp1 - 1u];
            if (pos >= active_lp->end_pc) {
                a64_t2_flush_vs(cu, pos);
                if (!prev_uncond)
                    a64_t2_emit_loop_writeback(c, active_lp);
                cu->cur_lp1 = 0;
            }
        }

        int enter_lp = -1;
        for (uint8_t li = 0; li < cu->loop_cnt; li++) {
            if (pos == cu->loops[li].hdr_pc)
                enter_lp = (int)li;
            if (pos >= cu->loops[li].hdr_pc && pos < cu->loops[li].end_pc)
                cu->cur_lp1 = (uint8_t)(li + 1u);
        }

        if (cu->pc_labels[pos] >= 0) {
            /* Before entering a loop preheader from preceding fallthrough code, flush VStack! */
            uint8_t saved_lp1 = cu->cur_lp1;
            if (enter_lp >= 0)
                cu->cur_lp1 = 0;
            a64_t2_flush_vs(cu, pos);
            tb_bind_label(c, cu->pc_labels[pos]);
            if (cu->backedge_tgts[pos >> 3] & (1u << (pos & 7u)))
                a64_bti_c(c);

            /* Emit Loop Preheader LICM-1..4 Guards & Callee-Saved Register Preloads! */
            if (enter_lp >= 0) {
                const A64T2LoopPlan *lp = &cu->loops[enter_lp];
                int32_t hdr_deopt = a64_t2_add_deopt(cu, pos);
                a64_t2_emit_loop_preload_and_guards(c, lp, hdr_deopt);
                cu->cur_lp1 = saved_lp1;
                tb_bind_label(c, lp->inner_hdr_lbl);
                a64_bti_c(c);
            }
        }
        prev_uncond = 0;

        /* Loop back-edge interrupt counter poll */
        if (cu->backedge_tgts[pos >> 3] & (1u << (pos & 7u))) {
            uint32_t back_end = pos;
            for (uint32_t lp_p = pos; lp_p < bc_len;) {
                int lop = bc[lp_p], lsz = tc_opcode_size(lop);
                if (lsz <= 0 || lp_p + (uint32_t)lsz > bc_len)
                    break;
                if (tc_branch_target(bc, lp_p, lop) == (int32_t)pos)
                    back_end = lp_p + (uint32_t)lsz;
                lp_p += (uint32_t)lsz;
            }
            int32_t poll_step = 0;
            for (uint32_t lp_p = pos; lp_p < back_end && poll_step < 8;) {
                int lop = bc[lp_p], lsz = tc_opcode_size(lop);
                if (lsz <= 0 || lp_p + (uint32_t)lsz > bc_len)
                    break;
                if (tc_branch_target(bc, lp_p, lop) >= 0)
                    poll_step++;
                lp_p += (uint32_t)lsz;
            }
            if (poll_step < 1)
                poll_step = 1;
            a64_t2_flush_vs(cu, pos);
            int32_t cont_lbl = tb_new_label(c);
            int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_INTERRUPT, pos, pos, cont_lbl,
                                               (void *)(uintptr_t)tjit_slow_interrupt, 0, 0, NULL);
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
                a64_t2_flush_vs(cu, pos);
                if (op1 == OP_get_length) {
                    int32_t cont = tb_new_label(c);
                    int32_t slow = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, p1, p1 + 1u, cont,
                                                   (void *)(uintptr_t)tjit_slow_elided_args_length,
                                                   (uint32_t)cu->elide.elide_args_loc, 0, NULL);
                    a64_ldr32(c, A64_X10, A64_TJIT_LOC,
                              (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                    a64_cmn_ri(c, 0, A64_X10, 1); /* JS_TAG_OBJECT == -1 */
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
                int32_t slow = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, p2, p2 + 1u, cont,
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
                        a64_ldr32(c, A64_X10, A64_TJIT_LOC,
                                  (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                        a64_cmn_ri(c, 0, A64_X10, 1); /* JS_TAG_OBJECT == -1 */
                        a64_b_cond_lbl(c, A64_CC_EQ, slow_push);
                        a64_ldr32(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                        a64_mov_ri32(c, A64_X9, cidx);
                        a64_cmp_rr(c, 0, A64_X9, A64_X8);
                        a64_b_cond_lbl(c, A64_CC_HS, slow_push);
                        a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X8, cidx * 16);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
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
                    const A64T2PinSlot *ps = a64_t2_find_pin(cu, is_arg, sidx);
                    if (ps && ps->kind == A64_PIN_I32) {
                        a64_ldr32(c, A64_X10, A64_TJIT_LOC,
                                  (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                        a64_cmn_ri(c, 0, A64_X10, 1); /* JS_TAG_OBJECT == -1 */
                        a64_b_cond_lbl(c, A64_CC_EQ, slow_push);
                        a64_ldr32(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                        a64_cmp_rr(c, 0, ps->reg, A64_X8);
                        a64_b_cond_lbl(c, A64_CC_HS, slow_push);
                        a64_uxtw(c, A64_X9, ps->reg);
                        a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
                        a64_add_ext64(c, A64_X8, A64_X8, A64_X9, 4);
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X8, 0);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, cont);
                        tb_bind_label(c, slow_push);
                        a64_sxtw(c, A64_X0, ps->reg);
                        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, slow);
                    } else if (ps && ps->kind == A64_PIN_F64) {
                        a64_fmov_xd(c, A64_X0, ps->reg);
                        a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, slow);
                    } else if (ps && ps->kind == A64_PIN_OBJ) {
                        a64_mov_rr(c, 1, A64_X0, ps->reg);
                        a64_mov_ri64(c, A64_X1, JS_TAG_OBJECT);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, slow);
                    } else {
                        int breg = is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                        a64_ldp_jsval(c, A64_X0, A64_X1, breg, (int32_t)(sidx * 16u));
                        a64_ldr32(c, A64_X10, A64_TJIT_LOC,
                                  (int64_t)(cu->elide.elide_args_loc * 16 + 8));
                        a64_cmn_ri(c, 0, A64_X10, 1); /* JS_TAG_OBJECT == -1 */
                        a64_b_cond_lbl(c, A64_CC_EQ, slow_push);
                        a64_cbnz_lbl(c, 0, A64_X1, slow_push);
                        a64_ldr32(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argc));
                        a64_cmp_rr(c, 0, A64_X0, A64_X8);
                        a64_b_cond_lbl(c, A64_CC_HS, slow_push);
                        a64_uxtw(c, A64_X0, A64_X0);
                        a64_ldr64(c, A64_X8, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
                        a64_add_ext64(c, A64_X8, A64_X8, A64_X0, 4);
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X8, 0);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, cont);
                        tb_bind_label(c, slow_push);
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, slow);
                    }
                }
                tb_bind_label(c, cont);
                pos = p2 + 1u;
                continue;
            }
        }
        if (cu->elide.elide_rest_loc >= 0 && pos == cu->elide.elide_rest_apply_start) {
            a64_t2_flush_vs(cu, pos);
            int32_t cont = tb_new_label(c);
            int32_t slow = a64_t2_add_cold(
                cu, A64_T2_COLD_HELPER0_U32, cu->elide.elide_rest_apply_end - 3u,
                cu->elide.elide_rest_apply_end, cont,
                (void *)(uintptr_t)tjit_slow_apply_elided_rest,
                cu->elide.elide_rest_first | ((uint32_t)cu->elide.elide_rest_is_method << 8), 0,
                NULL);
            a64_b_lbl(c, slow);
            tb_bind_label(c, cont);
            pos = cu->elide.elide_rest_apply_end;
            continue;
        }

        /* ---- Super-Instruction 1: Fused Compare + Conditional Branch (2 AArch64 insns!) ---- */
        if ((op >= OP_lt && op <= OP_gte) || (op >= OP_eq && op <= OP_strict_neq)) {
            if (next_pos < bc_len && cu->pc_labels[next_pos] < 0 &&
                !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u)))) {
                int nop = bc[next_pos];
                if ((nop == OP_if_false8 || nop == OP_if_false || nop == OP_if_true8 ||
                     nop == OP_if_true) &&
                    cu->vs_depth >= 2u) {
                    A64T2VSlot *lhs = &cu->vs[cu->vs_depth - 2u];
                    A64T2VSlot *rhs = &cu->vs[cu->vs_depth - 1u];
                    if (a64_t2_vs_is_num(lhs) && a64_t2_vs_is_num(rhs)) {
                        int is_false_br = (nop == OP_if_false8 || nop == OP_if_false);
                        uint32_t br_tgt = (uint32_t)tc_branch_target(bc, next_pos, nop);
                        uint32_t after_br = next_pos + (uint32_t)tc_opcode_size(nop);

                        /* Flush any deeper VStack elements below [lhs, rhs] before branching */
                        while (cu->vs_depth > 2u)
                            a64_t2_flush_vs_bottom(cu, pos);
                        lhs = &cu->vs[0];
                        rhs = &cu->vs[1];

                        int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, br_tgt);

                        if (a64_t2_vs_is_i32(lhs) && a64_t2_vs_is_i32(rhs)) {
                            int lr = a64_t2_load_vs_i32_reg(c, lhs, A64_X8);
                            if (rhs->kind == A64_VS_IMM_I32 && rhs->imm32 >= 0 &&
                                rhs->imm32 <= 4095) {
                                a64_cmp_ri(c, 0, lr, rhs->imm32);
                            } else {
                                int rr = a64_t2_load_vs_i32_reg(c, rhs, A64_X9);
                                a64_cmp_rr(c, 0, lr, rr);
                            }
                            uint8_t true_cc = (op == OP_lt)                         ? A64_CC_LT
                                              : (op == OP_lte)                      ? A64_CC_LE
                                              : (op == OP_gt)                       ? A64_CC_GT
                                              : (op == OP_gte)                      ? A64_CC_GE
                                              : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                                                    : A64_CC_NE;
                            uint8_t cc = is_false_br ? (true_cc ^ 1u) : true_cc;
                            a64_b_cond_lbl(c, cc, br_lbl);
                        } else {
                            int ld = a64_t2_load_vs_f64_reg(c, lhs, A64_D0, A64_X8);
                            int rd = a64_t2_load_vs_f64_reg(c, rhs, A64_D1, A64_X9);
                            a64_fcmp_dd(c, ld, rd);
                            /* IEEE-754 NaN-exact branch: on NaN, NZCV = 0011 (N=0, Z=0, C=1, V=1) */
                            uint8_t true_cc = (op == OP_lt)                         ? A64_CC_MI
                                              : (op == OP_lte)                      ? A64_CC_LS
                                              : (op == OP_gt)                       ? A64_CC_GT
                                              : (op == OP_gte)                      ? A64_CC_GE
                                              : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                                                    : A64_CC_NE;
                            /* Notice: MI^1=PL, LS^1=HI, GT^1=LE, GE^1=LT, EQ^1=NE, NE^1=EQ —
                             * EVERY single inverted condition evaluates correctly under NZCV=0011 (NaN)!
                             *   NaN <  x (false): if_false -> PL (N==0 -> true, branches!)
                             *   NaN <= x (false): if_false -> HI (C==1 && Z==0 -> true, branches!)
                             *   NaN >  x (false): if_false -> LE (Z==1 || N!=V -> 0!=1 -> true, branches!)
                             *   NaN >= x (false): if_false -> LT (N!=V -> 0!=1 -> true, branches!)
                             *   NaN == x (false): if_false -> NE (Z==0 -> true, branches!)
                             *   NaN != x (true) : if_false -> EQ (Z==1 -> false, falls through!) */
                            uint8_t cc = is_false_br ? (true_cc ^ 1u) : true_cc;
                            a64_b_cond_lbl(c, cc, br_lbl);
                        }
                        a64_t2_release_vslot_reg(cu, lhs);
                        a64_t2_release_vslot_reg(cu, rhs);
                        cu->vs_depth = 0;
                        pos = after_br;
                        continue;
                    }
                    /* AC4: Zero-stack BORROW vs IMM_TAG(UNDEFINED/NULL/BOOL) & boxed compare+branch via a64_cmp_br_stub */
                    if (op == OP_strict_eq || op == OP_strict_neq) {
                        const A64T2VSlot *bv = NULL, *cv = NULL;
                        if (lhs->kind == A64_VS_BORROW && rhs->kind == A64_VS_IMM_TAG) {
                            bv = lhs;
                            cv = rhs;
                        } else if (rhs->kind == A64_VS_BORROW && lhs->kind == A64_VS_IMM_TAG) {
                            bv = rhs;
                            cv = lhs;
                        }
                        if (bv && bv->idx * 16u <= 496u &&
                            (cv->tag == JS_TAG_UNDEFINED || cv->tag == JS_TAG_NULL ||
                             cv->tag == JS_TAG_BOOL)) {
                            int is_false_br = (nop == OP_if_false8 || nop == OP_if_false);
                            int want_eq = (op == OP_strict_eq) ? !is_false_br : is_false_br;
                            uint32_t br_tgt = (uint32_t)tc_branch_target(bc, next_pos, nop);
                            uint32_t after_br = next_pos + (uint32_t)tc_opcode_size(nop);
                            while (cu->vs_depth > 2u)
                                a64_t2_flush_vs_bottom(cu, pos);
                            lhs = &cu->vs[0];
                            rhs = &cu->vs[1];
                            bv = (lhs->kind == A64_VS_BORROW) ? lhs : rhs;
                            cv = (lhs->kind == A64_VS_BORROW) ? rhs : lhs;
                            int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, br_tgt);
                            int breg = bv->is_arg ? A64_TJIT_ARG : A64_TJIT_LOC;
                            int64_t boff = (int64_t)(bv->idx * 16u);
                            a64_ldr32(c, A64_X8, breg, boff + 8);
                            a64_cmp_ri(c, 0, A64_X8, cv->tag);
                            if (cv->tag != JS_TAG_BOOL) {
                                a64_b_cond_lbl(c, want_eq ? A64_CC_EQ : A64_CC_NE, br_lbl);
                            } else {
                                int32_t fall_b = tb_new_label(c);
                                a64_b_cond_lbl(c, A64_CC_NE, want_eq ? fall_b : br_lbl);
                                a64_ldr32(c, A64_X9, breg, boff);
                                a64_cmp_ri(c, 0, A64_X9, (int32_t)cv->u64);
                                a64_b_cond_lbl(c, want_eq ? A64_CC_EQ : A64_CC_NE, br_lbl);
                                tb_bind_label(c, fall_b);
                            }
                            cu->vs_depth = 0;
                            pos = after_br;
                            continue;
                        }
                    }
                    {
                        uint8_t *cb_st = jrt ? tjit_a64_ensure_cmp_br_stub(jrt, op) : NULL;
                        if (cb_st) {
                            int is_false_br = (nop == OP_if_false8 || nop == OP_if_false);
                            uint32_t br_tgt = (uint32_t)tc_branch_target(bc, next_pos, nop);
                            uint32_t after_br = next_pos + (uint32_t)tc_opcode_size(nop);
                            a64_t2_flush_vs(cu, pos);
                            int32_t br_lbl = a64_t2_get_branch_target_lbl(cu, br_tgt);
                            int32_t fall_lbl = tb_new_label(c), non_i32_lbl = tb_new_label(c),
                                    post_slow_lbl = tb_new_label(c);
                            int32_t slow_lbl = a64_t2_add_cold(
                                cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, post_slow_lbl,
                                (void *)(uintptr_t)tjit_slow_binop, (uint32_t)op, 0, NULL);
                            uint8_t true_cc = (op == OP_lt)                         ? A64_CC_LT
                                              : (op == OP_lte)                      ? A64_CC_LE
                                              : (op == OP_gt)                       ? A64_CC_GT
                                              : (op == OP_gte)                      ? A64_CC_GE
                                              : (op == OP_eq || op == OP_strict_eq) ? A64_CC_EQ
                                                                                    : A64_CC_NE;
                            uint8_t taken_cc = is_false_br ? (true_cc ^ 1u) : true_cc;

                            a64_ldp_jsval(c, A64_X0, A64_X8, A64_TJIT_SP, -32);
                            a64_ldp_jsval(c, A64_X1, A64_X9, A64_TJIT_SP, -16);
                            a64_orr_rr(c, 0, A64_X10, A64_X8, A64_X9);
                            a64_cbnz_lbl(c, 0, A64_X10, non_i32_lbl);
                            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                            a64_cmp_rr(c, 0, A64_X0, A64_X1);
                            a64_b_cond_lbl(c, taken_cc, br_lbl);
                            a64_b_lbl(c, fall_lbl);

                            tb_bind_label(c, non_i32_lbl);
                            a64_mov_rr(c, 0, A64_X2, A64_X8);
                            a64_mov_rr(c, 0, A64_X3, A64_X9);
                            a64_call_stub_ptr(c, jrt, cb_st);
                            a64_cmp_ri(c, 0, A64_X0, 0);
                            a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                            a64_b_cond_lbl(c, is_false_br ? A64_CC_EQ : A64_CC_NE, br_lbl);
                            a64_b_lbl(c, fall_lbl);

                            tb_bind_label(c, post_slow_lbl);
                            a64_ldr32(c, A64_X0, A64_TJIT_SP, -16);
                            a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                            if (is_false_br)
                                a64_cbz_lbl(c, 0, A64_X0, br_lbl);
                            else
                                a64_cbnz_lbl(c, 0, A64_X0, br_lbl);

                            tb_bind_label(c, fall_lbl);
                            pos = after_br;
                            continue;
                        }
                    }
                }
            }
        }

        /* ---- Super-Instruction 2: Wrapping 32-bit `(i32 +/- i32) | 0` (1 AArch64 insn!) ---- */
        if ((op == OP_add || op == OP_sub) && cu->vs_depth >= 2u && next_pos + 2u <= bc_len &&
            cu->pc_labels[next_pos] < 0 &&
            !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
            bc[next_pos] == OP_push_0 && cu->pc_labels[next_pos + 1u] < 0 &&
            !(cu->boundaries[(next_pos + 1u) >> 3] & (1u << ((next_pos + 1u) & 7u))) &&
            bc[next_pos + 1u] == OP_or) {
            A64T2VSlot lhs = cu->vs[cu->vs_depth - 2u];
            A64T2VSlot rhs = cu->vs[cu->vs_depth - 1u];
            if (a64_t2_vs_is_i32(&lhs) && a64_t2_vs_is_i32(&rhs)) {
                int lr = a64_t2_load_vs_i32_reg(c, &lhs, A64_X8);
                if (rhs.kind == A64_VS_IMM_I32 && rhs.imm32 >= 0 && rhs.imm32 <= 4095) {
                    if (op == OP_add)
                        a64_add_ri(c, 0, A64_X8, lr, rhs.imm32);
                    else
                        a64_sub_ri(c, 0, A64_X8, lr, rhs.imm32);
                } else {
                    int rr = a64_t2_load_vs_i32_reg(c, &rhs, A64_X9);
                    if (op == OP_add)
                        a64_add_rr(c, 0, A64_X8, lr, rr);
                    else
                        a64_sub_rr(c, 0, A64_X8, lr, rr);
                }
                a64_t2_release_vslot_reg(cu, &lhs);
                a64_t2_release_vslot_reg(cu, &rhs);
                cu->vs_depth -= 2u;
                uint8_t dr = a64_t2_alloc_tmp_gpr(cu, pos);
                a64_mov_rr(c, 0, dr, A64_X8);
                a64_t2_push_tmp(cu, pos, A64_VS_TMP_I32, dr);
                pos = next_pos + 2u;
                continue;
            }
        }

        switch (op) {
        case OP_nop:
#ifdef QJS_DEBUGGER
        {
            a64_t2_flush_vs(cu, pos);
            int32_t nop_skip = tb_new_label(c);
            a64_ldr64(c, A64_X0, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X0, A64_X0, (int64_t)offsetof(JSRuntime, debugger));
            a64_cbz_lbl(c, 1, A64_X0, nop_skip);
            int nop_did = 0;
            int32_t nop_ok = tb_new_label(c);
            a64_mov_ri32(c, A64_X1, (int32_t)pos);
            a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_debug_nop, 0, &nop_did);
            a64_cbz_lbl(c, 0, A64_X0, nop_ok);
            a64_cmp_ri(c, 0, A64_X0, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, cu->exit_return_lbl);
            a64_b_lbl(c, cu->exit_exception_lbl);
            tb_bind_label(c, nop_ok);
            if (nop_did) {
                uint8_t saved_lp1 = cu->cur_lp1;
                cu->cur_lp1 = 0; /* var_buf is already authoritative after synced helper */
                int32_t rel_deopt = a64_t2_add_deopt(cu, next_pos);
                cu->cur_lp1 = saved_lp1;
                a64_t2_emit_loop_preload_and_guards(c, &cu->loops[saved_lp1 - 1u], rel_deopt);
            }
            tb_bind_label(c, nop_skip);
        }
#endif
        break;

        /* ---- Constants & Immediates (0-instruction VStack push + LICM-2 Float64 Constant Hit!) ---- */
        case OP_push_minus1:
        case OP_push_0:
        case OP_push_1:
        case OP_push_2:
        case OP_push_3:
        case OP_push_4:
        case OP_push_5:
        case OP_push_6:
        case OP_push_7:
            a64_t2_push_imm_i32(cu, pos, op - OP_push_0);
            break;
        case OP_push_i8:
            a64_t2_push_imm_i32(cu, pos, (int8_t)bc[pos + 1]);
            break;
        case OP_push_i16:
            a64_t2_push_imm_i32(cu, pos, (int16_t)get_u16(bc + pos + 1));
            break;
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
                    int32_t b_slow = a64_t2_add_cold(
                        cu, A64_T2_COLD_HELPER2_U32, pos, next_pos + 1u, b_done,
                        (void *)(uintptr_t)tjit_slow_get_field, atom, (uint32_t)is_f2 | 2u, NULL);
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
                    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_ST,
                                  (int32_t)offsetof(TJitState, this_obj));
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
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
                if (!(cu->borrow_push_pcs && cu->borrow_push_pcs[pos]))
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
            } else {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_push_this, 0, 0, NULL);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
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
                    int32_t deopt_lbl =
                        a64_t2_vs_is_i32_kt(cu, pos, &top) ? -1 : a64_t2_add_deopt(cu, pos);
                    int src_r =
                        a64_t2_load_vs_i32_spec(cu, pos, c, &top, A64_X11, A64_X9, deopt_lbl);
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
                if (a64_t2_vs_is_i32(&top) || a64_t2_vs_is_f64(&top) ||
                    top.kind == A64_VS_TMP_BOOL) {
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
                (cu->loops[cu->cur_lp1 - 1u].pure_i32_arr ||
                 cu->loops[cu->cur_lp1 - 1u].pure_f64_arr) &&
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
            int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                               (void *)(uintptr_t)tjit_slow_inc_dec_loc, idx,
                                               (uint32_t)is_dec, NULL);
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
                        int lr =
                            a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
                        if (rhs.kind == A64_VS_IMM_I32 && rhs.imm32 >= 0 && rhs.imm32 <= 4095) {
                            if (op == OP_add)
                                a64_adds_ri32(c, A64_X10, lr, rhs.imm32);
                            else
                                a64_subs_ri32(c, A64_X10, lr, rhs.imm32);
                        } else {
                            int rr = a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11,
                                                             deopt_lbl);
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
                            if ((lhs.imm32 != 0 || rhs.imm32 >= 0) &&
                                (rhs.imm32 != 0 || lhs.imm32 >= 0) && prod >= INT32_MIN &&
                                prod <= INT32_MAX) {
                                cu->vs_depth -= 2u;
                                a64_t2_push_imm_i32(cu, pos, (int32_t)prod);
                                break;
                            }
                        }
                        int32_t deopt_lbl = a64_t2_add_deopt(cu, pos);
                        int32_t ok_mul = tb_new_label(c);
                        int lr =
                            a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
                        int rr =
                            a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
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
                        int lr =
                            a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
                        int rr =
                            a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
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
                    if (op == OP_and || op == OP_or || op == OP_xor || op == OP_shl ||
                        op == OP_sar ||
                        (op == OP_shr && rhs.kind == A64_VS_IMM_I32 && (rhs.imm32 & 31) != 0)) {
                        int need_d = !a64_t2_vs_is_i32_kt(cu, pos, &lhs) ||
                                     !a64_t2_vs_is_i32_kt(cu, pos, &rhs);
                        int32_t deopt_lbl = need_d ? a64_t2_add_deopt(cu, pos) : -1;
                        int lr =
                            a64_t2_load_vs_i32_spec(cu, pos, c, &lhs, A64_X8, A64_X11, deopt_lbl);
                        if ((op == OP_shl || op == OP_sar || op == OP_shr) &&
                            rhs.kind == A64_VS_IMM_I32) {
                            int sh = rhs.imm32 & 31;
                            if (op == OP_shl)
                                a64_lsl_ri(c, 0, A64_X10, lr, sh);
                            else if (op == OP_sar)
                                a64_asr_ri(c, 0, A64_X10, lr, sh);
                            else
                                a64_lsr_ri(c, 0, A64_X10, lr, sh);
                        } else {
                            int rr = a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11,
                                                             deopt_lbl);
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
                        int rr =
                            a64_t2_load_vs_i32_spec(cu, pos, c, &rhs, A64_X9, A64_X11, deopt_lbl);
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
            uint8_t ck = (fn == (void *)(uintptr_t)tjit_slow_binop) ? A64_T2_COLD_HELPER0_U32
                                                                    : A64_T2_COLD_HELPER0;
            int32_t slow_lbl =
                a64_t2_add_cold(cu, ck, pos, next_pos, cont_lbl, fn, (uint32_t)op, 0, NULL);

            a64_ldp_jsval(c, A64_X0, A64_X8, A64_TJIT_SP, -32);
            a64_ldp_jsval(c, A64_X1, A64_X9, A64_TJIT_SP, -16);
            if (op == OP_add || op == OP_sub || op == OP_mul || op == OP_div) {
                int32_t try_f64 = tb_new_label(c), do_f64 = tb_new_label(c),
                        rhs_f64 = tb_new_label(c);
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
                                    if (li < (uint32_t)b->var_count &&
                                        !a64_t2_find_pin(cu, 0, li) && jp < bc_len &&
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
                                    if (li < (uint32_t)b->var_count &&
                                        !a64_t2_find_pin(cu, 0, li) && jp < bc_len &&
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
                                cu->boundaries[fuse_join_pc >> 3] |=
                                    (uint8_t)(1u << (fuse_join_pc & 7u));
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
                                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP,
                                           (fuse_mode == 2) ? 48 : 32);
                                a64_b_lbl(c, fuse_lbl);

                                tb_bind_label(c, chk_l3);
                                a64_cmp_ri(c, 0, A64_X12, 3);
                                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                                a64_cmp_ri(c, 1, A64_X14, 0);
                                a64_b_cond_lbl(c, A64_CC_LT, slow_lbl);
                                a64_ldr32(c, A64_X13, A64_X10,
                                          (int64_t)(offsetof(JSBigInt, tab) + 8));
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
                                a64_str32(c, A64_X13, A64_X10,
                                          (int64_t)(offsetof(JSBigInt, tab) + 8));
                                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP,
                                           (fuse_mode == 2) ? 48 : 32);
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
            int32_t slow_lbl =
                a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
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
            int32_t slow_lbl =
                a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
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
                    int sr = (top.kind == A64_VS_TMP_BOOL)
                                 ? top.reg
                                 : a64_t2_load_vs_i32_reg(c, &top, A64_X8);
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
                    int sr = (top.kind == A64_VS_TMP_BOOL)
                                 ? top.reg
                                 : a64_t2_load_vs_i32_reg(c, &top, A64_X8);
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
        case OP_get_field:
        case OP_get_field2: {
            uint32_t atom = get_u32(bc + pos + 1);
            int is_f2 = (op == OP_get_field2);
#ifdef QJS_PROPERTY_IC
            if (is_f2 && next_pos < bc_len &&
                !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u)))) {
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
                                    a64_ldp_jsval(c, A64_X8, A64_X9, breg,
                                                  (int32_t)(recv.idx * 16u));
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
                            int fuse_drop =
                                (after_cm + 1u < bc_len && bc[after_cm] == OP_drop &&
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
                                        a64_ldp_jsval(c, A64_X8, A64_X9, breg,
                                                      (int32_t)(recv.idx * 16u));
                                        a64_cmn_ri(c, 0, A64_X9, 1);
                                        a64_b_cond_lbl(c, A64_CC_NE, push_miss);
                                    }
                                    if (arg_mode == 1) {
                                        const A64T2PinSlot *aps =
                                            a64_t2_find_pin(cu, abase_is_arg, aloc);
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
                                            a64_ldp_jsval(c, A64_X0, A64_X1, abreg,
                                                          (int32_t)(aloc * 16u));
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
            JSPropertyICSite *site =
                (ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED)
                    ? tc_compile_ic_site(ctx, b, bc + pos)
                    : NULL;
            /* LICM-3 Fast Path: Receiver is A64_VS_PIN_OBJ with preheader-verified hoist_shape! */
            if (!is_f2 && cu->vs_depth >= 1u && cu->vs[cu->vs_depth - 1u].kind == A64_VS_PIN_OBJ &&
                site && !site->megamorphic && site->count == 1 && site->primary.kind == JS_IC_OWN &&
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
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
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
            int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                               (void *)(uintptr_t)tjit_slow_get_field, atom,
                                               (uint32_t)is_f2, NULL);
#ifdef QJS_PROPERTY_IC
            uint8_t *pget_stub =
                (ctx->rt->property_ic_mode == 1) ? tjit_a64_ensure_poly_get_stub(jrt) : NULL;
            if (ctx->rt->property_ic_mode == 1) {
                int32_t poly_lbl = slow_lbl;
                if (pget_stub) {
                    poly_lbl =
                        a64_t2_add_cold(cu, A64_T2_COLD_POLY_GET, pos, next_pos, cont_lbl,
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
                    int a64_hmega_hint =
                        site->megamorphic ? tjit_ic_has_homo_mega(site, JS_IC_OWN) : 0;
                    int a64_raw_nsec =
                        (!site->megamorphic && site->count >= 2 && site->secondary != NULL)
                            ? (int)(site->count - 1)
                            : 0;
                    int a64_same_own4 =
                        (a64_raw_nsec >= 4 && a64_raw_nsec <= 15 &&
                         site->primary.kind == JS_IC_OWN && site->primary.slot < 254u);
                    for (int sk4 = 0; a64_same_own4 && sk4 < a64_raw_nsec; sk4++) {
                        if (site->secondary[sk4].kind != JS_IC_OWN ||
                            site->secondary[sk4].slot != site->primary.slot)
                            a64_same_own4 = 0;
                    }
                    if (a64_hmega_hint > 0 || a64_same_own4) {
                        uint32_t hslot = (a64_hmega_hint > 0) ? (uint32_t)(a64_hmega_hint - 1)
                                                              : site->primary.slot;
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
                                   (int64_t)offsetof(JSShape, hash_table) + 4 +
                                       (int64_t)(hslot * 8u));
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
                        int has_unset_way =
                            (site->count >= 1 && site->primary.kind == JS_IC_UNSET) ? 1 : 0;
                        int has_proto_way =
                            (site->count >= 1 && site->primary.kind == JS_IC_PROTO) ? 1 : 0;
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

                        a64_ldr64(c, A64_X12, A64_X11,
                                  (int64_t)offsetof(JSPropertyICSite, primary.shape));
                        a64_cmp_rr(c, 1, A64_X10, A64_X12);
                        a64_b_cond_lbl(c, A64_CC_NE, try_sec_lbl);
                        a64_mov_rr(c, 1, A64_X12, A64_X11);
                        a64_b_lbl(c, way_hit_lbl);

                        if (inl_nsec > 0) {
                            int32_t sw1_lbl = (inl_nsec >= 2) ? tb_new_label(c) : -1;
                            tb_bind_label(c, try_sec_lbl);
                            a64_ldrb(c, A64_X13, A64_X11,
                                     (int64_t)offsetof(JSPropertyICSite, count));
                            a64_cmp_ri(c, 0, A64_X13, 2);
                            a64_b_cond_lbl(c, A64_CC_LO, poly_lbl);
                            a64_ldr64(c, A64_X12, A64_X11,
                                      (int64_t)offsetof(JSPropertyICSite, secondary));
                            a64_cbz_lbl(c, 1, A64_X12, poly_lbl);
                            a64_ldr64(c, A64_X14, A64_X12,
                                      (int64_t)offsetof(JSPropertyICWay, shape));
                            a64_cmp_rr(c, 1, A64_X10, A64_X14);
                            a64_b_cond_lbl(c, A64_CC_EQ, way_hit_lbl);
                            if (inl_nsec >= 2) {
                                a64_cmp_ri(c, 0, A64_X13, 3);
                                a64_b_cond_lbl(c, A64_CC_LO, poly_lbl);
                                a64_ldr64(c, A64_X14, A64_X12,
                                          (int64_t)(sizeof(JSPropertyICWay) +
                                                    offsetof(JSPropertyICWay, shape)));
                                a64_cmp_rr(c, 1, A64_X10, A64_X14);
                                if (inl_nsec == 2) {
                                    a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                                    a64_add_ri(c, 1, A64_X12, A64_X12,
                                               (int64_t)sizeof(JSPropertyICWay));
                                } else {
                                    a64_b_cond_lbl(c, A64_CC_EQ, sw1_lbl);
                                    a64_cmp_ri(c, 0, A64_X13, 4);
                                    a64_b_cond_lbl(c, A64_CC_LO, poly_lbl);
                                    a64_ldr64(c, A64_X14, A64_X12,
                                              (int64_t)(2 * sizeof(JSPropertyICWay) +
                                                        offsetof(JSPropertyICWay, shape)));
                                    a64_cmp_rr(c, 1, A64_X10, A64_X14);
                                    a64_b_cond_lbl(c, A64_CC_NE, poly_lbl);
                                    a64_add_ri(c, 1, A64_X12, A64_X12,
                                               (int64_t)sizeof(JSPropertyICWay));
                                    tb_bind_label(c, sw1_lbl);
                                    a64_add_ri(c, 1, A64_X12, A64_X12,
                                               (int64_t)sizeof(JSPropertyICWay));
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
                            a64_mov_ri64(c, A64_X14,
                                         (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
                            a64_ldr64(c, A64_X14, A64_X14, 0);
                            a64_cbz_lbl(c, 1, A64_X14, poly_lbl);
                            a64_ldr64(c, A64_X15, A64_X12,
                                      (int64_t)offsetof(JSPropertyICWay, epoch));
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
                            a64_ldr64(c, A64_X15, A64_X12,
                                      (int64_t)offsetof(JSPropertyICWay, holder));
                            a64_cbz_lbl(c, 1, A64_X15, poly_lbl);
                            a64_ldr64(c, A64_X15, A64_X15, (int64_t)offsetof(JSObject, prop));
                            a64_ldr32(c, A64_X14, A64_X12,
                                      (int64_t)offsetof(JSPropertyICWay, slot));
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
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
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
            JSPropertyICSite *site =
                (ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED)
                    ? tc_compile_ic_site(ctx, b, bc + pos)
                    : NULL;
            /* LICM-3 Fast Path: Receiver is A64_VS_PIN_OBJ with preheader-verified hoist_shape + unboxed val! */
            if (cu->vs_depth >= 2u && cu->vs[cu->vs_depth - 2u].kind == A64_VS_PIN_OBJ &&
                (a64_t2_vs_is_i32(&cu->vs[cu->vs_depth - 1u]) ||
                 a64_t2_vs_is_f64(&cu->vs[cu->vs_depth - 1u]) ||
                 cu->vs[cu->vs_depth - 1u].kind == A64_VS_TMP_BOOL) &&
                site && !site->megamorphic && site->count == 1 &&
                site->primary.kind == JS_IC_REPLACE && site->primary.shape != NULL) {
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
            int32_t slow_lbl =
                a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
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
                        int ir =
                            a64_t2_load_vs_i32_spec(cu, pos, c, &idxv, A64_X8, A64_X14, deopt_lbl);
                        a64_ldr32(c, A64_X11, ps->reg, (int64_t)offsetof(JSObject, u.array.count));
                        a64_cmp_rr(c, 0, ir, A64_X11);
                        a64_b_cond_lbl(c, A64_CC_HS, deopt_lbl);
                        a64_uxtw(c, A64_X9, ir);
                        if (ps->hoist_fast_arr == 1u) {
                            int32_t is_f = tb_new_label(c), num_ok = tb_new_label(c);
                            a64_ldr64(c, A64_X10, ps->reg,
                                      (int64_t)offsetof(JSObject, u.array.u.values));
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
                            a64_ldr64(c, A64_X10, ps->reg,
                                      (int64_t)offsetof(JSObject, u.array.u.values));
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
                            a64_ldr64(c, A64_X10, ps->reg,
                                      (int64_t)offsetof(JSObject, u.array.u.ptr));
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
                    if (next_pos < bc_len && bc[next_pos] == OP_add_loc &&
                        cu->pc_labels[next_pos] < 0 &&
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
                                a64_stp_jsval(c, aps->reg, A64_XZR, A64_TJIT_LOC,
                                              (int32_t)(aidx * 16u));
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
                                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_LOC,
                                              (int32_t)(aidx * 16u));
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
                    a64_ldr64(c, A64_X10, ps->reg,
                              (int64_t)offsetof(JSObject, u.array.u.double_ptr));
                    a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
                    a64_ldr64(c, A64_X0, A64_X10, 0);
                    a64_mov_ri64(c, A64_X1, JS_TAG_FLOAT64);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_b_lbl(c, ge_done);

                    tb_bind_label(c, ge_i32);
                    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT32_ARRAY);
                    a64_b_cond_lbl(c, A64_CC_NE, ge_u8);
                    a64_ldr64(c, A64_X10, ps->reg,
                              (int64_t)offsetof(JSObject, u.array.u.int32_ptr));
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
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                        a64_ldrb(c, A64_X0, A64_X10, 0);
                        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, ge_done);
                        tb_bind_label(c, ge_u32);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT32_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, ge_i8);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint32_ptr));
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
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.int8_ptr));
                        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                        a64_ldrb(c, A64_X0, A64_X10, 0);
                        a64_sxtb(c, 0, A64_X0, A64_X0);
                        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, ge_done);
                        tb_bind_label(c, ge_u16);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT16_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, ge_i16);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
                        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                        a64_ldrh(c, A64_X0, A64_X10, 0);
                        a64_stp_jsval(c, A64_X0, A64_XZR, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, ge_done);
                        tb_bind_label(c, ge_i16);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.int16_ptr));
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
                    a64_ldr64(c, A64_X10, A64_X12,
                              (int64_t)offsetof(JSObject, u.array.u.double_ptr));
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
            int32_t slow_lbl =
                a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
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
                    a64_ldp_jsval(c, A64_X0, A64_X9, A64_TJIT_ST,
                                  (int32_t)offsetof(TJitState, this_obj));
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
                        a64_ldr32(c, A64_X14, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u1.size));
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
                        a64_ldr64(c, A64_X15, A64_TJIT_CTX,
                                  (int64_t)offsetof(JSContext, array_shape));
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
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.values));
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
                            a64_ldr64(c, A64_X10, ps->reg,
                                      (int64_t)offsetof(JSObject, u.array.u.ptr));
                            a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                            a64_fstr32(c, A64_D0, A64_X10, 0);
                        } else if (a64_t2_vs_is_i32(&valv)) {
                            int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X8);
                            a64_scvtf_sx32(c, A64_D0, vr);
                            a64_ldr64(c, A64_X10, ps->reg,
                                      (int64_t)offsetof(JSObject, u.array.u.ptr));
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
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.double_ptr));
                        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 3);
                        a64_fstr64(c, vd, A64_X10, 0);
                    } else if (a64_t2_vs_is_i32(&valv)) {
                        int vr = a64_t2_load_vs_i32_reg(c, &valv, A64_X8);
                        a64_scvtf_dx32(c, A64_D0, vr);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.double_ptr));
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
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.int32_ptr));
                        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 2);
                        a64_str32(c, vr, A64_X10, 0);
                        a64_b_lbl(c, pe_done);

                        tb_bind_label(c, pe_u8);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT8_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_EQ, pe_u8_ok);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT8_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, pe_u16);
                        tb_bind_label(c, pe_u8_ok);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
                        a64_add_rr(c, 1, A64_X10, A64_X10, A64_X9);
                        a64_strb(c, vr, A64_X10, 0);
                        a64_b_lbl(c, pe_done);

                        tb_bind_label(c, pe_u16);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_UINT16_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_EQ, pe_u16_ok);
                        a64_cmp_ri(c, 0, A64_X11, JS_CLASS_INT16_ARRAY);
                        a64_b_cond_lbl(c, A64_CC_NE, pe_u8c);
                        tb_bind_label(c, pe_u16_ok);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint16_ptr));
                        a64_add_ext64(c, A64_X10, A64_X10, A64_X9, 1);
                        a64_strh(c, vr, A64_X10, 0);
                        a64_b_lbl(c, pe_done);

                        tb_bind_label(c, pe_u8c);
                        a64_cmp_ri(c, 0, vr, 0);
                        a64_csel(c, 0, A64_X13, A64_XZR, vr, A64_CC_LT);
                        a64_mov_ri32(c, A64_X14, 255);
                        a64_cmp_ri(c, 0, A64_X13, 255);
                        a64_csel(c, 0, A64_X13, A64_X14, A64_X13, A64_CC_GT);
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.uint8_ptr));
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
                        a64_ldr32(c, A64_X14, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u1.size));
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
                        a64_ldr64(c, A64_X15, A64_TJIT_CTX,
                                  (int64_t)offsetof(JSContext, array_shape));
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
                        a64_ldr64(c, A64_X10, ps->reg,
                                  (int64_t)offsetof(JSObject, u.array.u.values));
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
            int32_t pe_u8_lbl = tb_new_label(c), pe_u8c_lbl = tb_new_label(c),
                    pe_ta_done = tb_new_label(c);
            int32_t slow_lbl =
                a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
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
                int32_t pe_f64_s = tb_new_label(c), vf32_f = tb_new_label(c),
                        vf32_st = tb_new_label(c);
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
                a64_stp_jsval(c, A64_XZR, A64_X1, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, result));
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
            uint32_t argc = (op >= OP_call0 && op <= OP_call3) ? (uint32_t)(op - OP_call0)
                                                               : get_u16(bc + pos + 1);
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
                if (cu->has_self_fast_entry && cu->self_call_modes &&
                    cu->self_call_modes[pos] != 0u && !is_m) {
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
                    (void)a64_t2_try_emit_inline_call(cu, cic, argc, is_m, inl_miss_lbl,
                                                      call_done_lbl);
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
                if (cu->has_self_fast_entry && cu->self_call_modes &&
                    cu->self_call_modes[pos] != 0u && !is_m) {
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
                    (void)a64_t2_try_emit_inline_call(cu, cic, argc, is_m, tc_inl_miss,
                                                      tc_done_lbl);
                    tb_bind_label(c, tc_inl_miss);
                }
                (void)a64_t2_try_emit_poly_call_ic(cu, pos, cic, argc, call_mode, tc_fb_lbl,
                                                   tc_done_lbl);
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
                if (jrt->ctor_pool && jrt->ctor_pool_next < 32768u &&
                    cu->jc->ctor_ic_cnt < 65535u) {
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
                                          cu->live_var_refs ? (uint32_t)b->closure_var_count : 0u,
                                          cc);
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
                    if ((cu->boundaries[np_i >> 3] & (1u << (np_i & 7u))) ||
                        cu->pc_labels[np_i] >= 0)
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
                        (cu->boundaries[peq >> 3] & (1u << (peq & 7u))) ||
                        cu->pc_labels[peq] >= 0 ||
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
                    a64_b_cond_lbl(c, A64_CC_NE,
                                   def_lbl); /* catches NaN (Z=0), out-of-range & fractions */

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
                                        a64_b_cond_lbl(
                                            c, A64_CC_EQ,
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
                if (top.kind == A64_VS_IMM_I32 || top.kind == A64_VS_IMM_TAG ||
                    top.kind == A64_VS_IMM_F64 || top.kind == A64_VS_PIN_I32 ||
                    top.kind == A64_VS_PIN_F64 || top.kind == A64_VS_PIN_OBJ ||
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
                if ((cop == OP_lt || cop == OP_lte || cop == OP_gt || cop == OP_gte) &&
                    bpos < bc_len && cu->pc_labels[bpos] < 0 &&
                    !(cu->boundaries[bpos >> 3] & (1u << (bpos & 7u))) &&
                    (bc[bpos] == OP_if_false8 || bc[bpos] == OP_if_false ||
                     bc[bpos] == OP_if_true8 || bc[bpos] == OP_if_true)) {
                    uint32_t vri = (op == OP_get_var_ref) ? get_u16(bc + pos + 1)
                                                          : (uint32_t)(op - OP_get_var_ref0);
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

        default:
        a64_t2_default_op: {
            /* Flush VStack (and sync dirty loop registers around C helpers!) for remaining opcodes */
            a64_t2_flush_vs(cu, pos);
            int sync_lp = (cu->cur_lp1 > 0);
            int did_helper = 0;
            switch (op) {
            case OP_nip:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X8);
                break;
            case OP_nip1:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X8);
                break;
            case OP_dup1:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            case OP_dup2:
                for (int k = 0; k < 2; k++) {
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32 + k * 16);
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, k * 16);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                break;
            case OP_dup3:
                for (int k = 0; k < 3; k++) {
                    a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48 + k * 16);
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, k * 16);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 48);
                break;
            case OP_insert2:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            case OP_insert4:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                for (int k = -1; k >= -3; k--) {
                    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, (k - 1) * 16);
                    a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, k * 16);
                }
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X10);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            case OP_swap2:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -64);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                break;
            case OP_perm3:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                break;
            case OP_perm4:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -64);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -64);
                break;
            case OP_perm5:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -32);
                for (int k = -2; k >= -4; k--) {
                    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, (k - 1) * 16);
                    a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, k * 16);
                }
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -80);
                break;
            case OP_rot3l:
            case OP_rot4l:
            case OP_rot5l: {
                int n = (op == OP_rot3l) ? 3 : ((op == OP_rot4l) ? 4 : 5);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -n * 16);
                for (int k = -n; k < -1; k++) {
                    a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, (k + 1) * 16);
                    a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, k * 16);
                }
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                break;
            }
            case OP_rot3r:
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -48);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -32);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -48);
                break;

            case OP_set_loc_uninitialized: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t disp = (int32_t)(idx * 16u);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, disp);
                a64_mov_ri64(c, A64_X8, JS_TAG_UNINITIALIZED);
                a64_stp_jsval(c, A64_XZR, A64_X8, A64_TJIT_LOC, disp);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X9);
                break;
            }
            case OP_get_loc_check: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_loc_check, idx, 0u, NULL);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, (int32_t)(idx * 16u));
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                if (a64_t2_is_self_callee_push_pc(cu, pos)) {
                    a64_t2_emit_self_callee_push_x0_x1(cu);
                } else {
                    a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_put_loc_check: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t disp = (int32_t)(idx * 16u);
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_loc_check, idx, 1u, NULL);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_LOC, disp);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_LOC, disp);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X10);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_put_loc_check_init: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t disp = (int32_t)(idx * 16u);
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER2_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_loc_check, idx, 2u, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_LOC, disp + 8);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_ldp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_LOC, disp);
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
                if (op != OP_get_var_ref_check && !a64_t2_is_self_callee_push_pc(cu, pos) &&
                    !(cu->borrow_push_pcs && cu->borrow_push_pcs[pos]) && next_pos + 1u < bc_len &&
                    cu->pc_labels[next_pos] < 0 &&
                    !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                    (bc[next_pos] == OP_get_length ||
                     (next_pos + 5u < bc_len && bc[next_pos] == OP_get_field &&
                      get_u32(bc + next_pos + 1u) == JS_ATOM_length))) {
                    uint32_t after_gf = next_pos + ((bc[next_pos] == OP_get_length) ? 1u : 5u);
                    if (!cu->cur_lp1 || after_gf < cu->loops[cu->cur_lp1 - 1u].end_pc) {
                        if (cu->pc_labels[after_gf] < 0)
                            cu->pc_labels[after_gf] = tb_new_label(c);
                        cu->boundaries[after_gf >> 3] |= (uint8_t)(1u << (after_gf & 7u));
                        int32_t vlen_miss = tb_new_label(c);
                        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                        a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
                        a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                        a64_add_ri(c, 0, A64_X8, A64_X1, 7);
                        a64_cmp_ri(c, 0, A64_X8, 1);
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
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                        (void *)(uintptr_t)tjit_slow_var_ref_tdz, idx, 0, NULL);
                    a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                }
                if (a64_t2_is_self_callee_push_pc(cu, pos)) {
                    a64_t2_emit_self_callee_push_x0_x1(cu);
                } else {
                    if (!(cu->borrow_push_pcs && cu->borrow_push_pcs[pos]))
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                }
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
                int is_set =
                    (op == OP_set_var_ref || (op >= OP_set_var_ref0 && op <= OP_set_var_ref3));
                uint32_t idx = (op == OP_put_var_ref || op == OP_set_var_ref)
                                   ? get_u16(bc + pos + 1)
                                   : (is_set ? (uint32_t)(op - OP_set_var_ref0)
                                             : (uint32_t)(op - OP_put_var_ref0));
                a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
                a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -16);
                if (is_set)
                    a64_emit_jsval_dup_inline(c, A64_X8, A64_X10, A64_X11);
                else
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                a64_stp_jsval(c, A64_X8, A64_X10, A64_X9, 0);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X11);
                break;
            }
            case OP_put_var_ref_check:
            case OP_put_var_ref_check_init: {
                uint32_t idx = get_u16(bc + pos + 1);
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_tdz =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_var_ref_tdz, idx, 0, NULL);
                a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)(idx * 8u));
                a64_ldr64(c, A64_X9, A64_X9, (int64_t)offsetof(JSVarRef, pvalue));
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_X9, 0);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNINITIALIZED);
                if (op == OP_put_var_ref_check) {
                    a64_b_cond_lbl(c, A64_CC_EQ, slow_tdz);
                    a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -16);
                    a64_stp_jsval(c, A64_X8, A64_X10, A64_X9, 0);
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X11);
                } else {
                    a64_b_cond_lbl(c, A64_CC_NE, slow_tdz);
                    a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, -16);
                    a64_stp_jsval(c, A64_X8, A64_X10, A64_X9, 0);
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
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
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER3_VAR, pos, next_pos, cont_lbl,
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
                    if (a64_t2_is_self_callee_push_pc(cu, pos)) {
                        a64_t2_emit_self_callee_push_x0_x1(cu);
                    } else {
                        a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    }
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
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER3_VAR, pos, next_pos, cont_lbl,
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
                    a64_ldr32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
                    a64_cmp_ri(c, 0, A64_X8, 1);
                    a64_b_cond_lbl(c, A64_CC_LE, slow_lbl);
                    a64_sub_ri(c, 0, A64_X8, A64_X8, 1);
                    a64_str32(c, A64_X8, A64_X0, A64_QJS_REF_COUNT_OFF);
                    tb_bind_label(c, w_ok);
                    a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    a64_ldp_jsval(c, A64_X8, A64_X10, A64_TJIT_SP, 0);
                    a64_stp_jsval(c, A64_X8, A64_X10, A64_X9, 0);
                } else {
                    a64_b_lbl(c, slow_lbl);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_pow:
                a64_mov_ri32(c, A64_X1, OP_pow);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_binop, 1,
                                          &did_helper);
                break;
            case OP_plus: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl = a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                                   (void *)(uintptr_t)tjit_slow_plus, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cbz_lbl(c, 0, A64_X1, cont_lbl);
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_is_undefined:
            case OP_is_null:
            case OP_is_undefined_or_null: {
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                if (op == OP_is_undefined_or_null) {
                    a64_sub_ri(c, 0, A64_X8, A64_X1, JS_TAG_NULL);
                    a64_cmp_ri(c, 0, A64_X8, 1);
                    a64_cset(c, 0, A64_X8, A64_CC_LS);
                } else {
                    a64_cmp_ri(c, 0, A64_X1,
                               (op == OP_is_undefined) ? JS_TAG_UNDEFINED : JS_TAG_NULL);
                    a64_cset(c, 0, A64_X8, A64_CC_EQ);
                }
                a64_mov_ri64(c, A64_X9, JS_TAG_BOOL);
                a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X10);
                break;
            }
            case OP_typeof: {
                if (next_pos + 5u < bc_len &&
                    !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                    bc[next_pos] == OP_push_atom_value &&
                    !(cu->boundaries[(next_pos + 5u) >> 3] & (1u << ((next_pos + 5u) & 7u)))) {
                    int cop2 = bc[next_pos + 5u];
                    uint32_t t_atom = get_u32(bc + next_pos + 1u);
                    if ((cop2 == OP_strict_eq || cop2 == OP_strict_neq || cop2 == OP_eq ||
                         cop2 == OP_neq) &&
                        (t_atom == JS_ATOM_string || t_atom == JS_ATOM_number ||
                         t_atom == JS_ATOM_boolean || t_atom == JS_ATOM_symbol ||
                         t_atom == JS_ATOM_bigint || t_atom == JS_ATOM_undefined)) {
                        int is_neq = (cop2 == OP_strict_neq || cop2 == OP_neq);
                        size_t hdda_o = tjit_bf_layout()->obj_htmldda_off;
                        uint8_t hdda_m = tjit_bf_layout()->obj_htmldda_mask;
                        int32_t tf_t = tb_new_label(c), tf_f = tb_new_label(c),
                                tf_done = tb_new_label(c);
                        a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, -16);
                        if (t_atom == JS_ATOM_number) {
                            a64_cbz_lbl(c, 0, A64_X1, tf_t);
                            a64_cmp_ri(c, 0, A64_X1, JS_TAG_FLOAT64);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else if (t_atom == JS_ATOM_string) {
                            a64_cmn_ri(c, 0, A64_X1, -JS_TAG_STRING);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_cmn_ri(c, 0, A64_X1, -JS_TAG_STRING_ROPE);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else if (t_atom == JS_ATOM_boolean) {
                            a64_cmp_ri(c, 0, A64_X1, JS_TAG_BOOL);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else if (t_atom == JS_ATOM_symbol) {
                            a64_cmn_ri(c, 0, A64_X1, -JS_TAG_SYMBOL);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else if (t_atom == JS_ATOM_bigint) {
                            a64_cmp_ri(c, 0, A64_X1, JS_TAG_SHORT_BIG_INT);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_cmn_ri(c, 0, A64_X1, -JS_TAG_BIG_INT);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            a64_b_lbl(c, tf_f);
                        } else {
                            a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
                            a64_b_cond_lbl(c, A64_CC_EQ, tf_t);
                            if (hdda_m) {
                                a64_cmn_ri(c, 0, A64_X1, 1);
                                a64_b_cond_lbl(c, A64_CC_NE, tf_f);
                                a64_ldrb(c, A64_X4, A64_X0, (int64_t)hdda_o);
                                a64_mov_ri32(c, A64_X5, hdda_m);
                                a64_tst_rr(c, 0, A64_X4, A64_X5);
                                a64_b_cond_lbl(c, A64_CC_NE, tf_t);
                            }
                            a64_b_lbl(c, tf_f);
                        }
                        tb_bind_label(c, tf_t);
                        a64_mov_ri32(c, A64_X8, is_neq ? 0 : 1);
                        a64_b_lbl(c, tf_done);
                        tb_bind_label(c, tf_f);
                        a64_mov_ri32(c, A64_X8, is_neq ? 1 : 0);
                        tb_bind_label(c, tf_done);
                        a64_mov_ri64(c, A64_X9, JS_TAG_BOOL);
                        a64_stp_jsval(c, A64_X8, A64_X9, A64_TJIT_SP, -16);
                        next_pos += 6u;
                        a64_t2_emit_free_jsval(cu, pos, next_pos, A64_X0, A64_X1, A64_X10);
                        break;
                    }
                }
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_typeof, 1,
                                          &did_helper);
                break;
            }
            case OP_typeof_is_undefined:
            case OP_typeof_is_function:
                a64_mov_ri32(c, A64_X1, (op == OP_typeof_is_function) ? 1 : 0);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_typeof_is, 1,
                                          &did_helper);
                break;
            case OP_in: {
                uint8_t *in_st = jrt ? tjit_a64_ensure_in_fast_stub(jrt) : NULL;
                if (in_st) {
                    int32_t cont_lbl = tb_new_label(c);
                    int32_t slow_lbl =
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                        (void *)(uintptr_t)tjit_slow_in, 0, 0, NULL);
                    a64_call_stub_ptr(c, jrt, in_st);
                    a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                    tb_bind_label(c, cont_lbl);
                    break;
                }
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_in, 1, &did_helper);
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
                    int32_t io_sl =
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_PTR, pos, next_pos, io_ok,
                                        (void *)(uintptr_t)tjit_slow_instanceof, 0, 0, io_c);
                    a64_emit_inline_instanceof_ic(c, ctx, io_c, io_sl, io_ok);
                    break;
                }
#endif
                a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)io_c);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_instanceof, 1,
                                          &did_helper);
                break;
            }
            case OP_get_array_el2: {
                size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
                uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_get_array_el2, 0, 0, NULL);
                a64_ldp_jsval(c, A64_X8, A64_X2, A64_TJIT_SP, -32);
                a64_ldp_jsval(c, A64_X9, A64_X3, A64_TJIT_SP, -16);
                a64_cmn_ri(c, 0, A64_X2, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                a64_cbnz_lbl(c, 0, A64_X3, slow_lbl);
                a64_ldrh(c, A64_X5, A64_X8, (int64_t)offsetof(JSObject, class_id));
                a64_cmp_ri(c, 0, A64_X5, JS_CLASS_ARRAY);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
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
            case OP_throw:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_throw, 1,
                                          &did_helper);
                a64_b_lbl(c, cu->exit_exception_lbl);
                prev_uncond = 1;
                break;
            case OP_throw_error:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_throw_error, 1,
                                          &did_helper);
                a64_b_lbl(c, cu->exit_exception_lbl);
                prev_uncond = 1;
                break;
            case OP_object: {
                TJitObjLitSite *matched_site = NULL;
                const A64ObjLitPlan *matched_plan = NULL;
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
                            if (fspecs[fk].kind == 1 || fspecs[fk].kind == 2) {
                                if (a64_t2_find_pin(cu, fspecs[fk].kind == 2, fspecs[fk].slot) !=
                                    NULL) {
                                    can_fuse_all = 0;
                                    break;
                                }
                            }
                        }
                    }
#endif
                    if (can_fuse_all) {
                        uint32_t fused_end = matched_plan->def_pos[matched_plan->count - 1u] + 5u;
                        matched_site->fused_all_pure = 1u;
                        int32_t cont_lbl = tb_new_label(c);
                        int32_t slow_lbl = a64_t2_add_cold(
                            cu, A64_T2_COLD_HELPER0_PTR, pos, fused_end, cont_lbl,
                            (void *)(uintptr_t)tjit_fast_objlit_alloc, 0, 0, matched_site);
                        uint8_t *ol_st = tjit_a64_ensure_objlit_alloc_stub(jrt);
                        uint8_t *ol_nz = (ol_st && jrt) ? jrt->objlit_alloc_nozero_stub : NULL;
                        if (ol_nz) {
                            a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)matched_site);
                            a64_call_stub_ptr(c, jrt, ol_nz);
                            a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                            for (uint32_t fk = 0; fk < matched_plan->count; fk++) {
                                int32_t pdst = (int32_t)(fk * sizeof(JSProperty) +
                                                         offsetof(JSProperty, u.value));
                                const TJitObjLitFieldSpec *fs = &fspecs[fk];
                                if (fs->kind == 1 || fs->kind == 2) {
                                    int breg = (fs->kind == 2) ? A64_TJIT_ARG : A64_TJIT_LOC;
                                    a64_ldp_jsval(c, A64_X8, A64_X9, breg,
                                                  (int32_t)(fs->slot * 16u));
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
                                        a64_mov_ri64(c, A64_X8,
                                                     (uint64_t)(int64_t)(int32_t)fs->bits);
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
                        next_pos = fused_end;
                        break;
                    }
                    int32_t cont_lbl = tb_new_label(c);
                    int32_t slow_lbl = a64_t2_add_cold(
                        cu, A64_T2_COLD_HELPER0_PTR, pos, next_pos, cont_lbl,
                        (void *)(uintptr_t)tjit_fast_objlit_alloc, 0, 0, matched_site);
                    uint8_t *ol_st = tjit_a64_ensure_objlit_alloc_stub(jrt);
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
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_object, 1,
                                          &did_helper);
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
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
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
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_field, 1,
                                          &did_helper);
                break;
            }
            case OP_define_array_el:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_array_el, 1,
                                          &did_helper);
                break;
            case OP_array_from: {
                uint32_t af_argc = get_u16(bc + pos + 1);
                a64_mov_ri32(c, A64_X1, (int32_t)af_argc);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_array_from, 1,
                                          &did_helper);
                break;
            }
            case OP_append:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_append, 1,
                                          &did_helper);
                break;
            case OP_apply:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u16(bc + pos + 1));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_apply, 1,
                                          &did_helper);
                break;
            case OP_regexp:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_regexp, 1,
                                          &did_helper);
                break;
            case OP_fclosure8:
            case OP_fclosure: {
                uint32_t fidx = (op == OP_fclosure8) ? bc[pos + 1] : get_u32(bc + pos + 1);
                if (cu->b->cpool && fidx < (uint32_t)cu->b->cpool_count) {
                    JSValue cval = cu->b->cpool[fidx];
                    if (JS_VALUE_GET_TAG(cval) == JS_TAG_FUNCTION_BYTECODE) {
                        JSFunctionBytecode *ccb = (JSFunctionBytecode *)JS_VALUE_GET_PTR(cval);
                        if (tc_can_fast_fclosure_refs(ccb)) {
                            int32_t cont_lbl = tb_new_label(c);
                            int32_t slow_lbl = a64_t2_add_cold(
                                cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                (void *)(uintptr_t)tjit_slow_fclosure, fidx, 0, NULL);
                            TJitClosSite *csite =
                                jrt ? tjit_alloc_clos_site(jrt, cu->b, ccb) : NULL;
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
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_fclosure, 1,
                                          &did_helper);
                break;
            }
            case OP_close_loc: {
                uint32_t idx = get_u16(bc + pos + 1);
                int vri = (b->vardefs && idx < (uint32_t)b->var_count)
                              ? b->vardefs[b->arg_count + idx].var_ref_idx
                              : -1;
                if (vri >= 0 && vri < b->var_ref_count && vri < 4096) {
                    int32_t skip_lbl = tb_new_label(c);
                    if (cu->cur_lp1 == 0) {
                        int32_t slow_lbl =
                            a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, skip_lbl,
                                            (void *)(uintptr_t)tjit_slow_close_loc, idx, 0, NULL);
                        a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
                        a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                        a64_ldr64(c, A64_X0, A64_X0, (int64_t)offsetof(JSStackFrame, var_refs));
                        a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                        a64_ldr64(c, A64_X0, A64_X0, (int64_t)vri * 8);
                        a64_cbnz_lbl(c, 1, A64_X0, slow_lbl);
                        tb_bind_label(c, skip_lbl);
                        break;
                    }
                    a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
                    a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                    a64_ldr64(c, A64_X0, A64_X0, (int64_t)offsetof(JSStackFrame, var_refs));
                    a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                    a64_ldr64(c, A64_X0, A64_X0, (int64_t)vri * 8);
                    a64_cbz_lbl(c, 1, A64_X0, skip_lbl);
                    a64_mov_ri32(c, A64_X1, (int32_t)idx);
                    a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_close_loc, 1,
                                              &did_helper);
                    tb_bind_label(c, skip_lbl);
                    break;
                }
                a64_mov_ri32(c, A64_X1, (int32_t)idx);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_close_loc, 1,
                                          &did_helper);
                break;
            }
            case OP_set_name:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_set_name, 1,
                                          &did_helper);
                break;
            case OP_special_object: {
                uint8_t sarg = bc[pos + 1];
                if (sarg == OP_SPECIAL_OBJECT_NULL_PROTO) {
                    a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_null_proto, 1,
                                              &did_helper);
                    break;
                }
                if (sarg == OP_SPECIAL_OBJECT_THIS_FUNC && a64_t2_is_self_callee_push_pc(cu, pos)) {
                    a64_ldr64(c, A64_X0, A64_TJIT_ST, (int64_t)offsetof(TJitState, func_obj));
                    a64_mov_ri32(c, A64_X1, TJIT_TAG_BORROWED_SELF);
                    a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                    break;
                }
                int32_t soff = (sarg == OP_SPECIAL_OBJECT_THIS_FUNC)
                                   ? (int32_t)offsetof(TJitState, func_obj)
                                   : (int32_t)offsetof(TJitState, new_target);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, soff);
                a64_emit_jsval_dup_inline(c, A64_X0, A64_X1, A64_X8);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                break;
            }
            case OP_rest:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u16(bc + pos + 1));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_rest, 1,
                                          &did_helper);
                break;
            case OP_check_ctor: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_check_ctor, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_ST, (int64_t)(offsetof(TJitState, new_target) + 8));
                a64_cmp_ri(c, 0, A64_X1, JS_TAG_UNDEFINED);
                a64_b_cond_lbl(c, A64_CC_EQ, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_check_ctor_return: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t push_true_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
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
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_get_super, 1,
                                          &did_helper);
                break;
            case OP_get_super_value:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_get_super_value, 1,
                                          &did_helper);
                break;
            case OP_check_object: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_check_object, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_to_object: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_to_object, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cmn_ri(c, 0, A64_X1, 1);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_to_propkey: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_to_propkey, 0, 0, NULL);
                a64_ldr32(c, A64_X1, A64_TJIT_SP, -8);
                a64_cbz_lbl(c, 0, A64_X1, cont_lbl);
                a64_cmn_ri(c, 0, A64_X1, 7);
                a64_b_cond_lbl(c, A64_CC_EQ, cont_lbl);
                a64_cmn_ri(c, 0, A64_X1, 8);
                a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_to_propkey2: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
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
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_copy_data_props, 1,
                                          &did_helper);
                break;
            case OP_define_method:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
                a64_mov_ri32(c, A64_X2, bc[pos + 5]);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_method, 1,
                                          &did_helper);
                break;
            case OP_define_method_computed:
                a64_mov_ri32(c, A64_X1, 0);
                a64_mov_ri32(c, A64_X2, (int32_t)(bc[pos + 1] | 0x100u));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_method, 1,
                                          &did_helper);
                break;
            case OP_define_class:
            case OP_define_class_computed:
                a64_mov_ri32(c, A64_X1, (int32_t)get_u32(bc + pos + 1));
                a64_mov_ri32(
                    c, A64_X2,
                    (int32_t)(bc[pos + 5] | (op == OP_define_class_computed ? 0x100u : 0u)));
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_define_class, 1,
                                          &did_helper);
                break;
            case OP_delete:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_delete, 1,
                                          &did_helper);
                break;
            case OP_for_in_start:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_for_in_start, 1,
                                          &did_helper);
                break;
            case OP_for_in_next: {
                uint8_t *fi_st = jrt ? tjit_a64_ensure_for_in_next_stub(jrt) : NULL;
                if (fi_st) {
                    int32_t cont_lbl = tb_new_label(c);
                    int32_t slow_lbl =
                        a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
                                        (void *)(uintptr_t)tjit_slow_for_in_next, 0, 0, NULL);
                    a64_call_stub_ptr(c, jrt, fi_st);
                    a64_cbnz_lbl(c, 0, A64_X0, slow_lbl);
                    tb_bind_label(c, cont_lbl);
                    break;
                }
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_for_in_next, 1,
                                          &did_helper);
                break;
            }
            case OP_for_of_start:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_for_of_start, 1,
                                          &did_helper);
                break;
            case OP_for_of_next: {
                uint32_t depth = bc[pos + 1];
                int32_t off_b = (-3 - (int32_t)depth) * 16;
                int32_t cont_lbl = tb_new_label(c);
                int32_t check_done_lbl = tb_new_label(c);
                int32_t already_done_lbl = tb_new_label(c);
                int32_t try_gen_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0_U32, pos, next_pos, cont_lbl,
                                    (void *)(uintptr_t)tjit_slow_for_of_next, depth, 0, NULL);
                int32_t fused_body_lbl = -1;
                if (next_pos < bc_len &&
                    !(cu->boundaries[next_pos >> 3] & (1u << (next_pos & 7u))) &&
                    cu->pc_labels[next_pos] < 0 &&
                    (bc[next_pos] == OP_if_false8 || bc[next_pos] == OP_if_false)) {
                    int32_t btgt = tc_branch_target(bc, next_pos, bc[next_pos]);
                    if (btgt >= 0 && (uint32_t)btgt < bc_len && cu->pc_labels[btgt] >= 0)
                        fused_body_lbl = a64_t2_get_branch_target_lbl(cu, (uint32_t)btgt);
                }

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

                tb_bind_label(c, try_gen_lbl);
                {
                    int32_t gen_done_true = tb_new_label(c), stub_gen_exc = tb_new_label(c);
                    int32_t try_ms_lbl = tb_new_label(c), ms_done_lbl = tb_new_label(c);
                    a64_ldp_jsval(c, A64_X0, A64_X10, A64_TJIT_SP, off_b);
                    a64_cmn_ri(c, 0, A64_X10, 1);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_ldrh(c, A64_X11, A64_X0, (int64_t)offsetof(JSObject, class_id));
                    a64_cmp_ri(c, 0, A64_X11, JS_CLASS_GENERATOR);
                    a64_b_cond_lbl(c, A64_CC_NE, try_ms_lbl);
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

                    } else {
                        a64_b_lbl(c, slow_lbl);
                    }

                    /* AH2: Zero-JSStackFrame Map/Set iterator step with fused_body_lbl branch fusion! */
                    tb_bind_label(c, try_ms_lbl);
                    a64_sub_ri(c, 0, A64_X11, A64_X11, JS_CLASS_MAP_ITERATOR);
                    a64_cmp_ri(c, 0, A64_X11, 1);
                    a64_b_cond_lbl(c, A64_CC_HI, slow_lbl);
                    a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                    a64_add_ri(c, 1, A64_X1, A64_TJIT_SP, off_b);
                    a64_mov_rr(c, 1, A64_X2, A64_TJIT_SP);
                    a64_call_abs(c, (uint64_t)(uintptr_t)tjit_for_of_next_map_set_direct);
                    a64_cmp_ri(c, 0, A64_X0, 0);
                    a64_b_cond_lbl(c, A64_CC_LT, stub_gen_exc);
                    a64_b_cond_lbl(c, A64_CC_NE, ms_done_lbl);
                    if (fused_body_lbl >= 0) {
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                        a64_b_lbl(c, fused_body_lbl);
                    } else {
                        a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                        a64_b_lbl(c, cont_lbl);
                    }
                    tb_bind_label(c, ms_done_lbl);
                    a64_cmp_ri(c, 0, A64_X0, 2);
                    a64_b_cond_lbl(c, A64_CC_NE, slow_lbl);
                    a64_add_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 32);
                    a64_b_lbl(c, cont_lbl);

                    tb_bind_label(c, stub_gen_exc);
                    if (cu->cur_lp1 > 0)
                        a64_t2_emit_loop_writeback(c, &cu->loops[cu->cur_lp1 - 1u]);
                    a64_add_ri(c, 1, A64_X9, A64_TJIT_BC, (int64_t)pos);
                    a64_str64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
                    a64_b_lbl(c, cu->exit_exception_lbl);
                }
                tb_bind_label(c, cont_lbl);
                break;
            }
            case OP_iterator_next:
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_iterator_next, 1,
                                          &did_helper);
                break;
            case OP_iterator_get_value_done:
                a64_t2_emit_synced_helper(
                    cu, pos, (void *)(uintptr_t)tjit_slow_iterator_get_value_done, 1, &did_helper);
                break;
            case OP_iterator_call:
                a64_mov_ri32(c, A64_X1, bc[pos + 1]);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_iterator_call, 1,
                                          &did_helper);
                break;
            case OP_iterator_close: {
                int32_t cont_lbl = tb_new_label(c);
                int32_t drop_done_lbl = tb_new_label(c);
                int32_t chk_fast_lbl = tb_new_label(c);
                int32_t slow_lbl =
                    a64_t2_add_cold(cu, A64_T2_COLD_HELPER0, pos, next_pos, cont_lbl,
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
            case OP_private_symbol: {
                uint32_t patom = get_u32(bc + pos + 1);
                a64_mov_ri32(c, A64_X1, op);
                a64_mov_ri32(c, A64_X2, (int32_t)patom);
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_private_op, 1,
                                          &did_helper);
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
                a64_t2_emit_synced_helper(cu, pos, (void *)(uintptr_t)tjit_slow_private_op, 1,
                                          &did_helper);
                break;
            default:
                /* Any unhandled rare opcode gracefully declines Tier-2 compile so Tier-1 remains active */
                return 0;
            }
            if (sync_lp && did_helper && !prev_uncond) {
                uint8_t saved_lp1 = cu->cur_lp1;
                cu->cur_lp1 = 0; /* var_buf is already authoritative after synced helper */
                int32_t rel_deopt = a64_t2_add_deopt(cu, next_pos);
                cu->cur_lp1 = saved_lp1;
                a64_t2_emit_loop_preload_and_guards(c, &cu->loops[saved_lp1 - 1u], rel_deopt);
            }
            break;
        }
        }

        pos = next_pos;
    }

    a64_t2_flush_vs(cu, 0);
    return !c->oom;
}

/* ============================================================================
 * Pass 2: Loop-Exit Write-Back Shims, Cold/Deopt Tail & Arena Publishing
 * ============================================================================ */
static int a64_t2_emit_pass2_and_publish(A64T2Ctx *cu)
{
    TJitRuntime *jrt = cu->jrt;
    JSFunctionBytecode *b = cu->b;
    uint32_t bc_len = cu->bc_len;
    TJitBuf *c = &cu->code;

    const int pre_nr =
        (cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0)
            ? a64_prove_no_ref_locals(b, cu->aliased_loc_mask, cu->has_high_loc_alias)
            : 0;
    if (cu->elide.elide_rest_loc < 0 &&
        (!cu->has_fclosure || (!cu->has_define_class && b->var_ref_count <= 8))) {
        int sv_kind = (cu->loop_cnt > 0) ? 2 : 0;
        cu->has_folded_entry = a64_emit_folded_direct_frame_common(
            c, jrt, b, sv_kind, cu->has_inline_sites ? 1 : 0, cu->uses_this, cu->has_fclosure,
            cu->elide.elide_args_is_mapped, pre_nr, cu->has_arg_mut, cu->body_start_lbl,
            &cu->folded_entry_lbl, &cu->folded_epilogue_lbl, &cu->folded_cst_off);
    }

    if (cu->has_folded_entry && cu->folded_epilogue_lbl >= 0) {
        const int sv_kind = (cu->loop_cnt > 0) ? 2 : 0;
        const int32_t stk_off = cu->has_inline_sites ? 464 : ((sv_kind == 2) ? 160 : 48);
        const int32_t stk_slots = (b->stack_size > 0) ? (int32_t)b->stack_size : 1;
        const int32_t pad_off = stk_off + stk_slots * 16;
        const int32_t var_off = pad_off + (int32_t)b->arg_count * 16;
        const int32_t cst_off = cu->folded_cst_off;
        const int32_t fold_sz = cst_off + 208;
        int32_t stk_margin = ((fold_sz + 1024 + 511) & ~511) * TJIT_STACK_MARGIN_SCALE;
        if (stk_margin < 1536 * TJIT_STACK_MARGIN_SCALE)
            stk_margin = 1536 * TJIT_STACK_MARGIN_SCALE;

        if (cu->has_self_fast_entry && cu->self_fast_entry_lbl >= 0) {
            int32_t self_ovf_lbl = tb_new_label(c);
            tb_bind_label(c, cu->self_fast_entry_lbl);
            a64_bti_c(c);
#ifdef QJS_DEBUGGER
            {
                int32_t s_dok = tb_new_label(c);
                a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
                a64_cbz_lbl(c, 1, A64_X12, s_dok);
                a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, eval_top));
                a64_cbnz_lbl(c, 1, A64_X13, self_ovf_lbl);
                a64_ldr64(c, A64_X13, A64_X12, (int64_t)offsetof(QJSDebugHostHead, active_session));
                a64_cbz_lbl(c, 1, A64_X13, s_dok);
                a64_ldrb(c, A64_X13, A64_X12,
                         (int64_t)offsetof(QJSDebugHostHead, debug_interp_enabled));
                a64_cbnz_lbl(c, 0, A64_X13, self_ovf_lbl);
                tb_bind_label(c, s_dok);
            }
#endif
            a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
            a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, stack_limit));
            a64_mov_ri32(c, A64_X13, stk_margin);
            a64_add_rr(c, 1, A64_X12, A64_X12, A64_X13);
            a64_mov_sp(c, A64_X13, A64_SP);
            a64_cmp_rr(c, 1, A64_X13, A64_X12);
            a64_b_cond_lbl(c, A64_CC_LO, self_ovf_lbl);
            a64_ldr32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));
            a64_subs_ri32(c, A64_X12, A64_X12, 1);
            a64_b_cond_lbl(c, A64_CC_LE, self_ovf_lbl);
            a64_str32(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, interrupt_counter));

            a64_sub_ri(c, 1, A64_SP, A64_SP, fold_sz);
            a64_stp64(c, A64_FP, A64_LR, A64_SP, 0);
            a64_mov_sp(c, A64_FP, A64_SP);
            a64_stp64(c, A64_X22, A64_X23, A64_SP, 16);
            a64_stp64(c, A64_X24, A64_X25, A64_SP, 32);
            if (sv_kind == 2) {
                a64_stp64(c, A64_X26, A64_X27, A64_SP, 48);
                a64_str64(c, A64_X28, A64_SP, 64);
                a64_fstp64(c, A64_D8, A64_D9, A64_SP, 80);
                a64_fstp64(c, A64_D10, A64_D11, A64_SP, 96);
                a64_fstp64(c, A64_D12, A64_D13, A64_SP, 112);
                a64_fstp64(c, A64_D14, A64_D15, A64_SP, 128);
            }

            a64_mov_rr(c, 1, A64_X13, A64_TJIT_ST);
            a64_add_ri(c, 1, A64_TJIT_ST, A64_SP, cst_off);
            a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_stp64(c, A64_X22, A64_X23, A64_TJIT_ST, 168);
            a64_stp64(c, A64_X13, A64_X5, A64_TJIT_ST, 184);

            a64_ldr64(c, A64_X10, A64_X13, (int64_t)offsetof(TJitState, func_obj));
            a64_mov_ri64(c, A64_X12, JS_TAG_OBJECT);
            a64_stp_jsval(c, A64_X10, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, func_obj));
            if (b->closure_var_count > 0) {
                a64_ldr64(c, A64_X15, A64_X13, (int64_t)offsetof(TJitState, var_refs));
                a64_str64(c, A64_X15, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
            }

            a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
            if (b->var_count > 0) {
                a64_add_ri(c, 1, A64_TJIT_LOC, A64_SP, var_off);
                a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
                for (int k = 0; k < b->var_count; k++)
                    a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_LOC, k * 16);
            }
            a64_mov_rr(c, 1, A64_TJIT_ARG, A64_X9);

            if (cu->use_thin_self_st) {
                a64_mov_sp(c, A64_X12, A64_SP);
                a64_mvn_rr(c, 1, A64_X12, A64_X12);
                a64_str64(c, A64_X12, A64_TJIT_ST, 200);
                a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
                a64_str64(c, A64_TJIT_ARG, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
                a64_mov_ri32(
                    c, A64_X12,
                    (int32_t)((uint32_t)(uint16_t)cst_off | ((uint32_t)(uint16_t)stk_off << 16)));
                a64_str32(c, A64_X12, A64_TJIT_ST, 160);
                a64_mov_ri32(c, A64_X12, TJIT_CALL_MODE_THIN_SELF);
                a64_orr_rr(c, 0, A64_X12, A64_X2, A64_X12);
                a64_str32(c, A64_X12, A64_TJIT_ST, 164);
                if (b->cpool_count > 0) {
                    a64_ldr64(c, A64_X12, A64_X13, (int64_t)offsetof(TJitState, cpool));
                    a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                }
            } else {
                if (b->var_count == 0)
                    a64_add_ri(c, 1, A64_TJIT_LOC, A64_SP, var_off);
                a64_mov_ri32(c, A64_X12, (int32_t)b->arg_count);
                a64_str32(c, A64_X12, A64_TJIT_ST, 160);
                a64_str32(c, A64_X2, A64_TJIT_ST, 164);
                a64_mov_sp(c, A64_X12, A64_SP);
                a64_mvn_rr(c, 1, A64_X12, A64_X12);
                a64_str64(c, A64_X12, A64_TJIT_ST, 200);
                a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)b);
                a64_stp64(c, A64_TJIT_CTX, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, ctx));
                a64_stp64(c, A64_TJIT_LOC, A64_TJIT_ARG, A64_TJIT_ST,
                          (int32_t)offsetof(TJitState, var_buf));
                a64_stp64(c, A64_TJIT_SP, A64_XZR, A64_TJIT_ST, (int32_t)offsetof(TJitState, sp));
                if (b->cpool_count > 0) {
                    a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)b->cpool);
                    a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                } else {
                    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                }
                if (b->closure_var_count == 0)
                    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_mov_ri64(c, A64_X14, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
                a64_stp_jsval(c, A64_XZR, A64_X14, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, new_target));
                a64_mov_ri32(c, A64_X12, (int32_t)b->arg_count);
                a64_stp64(c, A64_TJIT_ARG, A64_X12, A64_TJIT_ST,
                          (int32_t)offsetof(TJitState, argv));
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
            }
            a64_b_lbl(c, cu->body_start_lbl);

            tb_bind_label(c, self_ovf_lbl);
            if (cu->thin_mat_lbl >= 0) {
                a64_mov_rr(c, 1, A64_X15, A64_LR);
                a64_bl_lbl(c, cu->thin_mat_lbl);
                a64_mov_rr(c, 1, A64_LR, A64_X15);
            }
            a64_ldr64(c, A64_X10, A64_TJIT_ST, (int64_t)offsetof(TJitState, func_obj));
            a64_mov_ri64(c, A64_X12, JS_TAG_OBJECT);
            a64_str64(c, A64_X12, A64_X9, -8);
            a64_mov_ri64(c, A64_X11, (uint64_t)(uintptr_t)b);
            a64_ldr64(c, A64_X8, A64_X11, (int64_t)offsetof(JSFunctionBytecode, tjit_code));
            a64_mov_ri32(c, A64_X1, (int32_t)b->arg_count);
            a64_mov_ri32(c, A64_X12, 4);
            a64_orr_rr(c, 0, A64_X2, A64_X2, A64_X12);
            if (tjit_ptr_in_arena_res(jrt, jrt->dcs_lanes[5])) {
                a64_b_ext(c, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
            } else {
                a64_mov_ri64(c, A64_IP0, (uint64_t)(uintptr_t)jrt->dcs_lanes[5]);
                a64_br(c, A64_IP0);
            }

            if (cu->thin_mat_lbl >= 0) {
                int32_t tm_done = tb_new_label(c);
                tb_bind_label(c, cu->thin_mat_lbl);
                a64_stp64_pre(c, A64_X12, A64_X13, A64_SP, -16);
                a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
                a64_cbnz_lbl(c, 1, A64_X12, tm_done);
                a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)b);
                a64_stp64(c, A64_TJIT_CTX, A64_X12, A64_TJIT_ST, (int32_t)offsetof(TJitState, ctx));
                if (b->var_count > 0) {
                    a64_stp64(c, A64_TJIT_LOC, A64_TJIT_ARG, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, var_buf));
                } else {
                    a64_sub_ri(c, 1, A64_X12, A64_TJIT_ST, cst_off - var_off);
                    a64_stp64(c, A64_X12, A64_TJIT_ARG, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, var_buf));
                }
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
                a64_sub_ri(c, 1, A64_X12, A64_TJIT_ST, cst_off);
                a64_add_ri(c, 1, A64_X13, A64_X12, stk_off);
                a64_str64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, stack_buf));
                a64_mvn_rr(c, 1, A64_X12, A64_X12);
                a64_str64(c, A64_X12, A64_TJIT_ST, 200);
                if (b->cpool_count > 0) {
                    a64_mov_ri64(c, A64_X12, (uint64_t)(uintptr_t)b->cpool);
                    a64_str64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                } else {
                    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, cpool));
                }
                if (b->closure_var_count == 0)
                    a64_str64(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_refs));
                a64_mov_ri64(c, A64_X13, JS_TAG_UNDEFINED);
                a64_stp_jsval(c, A64_XZR, A64_X13, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, this_obj));
                a64_stp_jsval(c, A64_XZR, A64_X13, A64_TJIT_ST,
                              (int32_t)offsetof(TJitState, new_target));
                a64_mov_ri32(c, A64_X12, (int32_t)b->arg_count);
                a64_stp64(c, A64_TJIT_ARG, A64_X12, A64_TJIT_ST,
                          (int32_t)offsetof(TJitState, argv));
                a64_str32(c, A64_X12, A64_TJIT_ST, 160);
                a64_ldrb(c, A64_X13, A64_TJIT_ST, 164);
                a64_mov_ri32(c, A64_X12, ~TJIT_CALL_MODE_THIN_SELF);
                a64_and_rr(c, 0, A64_X13, A64_X13, A64_X12);
                a64_str32(c, A64_X13, A64_TJIT_ST, 164);
                tb_bind_label(c, tm_done);
                a64_ldp64_post(c, A64_X12, A64_X13, A64_SP, 16);
                a64_ret(c);
            }

            if (cu->self_tco_lbl >= 0) {
                int32_t tco_call_fb = tb_new_label(c);
                int32_t tco_irq_lbl = tb_new_label(c);
                tb_bind_label(c, cu->self_tco_lbl);
#ifdef QJS_DEBUGGER
                a64_ldr64(c, A64_X12, A64_TJIT_CTX, (int64_t)offsetof(JSContext, rt));
                a64_ldr64(c, A64_X12, A64_X12, (int64_t)offsetof(JSRuntime, debugger));
                a64_cbnz_lbl(c, 1, A64_X12, tco_call_fb);
#endif
                a64_add_ri(c, 1, A64_X12, A64_SP, cst_off);
                a64_cmp_rr(c, 1, A64_TJIT_ST, A64_X12);
                a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                a64_mov_sp(c, A64_X12, A64_SP);
                a64_mvn_rr(c, 1, A64_X12, A64_X12);
                a64_ldr64(c, A64_X13, A64_TJIT_ST, 200);
                a64_cmp_rr(c, 1, A64_X12, A64_X13);
                a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
                a64_cbnz_lbl(c, 1, A64_X12, tco_call_fb);
                if (cu->use_thin_self_st) {
                    int32_t tco_mode_ok = tb_new_label(c);
                    a64_ldrb(c, A64_X12, A64_TJIT_ST, 164);
                    a64_tbnz_lbl(c, A64_X12, 6, tco_mode_ok);
                    a64_ldr64(c, A64_X13, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
                    a64_cbz_lbl(c, 1, A64_X13, tco_call_fb);
                    a64_ldr32(c, A64_X13, A64_TJIT_ST, 160);
                    a64_cmp_ri(c, 0, A64_X13, (int32_t)b->arg_count);
                    a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                    a64_mov_ri32(c, A64_X13, ~2);
                    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    a64_cmp_ri(c, 0, A64_X12, 4);
                    a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                    tb_bind_label(c, tco_mode_ok);
                } else {
                    a64_ldr32(c, A64_X12, A64_TJIT_ST, 160);
                    a64_cmp_ri(c, 0, A64_X12, (int32_t)b->arg_count);
                    a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                    a64_ldrb(c, A64_X12, A64_TJIT_ST, 164);
                    a64_mov_ri32(c, A64_X13, ~2);
                    a64_and_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    a64_cmp_ri(c, 0, A64_X12, 4);
                    a64_b_cond_lbl(c, A64_CC_NE, tco_call_fb);
                }
                if (b->arg_count > 0) {
                    a64_ldr32(c, A64_X12, A64_TJIT_ARG, 8);
                    a64_ldr32(c, A64_X13, A64_X9, 8);
                    a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    for (int k = 1; k < b->arg_count; k++) {
                        a64_ldr32(c, A64_X13, A64_TJIT_ARG, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                        a64_ldr32(c, A64_X13, A64_X9, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    }
                    a64_tbnz_lbl(c, A64_X12, 31, tco_call_fb);
                }
                a64_ldr32(c, A64_X12, A64_TJIT_CTX,
                          (int64_t)offsetof(JSContext, interrupt_counter));
                a64_subs_ri32(c, A64_X12, A64_X12, 1);
                a64_b_cond_lbl(c, A64_CC_LE, tco_irq_lbl);
                a64_str32(c, A64_X12, A64_TJIT_CTX,
                          (int64_t)offsetof(JSContext, interrupt_counter));
                for (int k = 0; k < b->arg_count; k++) {
                    a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, k * 16);
                    a64_stp_jsval(c, A64_X12, A64_X13, A64_TJIT_ARG, k * 16);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
                a64_b_lbl(c, cu->body_start_lbl);

                tb_bind_label(c, tco_irq_lbl);
                for (int k = 0; k < b->arg_count; k++) {
                    a64_ldp_jsval(c, A64_X12, A64_X13, A64_X9, k * 16);
                    a64_stp_jsval(c, A64_X12, A64_X13, A64_TJIT_ARG, k * 16);
                }
                a64_add_ri(c, 1, A64_TJIT_SP, A64_SP, stk_off);
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
                a64_mov_rr(c, 1, A64_X1, A64_TJIT_CTX);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_tco_poll_interrupts);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_b_lbl(c, cu->body_start_lbl);

                tb_bind_label(c, tco_call_fb);
                a64_bl_lbl(c, cu->self_fast_entry_lbl);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
                a64_sub_ri(c, 1, A64_TJIT_SP, A64_TJIT_SP, 16);
                a64_ldp_jsval(c, A64_X0, A64_X1, A64_TJIT_SP, 0);
                a64_b_lbl(c, cu->fast_ret_dispatch_lbl);
            }
        }

        if (cu->fast_ret_dispatch_lbl >= 0) {
            int32_t fr_not_fold = tb_new_label(c);
            int32_t fr_spill_ep = tb_new_label(c);
            int32_t fr_commit_x9 = tb_new_label(c);
            tb_bind_label(c, cu->fast_ret_dispatch_lbl);
            cu->fast_ret_dispatch_lbl = -1;
            a64_add_ri(c, 1, A64_X12, A64_SP, cst_off);
            a64_cmp_rr(c, 1, A64_TJIT_ST, A64_X12);
            a64_b_cond_lbl(c, A64_CC_NE, fr_not_fold);
            a64_mov_sp(c, A64_X12, A64_SP);
            a64_mvn_rr(c, 1, A64_X12, A64_X12);
            a64_ldr64(c, A64_X13, A64_TJIT_ST, 200);
            a64_cmp_rr(c, 1, A64_X12, A64_X13);
            a64_b_cond_lbl(c, A64_CC_NE, fr_not_fold);
            a64_ldr64(c, A64_X12, A64_TJIT_ST, (int64_t)offsetof(TJitState, sf));
            a64_cbnz_lbl(c, 1, A64_X12, fr_spill_ep);
            if (!pre_nr && b->var_count > 0) {
                if (b->var_count <= 8) {
                    a64_ldr32(c, A64_X12, A64_TJIT_LOC, 8);
                    for (int k = 1; k < b->var_count; k++) {
                        a64_ldr32(c, A64_X13, A64_TJIT_LOC, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X12, A64_X12, A64_X13);
                    }
                    a64_tbnz_lbl(c, A64_X12, 31, fr_spill_ep);
                } else {
                    a64_b_lbl(c, fr_spill_ep);
                }
            }
            a64_ldrb(c, A64_X12, A64_TJIT_ST, 164);
            if (cu->has_self_fast_entry && cu->use_thin_self_st) {
                int32_t fr_not_thin = tb_new_label(c);
                int32_t fr_thin_ok = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X12, TJIT_CALL_MODE_THIN_SELF | 6);
                a64_b_cond_lbl(c, A64_CC_EQ, fr_thin_ok);
                a64_cmp_ri(c, 0, A64_X12, TJIT_CALL_MODE_THIN_SELF | 4);
                a64_b_cond_lbl(c, A64_CC_NE, fr_not_thin);
                if (b->arg_count > 0) {
                    a64_ldr32(c, A64_X13, A64_TJIT_ARG, 8);
                    for (int k = 1; k < b->arg_count; k++) {
                        a64_ldr32(c, A64_X14, A64_TJIT_ARG, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X13, A64_X13, A64_X14);
                    }
                    a64_tbnz_lbl(c, A64_X13, 31, fr_spill_ep);
                }
                tb_bind_label(c, fr_thin_ok);
                a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ARG, -16);
                a64_mov_rr(c, 1, A64_TJIT_SP, A64_TJIT_ARG);
                a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
                if (sv_kind == 2) {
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
                tb_bind_label(c, fr_not_thin);
            }
            if (!cu->has_arg_mut) {
                a64_cmp_ri(c, 0, A64_X12, 6);
                a64_b_cond_lbl(c, A64_CC_EQ, fr_commit_x9);
            }
            if (cu->has_self_fast_entry) {
                int32_t fr_not_s4 = tb_new_label(c);
                a64_cmp_ri(c, 0, A64_X12, 4);
                a64_b_cond_lbl(c, A64_CC_NE, fr_not_s4);
                if (b->arg_count > 0) {
                    a64_ldr32(c, A64_X13, A64_TJIT_ARG, 8);
                    for (int k = 1; k < b->arg_count; k++) {
                        a64_ldr32(c, A64_X14, A64_TJIT_ARG, k * 16 + 8);
                        a64_orr_rr(c, 0, A64_X13, A64_X13, A64_X14);
                    }
                    a64_tbnz_lbl(c, A64_X13, 31, fr_spill_ep);
                }
                a64_b_lbl(c, fr_commit_x9);
                tb_bind_label(c, fr_not_s4);
            }
            a64_b_lbl(c, fr_spill_ep);

            tb_bind_label(c, fr_commit_x9);
            a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, argv));
            a64_stp_jsval(c, A64_X0, A64_X1, A64_X9, -16);
            a64_mov_rr(c, 1, A64_TJIT_SP, A64_X9);
            a64_str64(c, A64_XZR, A64_TJIT_ST, 200);
            if (sv_kind == 2) {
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

            tb_bind_label(c, fr_spill_ep);
            if (cu->thin_mat_lbl >= 0)
                a64_bl_lbl(c, cu->thin_mat_lbl);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
            a64_b_lbl(c, cu->folded_epilogue_lbl);

            tb_bind_label(c, fr_not_fold);
            a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
            a64_b_lbl(c, cu->exit_return_lbl);
        }
    }
    if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] < 0) {
        tb_bind_label(c, cu->thin_mat_lbl);
        a64_ret(c);
    }
    if (cu->fast_ret_dispatch_lbl >= 0) {
        tb_bind_label(c, cu->fast_ret_dispatch_lbl);
        a64_stp_jsval(c, A64_X0, A64_X1, A64_TJIT_ST, (int32_t)offsetof(TJitState, result));
        a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_str32(c, A64_XZR, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
        a64_b_lbl(c, cu->exit_return_clean_lbl);
        cu->fast_ret_dispatch_lbl = -1;
    }

    /* 1. Out-of-line Loop Exit Write-Back Shims */
    for (uint32_t si = 0; si < cu->exit_shim_cnt; si++) {
        const A64T2ExitShim *es = &cu->exit_shims[si];
        tb_bind_label(c, es->shim_lbl);
        a64_t2_emit_loop_writeback(c, &cu->loops[es->lp_idx]);
        a64_b_lbl(c, cu->pc_labels[es->tgt_pc]);
    }

    /* 2. Out-of-line Cold Slow & Speculative Deoptimization Stubs
     *    Note: `cu->stub_cnt` is snapshotted first in case loop reload guards append cold deopt entries,
     *    so iterating `i < cu->stub_cnt` processes every appended deopt stub in a single clean sweep! */
    for (uint32_t i = 0; i < cu->stub_cnt; i++) {
        /* Re-index cu->stubs[i] on each iteration in case realloc occurred! */
        A64T2ColdStub s = cu->stubs[i];
        tb_bind_label(c, s.stub_lbl);
        if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] >= 0 &&
            s.kind != A64_T2_COLD_FREE_VAL)
            a64_bl_lbl(c, cu->thin_mat_lbl);

        if (s.kind == A64_T2_COLD_SPEC_DEOPT) {
            /* 1) Materialize any live VStack items onto [X21] BEFORE overwriting var_buf */
            for (uint8_t k = 0; k < s.vs_cnt; k++) {
                uint8_t skt = (s.vs_snap[k].sid < 16u)
                                  ? cu->sound_kt[(size_t)s.pc_off * 16u + s.vs_snap[k].sid]
                                  : A64_KT_BOT;
                a64_t2_emit_materialize_vslot(c, &s.vs_snap[k], skt);
            }
            /* 2) Flush dirty loop-carried registers into var_buf/arg_buf */
            if (s.active_lp1 > 0)
                a64_t2_emit_loop_writeback(c, &cu->loops[s.active_lp1 - 1u]);
            /* 2b) Materialize elided arguments / rest array before resuming in NO_SPEC/Tier-0 */
            if (cu->elide.elide_args_loc >= 0 && s.pc_off >= cu->elide.elide_args_end) {
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
                a64_mov_ri32(c, A64_X1,
                             (int32_t)((uint32_t)cu->elide.elide_args_loc |
                                       ((uint32_t)cu->elide.elide_args_is_mapped << 16)));
                a64_mov_ri32(c, A64_X2, (int32_t)s.pc_off);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_elided_args);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
            } else if (cu->elide.elide_rest_loc >= 0 && s.pc_off >= cu->elide.elide_rest_end &&
                       s.pc_off < cu->elide.elide_rest_apply_end) {
                a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
                a64_mov_ri32(c, A64_X1, cu->elide.elide_rest_loc);
                a64_mov_ri32(c, A64_X2,
                             (int32_t)((cu->elide.elide_rest_first & 0xffffu) |
                                       (((uint32_t)cu->elide.elide_rest_kind & 1u) << 16)));
                a64_mov_ri32(c, A64_X3, (int32_t)s.pc_off);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_materialize_elided_rest);
                a64_cbnz_lbl(c, 0, A64_X0, cu->exit_exception_lbl);
            }
            /* 3) Sync st->sp and invoke tjit_spec_deopt_continue(st, s.pc_off) */
            a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
            a64_mov_rr(c, 1, A64_X0, A64_TJIT_ST);
            a64_mov_ri32(c, A64_X1, (int32_t)s.pc_off);
            a64_call_abs(c, (uint64_t)(uintptr_t)tjit_spec_deopt_continue);
            a64_b_lbl(c, cu->exit_return_lbl);
            continue;
        }

        /* P1c: Fast bracket RX stubs (str_key_get_stub, get_el2_stub, and put_el_tail_stub when
         * the loop has no hoisted shape/fast-array guards) preserve X19..X28 & D8..D15 and never
         * touch var_buf/arg_buf, so a stub hit resumes directly without loop writeback/reload! */
        uint8_t *pre_fstub = NULL;
        if (s.kind == A64_T2_COLD_HELPER0) {
            if (s.fn_ptr == (void *)(uintptr_t)tjit_slow_get_array_el) {
                pre_fstub = tjit_a64_ensure_str_key_get_stub(jrt);
            } else if (s.fn_ptr == (void *)(uintptr_t)tjit_slow_get_array_el2) {
                pre_fstub = tjit_a64_ensure_get_el2_stub(jrt);
            } else if (s.fn_ptr == (void *)(uintptr_t)tjit_slow_put_array_el) {
                int lp_has_obj_guard = 0;
                if (s.active_lp1 > 0) {
                    const A64T2LoopPlan *lp_g = &cu->loops[s.active_lp1 - 1u];
                    for (uint8_t pi = 0; pi < lp_g->nslots; pi++) {
                        if (lp_g->slots[pi].hoist_shape || lp_g->slots[pi].hoist_fast_arr) {
                            lp_has_obj_guard = 1;
                            break;
                        }
                    }
                }
                if (!lp_has_obj_guard)
                    pre_fstub = tjit_a64_ensure_put_el_tail_stub(jrt);
            }
            if (pre_fstub && s.resume_lbl >= 0) {
                a64_call_stub_ptr(c, jrt, pre_fstub);
                a64_cbz_lbl(c, 0, A64_X0, s.resume_lbl);
            }
        }

        /* Non-deopt cold helper/IC stub: if inside a pinned loop, flush dirty registers before calling C! */
        if (s.active_lp1 > 0 && s.kind != A64_T2_COLD_POLY_GET && s.kind != A64_T2_COLD_POLY_PUT) {
            /* Preserve u_reg/tag_reg if A64_T2_COLD_FREE_VAL uses X0/X1 (writeback only clobbers X8, X9!) */
            a64_t2_emit_loop_writeback(c, &cu->loops[s.active_lp1 - 1u]);
        }

        int32_t resume_target = s.resume_lbl;
        int32_t post_reload_lbl = -1;
        if (s.active_lp1 > 0 && s.resume_lbl >= 0 && s.kind != A64_T2_COLD_POLY_GET &&
            s.kind != A64_T2_COLD_POLY_PUT) {
            post_reload_lbl = tb_new_label(c);
            resume_target = post_reload_lbl;
        }

        switch (s.kind) {
        case A64_T2_COLD_FREE_VAL: {
            if (s.tag_reg == A64_X1 && s.u_reg != A64_X1) {
                a64_mov_rr(c, 0, A64_X2, A64_X1);
                a64_mov_rr(c, 1, A64_X1, s.u_reg);
            } else {
                a64_mov_rr(c, 1, A64_X1, s.u_reg);
                a64_mov_rr(c, 0, A64_X2, s.tag_reg);
            }
            uint8_t *fv_st = jrt ? tjit_a64_ensure_free_val_stub(jrt) : NULL;
            if (fv_st) {
                a64_call_stub_ptr(c, jrt, fv_st);
            } else {
                a64_mov_rr(c, 1, A64_X0, A64_TJIT_CTX);
                a64_call_abs(c, (uint64_t)(uintptr_t)tjit_asm_free_val_ctx);
            }
            a64_b_lbl(c, resume_target);
            break;
        }
        case A64_T2_COLD_HELPER0:
            if (!pre_fstub && s.fn_ptr == (void *)(uintptr_t)tjit_slow_put_array_el) {
                uint8_t *fstub = tjit_a64_ensure_put_el_tail_stub(jrt);
                if (fstub) {
                    a64_call_stub_ptr(c, jrt, fstub);
                    a64_cbz_lbl(c, 0, A64_X0, resume_target);
                }
            }
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_HELPER0_U32:
            a64_mov_ri32(c, A64_X1, (int32_t)s.arg1);
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_HELPER0_PTR:
            a64_mov_ri64(c, A64_X1, (uint64_t)(uintptr_t)s.ptr_arg);
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_HELPER2_U32:
            a64_mov_ri32(c, A64_X1, (int32_t)s.arg1);
            a64_mov_ri32(c, A64_X2, (int32_t)s.arg2);
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_HELPER3_VAR:
            a64_mov_ri32(c, A64_X1, (int32_t)s.arg1);
            a64_mov_ri32(c, A64_X2, (int32_t)s.arg2);
            a64_mov_ri64(c, A64_X3, (uint64_t)(uintptr_t)s.ptr_arg);
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 1);
            a64_b_lbl(c, resume_target);
            break;
        case A64_T2_COLD_INTERRUPT:
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 0);
            a64_cbz_lbl(c, 0, A64_X0, resume_target);
            a64_cmp_ri(c, 0, A64_X0, 2);
            a64_b_cond_lbl(c, A64_CC_EQ, cu->exit_return_lbl);
            a64_b_lbl(c, cu->exit_exception_lbl);
            break;
        case A64_T2_COLD_TO_BOOL_BR:
            a64_t2_emit_helper_invoke(cu, s.pc_off, s.fn_ptr, 0);
            if (post_reload_lbl >= 0) {
                /* Re-verify & reload pinned registers before either branch_lbl or s.resume_lbl! */
                const A64T2LoopPlan *lp = &cu->loops[s.active_lp1 - 1u];
                int32_t saved_w0_true = tb_new_label(c);
                uint8_t saved_cur_lp1 = cu->cur_lp1;
                cu->cur_lp1 = 0; /* already written back! */
                int32_t rel_deopt_f = a64_t2_add_deopt(cu, s.resume_pc_off);
                int br_in_lp = (s.branch_pc_off >= lp->hdr_pc && s.branch_pc_off < lp->end_pc);
                int32_t rel_deopt_t = br_in_lp ? a64_t2_add_deopt(cu, s.branch_pc_off) : -1;
                cu->cur_lp1 = saved_cur_lp1;
                if (s.is_false_br)
                    a64_cbz_lbl(c, 0, A64_X0, saved_w0_true);
                else
                    a64_cbnz_lbl(c, 0, A64_X0, saved_w0_true);
                a64_t2_emit_loop_preload_and_guards(c, lp, rel_deopt_f);
                a64_b_lbl(c, s.resume_lbl);
                tb_bind_label(c, saved_w0_true);
                if (br_in_lp)
                    a64_t2_emit_loop_preload_and_guards(c, lp, rel_deopt_t);
                a64_b_lbl(c, s.branch_lbl);
                post_reload_lbl = -1;
            } else {
                if (s.is_false_br)
                    a64_cbz_lbl(c, 0, A64_X0, s.branch_lbl);
                else
                    a64_cbnz_lbl(c, 0, A64_X0, s.branch_lbl);
                a64_b_lbl(c, s.resume_lbl);
            }
            break;
        case A64_T2_COLD_POLY_GET:
            a64_mov_ri32(c, A64_X3, (int32_t)s.arg1);
            a64_mov_ri32(c, A64_X4, (int32_t)s.arg2);
            a64_call_stub_ptr(c, jrt, (uint8_t *)(uintptr_t)s.fn_ptr);
            a64_cbz_lbl(c, 0, A64_X0, s.resume_lbl);
            a64_b_lbl(c, s.branch_lbl);
            break;
        case A64_T2_COLD_POLY_PUT:
            a64_mov_ri32(c, A64_X3, (int32_t)s.arg1);
            a64_call_stub_ptr(c, jrt, (uint8_t *)(uintptr_t)s.fn_ptr);
            a64_cbz_lbl(c, 0, A64_X0, s.resume_lbl);
            a64_b_lbl(c, s.branch_lbl);
            break;
        }

        if (post_reload_lbl >= 0) {
            tb_bind_label(c, post_reload_lbl);
            uint8_t saved_cur_lp1 = cu->cur_lp1;
            cu->cur_lp1 = 0; /* var_buf is already authoritative! */
            int32_t rel_deopt = a64_t2_add_deopt(cu, s.resume_pc_off);
            cu->cur_lp1 = saved_cur_lp1;
            a64_t2_emit_loop_preload_and_guards(c, &cu->loops[s.active_lp1 - 1u], rel_deopt);
            a64_b_lbl(c, s.resume_lbl);
        }
    }

    /* 3. Exception Unwind Epilogue */
    tb_bind_label(c, cu->exit_exception_lbl);
    if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] >= 0)
        a64_bl_lbl(c, cu->thin_mat_lbl);
    a64_str64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
    a64_mov_ri32(c, A64_X9, TJIT_EXIT_EXCEPTION);
    a64_str32(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, exit_kind));
    a64_b_lbl(c, cu->exit_return_lbl);

    /* 4. Clean Return Drain Epilogue */
    tb_bind_label(c, cu->exit_return_clean_lbl);
    if (cu->thin_mat_lbl >= 0 && c->labels[cu->thin_mat_lbl] >= 0)
        a64_bl_lbl(c, cu->thin_mat_lbl);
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
        a64_b_cond_lbl(c, A64_CC_EQ, cu->folded_epilogue_lbl);
        tb_bind_label(c, not_fold);
    }
    if (cu->slim_std_frame)
        a64_emit_tjit_tier1_epilogue(c, cu->frame_bytes);
    else
        a64_emit_tjit_epilogue(c, cu->frame_bytes);

    /* 5. Secondary Loop-Backedge OSR Entry Trampoline (160B Tier-2 frame -> jumps to orig_hdr_lbl preheader!) */
    int32_t osr_tramp_lbl = -1;
    if (cu->has_loop_backedge && cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0) {
        osr_tramp_lbl = tb_new_label(c);
        tb_bind_label(c, osr_tramp_lbl);
        if (cu->slim_std_frame)
            a64_emit_tjit_tier1_prologue(c, 0u);
        else
            a64_emit_tjit_prologue(c, cu->has_inline_sites ? A64_T2_INL_EXTRA_BYTES : 0u);
        a64_mov_rr(c, 1, A64_TJIT_ST, A64_X0);
        a64_ldr64(c, A64_TJIT_CTX, A64_TJIT_ST, (int64_t)offsetof(TJitState, ctx));
        a64_ldr64(c, A64_TJIT_SP, A64_TJIT_ST, (int64_t)offsetof(TJitState, sp));
        a64_ldr64(c, A64_TJIT_LOC, A64_TJIT_ST, (int64_t)offsetof(TJitState, var_buf));
        a64_ldr64(c, A64_TJIT_ARG, A64_TJIT_ST, (int64_t)offsetof(TJitState, arg_buf));
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, b));
        a64_ldr64(c, A64_TJIT_BC, A64_X9, (int64_t)offsetof(JSFunctionBytecode, byte_code_buf));
        a64_ldr64(c, A64_X9, A64_TJIT_ST, (int64_t)offsetof(TJitState, pc));
        a64_br(c, A64_X9);
    }

    if (!tb_link(c) || c->oom)
        return 0;

    uint8_t *rx = tjit_arena_publish_buf_ex(jrt, c, 0);
    if (!rx)
        return 0;

    TJitCode *jc = cu->jc;
    jc->entry = rx;
    jc->tier = 2;
    jc->tier2_countdown = 0;
    jc->code_size = c->len;
    jc->bytecode_len = bc_len;
    jc->flags =
        (cu->has_loop_backedge ? TJIT_FLAG_HAS_LOOP : 0u) |
        (cu->has_fclosure ? TJIT_FLAG_HAS_FCLOSURE : 0u) |
        ((!cu->has_arg_mut && !(cu->elide.elide_rest_loc >= 0 && cu->elide.elide_rest_kind == 1))
             ? TJIT_FLAG_NO_PUT_ARG
             : 0u) |
        (cu->uses_this ? TJIT_FLAG_USES_THIS : 0u);
    if (cu->prev_jc && cu->jc->call_ic_cnt == 0 && cu->prev_jc->call_ic_cnt > 0) {
        jc->call_ic_base = cu->prev_jc->call_ic_base;
        jc->call_ic_cnt = cu->prev_jc->call_ic_cnt;
    }
    if (cu->prev_jc && cu->jc->ctor_ic_cnt == 0 && cu->prev_jc->ctor_ic_cnt > 0) {
        jc->ctor_ic_base = cu->prev_jc->ctor_ic_base;
        jc->ctor_ic_cnt = cu->prev_jc->ctor_ic_cnt;
    }
    jc->owner_bc = (void *)b;
    jc->folded_entry_off =
        (cu->has_folded_entry && cu->folded_entry_lbl >= 0 && c->labels[cu->folded_entry_lbl] > 0)
            ? (uint32_t)c->labels[cu->folded_entry_lbl]
            : 0u;
    jc->last_resume_pc_off = UINT32_MAX;
    jc->osr_entry_off = (osr_tramp_lbl >= 0 && c->labels[osr_tramp_lbl] >= 0)
                            ? (uint32_t)c->labels[osr_tramp_lbl]
                            : 0u;
    jc->dcs_lane_idx = 5;
    jc->pcs_lane_idx = 3;

    if (cu->obj_sites && cu->obj_plan_cnt <= 65535u) {
        jc->obj_sites = cu->obj_sites;
        jc->obj_site_cnt = (uint16_t)cu->obj_plan_cnt;
        cu->obj_sites = NULL;
        jc->next_code = jrt->code_list;
        if (jrt->code_list)
            jrt->code_list->prev_code = jc;
        jrt->code_list = jc;
    } else if (cu->obj_sites) {
        free(cu->obj_sites);
        cu->obj_sites = NULL;
    }

    if (jc->osr_entry_off > 0) {
        uint32_t osr_cnt = 0;
        for (uint32_t h = 0; h < bc_len; h++) {
            if ((cu->backedge_tgts[h >> 3] & (1u << (h & 7u))) && cu->pc_labels[h] >= 0 &&
                c->labels[cu->pc_labels[h]] >= 0)
                osr_cnt++;
        }
        if (osr_cnt > 0 && osr_cnt <= 65535u) {
            TJitResumeEntry *rtab = (TJitResumeEntry *)malloc(osr_cnt * sizeof(TJitResumeEntry));
            if (rtab) {
                uint32_t wi = 0;
                for (uint32_t h = 0; h < bc_len; h++) {
                    if ((cu->backedge_tgts[h >> 3] & (1u << (h & 7u))) && cu->pc_labels[h] >= 0 &&
                        c->labels[cu->pc_labels[h]] >= 0) {
                        /* Note: cu->pc_labels[h] is orig_hdr_lbl (the preheader!), so OSR runs preloads! */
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

    if (cu->elide.elide_args_loc >= 0) {
        jc->flags |= TJIT_FLAG_ELIDED_ARGS;
        cu->jrt->has_elided_args_code = 1;
    }
    if (b->var_count <= 256 && b->stack_size <= 128 && b->arg_count <= 16 &&
        b->var_ref_count <= 32) {
        const int no_ref_locs = pre_nr;
        jc->flags |= TJIT_FLAG_FAST_CALL;
        if (no_ref_locs)
            jc->flags |= TJIT_FLAG_NO_REF_LOCALS;
        if (cu->elide.elide_args_loc < 0 && cu->elide.elide_rest_loc < 0 && !cu->has_js_call &&
            !cu->has_fclosure && !b->need_home_object && b->var_count <= 8 && b->arg_count <= 8 &&
            b->stack_size <= 20)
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

    (void)tjit_a64_ensure_direct_call_stub(jrt);
    (void)tjit_a64_ensure_light_call_stub(jrt);
    tjit_sync_code_call_entries(jrt, jc);
    if (jrt->perf_map_fp) {
        char fn_buf[128], file_buf[128];
        fn_buf[0] = '\0';
        file_buf[0] = '\0';
        if (b->func_name != JS_ATOM_NULL)
            (void)JS_AtomGetStrRT(cu->rt, fn_buf, (int)sizeof(fn_buf), b->func_name);
        if (b->filename != JS_ATOM_NULL)
            (void)JS_AtomGetStrRT(cu->rt, file_buf, (int)sizeof(file_buf), b->filename);
        fprintf((FILE *)jrt->perf_map_fp, "%lx %x tjit_T2:%s@%s:%d:%d:bc%d\n",
                (unsigned long)(uintptr_t)rx, c->len, fn_buf[0] ? fn_buf : "<anonymous>",
                file_buf[0] ? file_buf : "<eval>", b->line_num, b->col_num, b->byte_code_len);
        fflush((FILE *)jrt->perf_map_fp);
    }
    jrt->compiled_funcs++;
    return 1;
}

static TJitCode *tjit_a64_compile_tier2(JSContext *ctx, JSFunctionBytecode *b,
                                        JSVarRef **live_var_refs, const TJitCode *prev_jc)
{
    JSRuntime *rt = ctx->rt;
    TJitRuntime *jrt = rt->tjit_rt;
    if (!jrt || !jrt->enabled || b->func_kind != JS_FUNC_NORMAL)
        return NULL;
    if (!b->byte_code_buf || b->byte_code_len <= 0 || b->byte_code_len > 16384)
        return NULL;

    uint8_t *hstub = tjit_a64_ensure_helper_stub(jrt);
    if (!hstub)
        return NULL;
    uint8_t *lhstub = tjit_a64_ensure_leaf_helper_stub(jrt);

    uint32_t bc_len = (uint32_t)b->byte_code_len;
    A64T2Ctx cu;
    memset(&cu, 0, sizeof(cu));
    cu.ctx = ctx;
    cu.rt = rt;
    cu.jrt = jrt;
    cu.b = b;
    cu.live_var_refs = live_var_refs;
    cu.prev_jc = prev_jc;
    cu.bc = b->byte_code_buf;
    cu.bc_len = bc_len;
    cu.helper_stub = hstub;
    cu.leaf_helper_stub = lhstub;
    tb_init(&cu.code);

    cu.pc_labels = (int32_t *)malloc(bc_len * sizeof(int32_t));
    cu.boundaries = (uint8_t *)calloc((bc_len + 7u) / 8u + 1u, 1);
    cu.backedge_tgts = (uint8_t *)calloc((bc_len + 7u) / 8u + 1u, 1);
    cu.sp_h = (int16_t *)malloc(bc_len * sizeof(int16_t));
    cu.sound_kt = (uint8_t *)calloc((size_t)bc_len * 16u, 1);
    if (!cu.pc_labels || !cu.boundaries || !cu.backedge_tgts || !cu.sp_h || !cu.sound_kt) {
        a64_t2_cleanup(&cu, 1);
        return NULL;
    }
    for (uint32_t i = 0; i < bc_len; i++)
        cu.pc_labels[i] = -1;

    tjit_begin_compile_pic_deps(jrt, b);
    if (!a64_t2_analyze(&cu) || !a64_t2_emit_pass1(&cu) || !a64_t2_emit_pass2_and_publish(&cu)) {
        tjit_end_compile_pic_deps(jrt);
        a64_t2_cleanup(&cu, 1);
        return NULL;
    }

    TJitCode *jc = cu.jc;
    tjit_finalize_compile_pic_deps(jrt, jc);
    a64_t2_cleanup(&cu, 0);
    return jc;
}
