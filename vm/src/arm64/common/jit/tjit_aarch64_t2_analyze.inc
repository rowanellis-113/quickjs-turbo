/* QuickJS-Turbo AArch64 Tier-2 Submodule: Context & Static Analysis */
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
