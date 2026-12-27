/* QuickJS-Turbo TJIT Submodule: Virtual Stack, DFG-Lite v2 Fixed-Point Analysis, Inner-Loop LICM & LBBV-Lite */
/* ---- Two-Channel Single-Pass Compiler (Hot MainPass + Cold Slow Tail) ---- */
typedef enum TJitSlowKind {
    TJIT_SLOW_INTERRUPT = 0,
    TJIT_SLOW_FREE_LOC,
    TJIT_SLOW_FREE_ARG,
    TJIT_SLOW_FREE_TOP,
    TJIT_SLOW_BINOP,
    TJIT_SLOW_ADD,
    TJIT_SLOW_SUB,
    TJIT_SLOW_MUL,
    TJIT_SLOW_MOD,
    TJIT_SLOW_INLINE_TDZ,
    TJIT_SLOW_INLINE_GET_FIELD,
    TJIT_SLOW_INLINE_GET_FIELD2,
    TJIT_SLOW_INLINE_PUT_FIELD,
    TJIT_SLOW_INLINE_CALL_M1,
    TJIT_SLOW_INC_DEC_LOC,
    TJIT_SLOW_ADD_LOC,
    TJIT_SLOW_TO_BOOL_BRANCH,
    TJIT_SLOW_GET_FIELD,
    TJIT_SLOW_PUT_FIELD,
    TJIT_SLOW_GET_EL,
    TJIT_SLOW_PUT_EL,
    TJIT_SLOW_GET_LENGTH,
    TJIT_SLOW_CALL,
    TJIT_SLOW_CMP_BRANCH,
    TJIT_SLOW_OBJECT,
    TJIT_SLOW_OBJLIT_ALLOC,
    TJIT_SLOW_DEFINE_FIELD,
    TJIT_SLOW_ARRAY_FROM,
    TJIT_SLOW_GET_VAR,
    TJIT_SLOW_PUT_VAR,
    TJIT_SLOW_GET_VAR_REF,
    TJIT_SLOW_PUT_VAR_REF,
    TJIT_SLOW_LNOT,
    TJIT_SLOW_CALL_TAIL,
    TJIT_SLOW_CALL_CTOR,
    TJIT_SLOW_GET_EL2,
    TJIT_SLOW_POST_INC_DEC,
    TJIT_SLOW_PLUS,
    TJIT_SLOW_TYPEOF,
    TJIT_SLOW_INSTANCEOF,
    TJIT_SLOW_IN,
    TJIT_SLOW_LOC_CHECK,
    TJIT_SLOW_SPECIAL_OBJECT,
    TJIT_SLOW_TO_PROPKEY2,
    TJIT_SLOW_PUSH_ATOM_VALUE,
    TJIT_SLOW_FCLOSURE,
    TJIT_SLOW_SET_NAME,
    TJIT_SLOW_PUSH_THIS,
    TJIT_SLOW_REGEXP,
    TJIT_SLOW_TYPEOF_IS,
    TJIT_SLOW_THROW,
    TJIT_SLOW_VAR_REF_TDZ,
    TJIT_SLOW_TO_OBJECT,
    TJIT_SLOW_TO_PROPKEY,
    TJIT_SLOW_CHECK_CTOR,
    TJIT_SLOW_INIT_CTOR,
    TJIT_SLOW_REST,
    TJIT_SLOW_GET_SUPER,
    TJIT_SLOW_GET_SUPER_VALUE,
    TJIT_SLOW_CHECK_CTOR_RET,
    TJIT_SLOW_APPEND,
    TJIT_SLOW_APPLY,
    TJIT_SLOW_APPLY_ELIDED_REST,
    TJIT_SLOW_ELIDED_ARGS_GET,
    TJIT_SLOW_FOR_OF_START,
    TJIT_SLOW_FOR_OF_NEXT,
    TJIT_SLOW_ITERATOR_CLOSE,
    TJIT_SLOW_NIP_CATCH,
#ifdef QJS_DEBUGGER
    TJIT_SLOW_DEBUG_NOP,
#endif
    TJIT_SLOW_DEFINE_ARRAY_EL,
    TJIT_SLOW_CHECK_OBJECT,
    TJIT_SLOW_COPY_DATA_PROPS,
    TJIT_SLOW_DEFINE_METHOD,
    TJIT_SLOW_DEFINE_CLASS,
    TJIT_SLOW_CLOSE_LOC,
    TJIT_SLOW_FOR_IN_START,
    TJIT_SLOW_FOR_IN_NEXT,
    TJIT_SLOW_DELETE,
    TJIT_SLOW_THROW_ERROR,
    TJIT_SLOW_PRIVATE_OP,
    TJIT_SLOW_FOR_AWAIT_OF_START,
    TJIT_SLOW_ITERATOR_NEXT,
    TJIT_SLOW_ITERATOR_GET_VALUE_DONE,
    TJIT_SLOW_ITERATOR_CALL,
    TJIT_SLOW_P2B_TAIL,
    TJIT_SLOW_P2C_TAIL,
    TJIT_SLOW_ADD_LOC_F64,
    TJIT_SLOW_SPEC_DEOPT,
} TJitSlowKind;

enum {
    TJIT_KTAG_UNKNOWN = 0,
    TJIT_KTAG_INT = 1,
    TJIT_KTAG_F64 = 2,
    TJIT_KTAG_BOOL = 3,
    TJIT_KTAG_NUM = 4,
    TJIT_KTAG_NONREF = 5,
    TJIT_KTAG_OBJECT = 6,
};

typedef struct TJitSlowXmmReload {
    uint8_t xmm;
    uint8_t kind; /* 0=loc, 1=arg, 2=var_ref */
    uint8_t is_f64;
    uint16_t idx;
} TJitSlowXmmReload;

typedef struct TJitSlowStub {
    TJitSlowKind kind;
    int32_t stub_lbl;
    int32_t resume_lbl;
    int32_t branch_lbl;
    uint32_t pc_off;
    uint32_t arg1;
    uint32_t arg2;
    int32_t extra_imm;
    void *ptr_arg;
    uint8_t xmm_rel_cnt;
    TJitSlowXmmReload xmm_rel[12];
} TJitSlowStub;

#define TJIT_DFG_LOC_MAX 54u
#define TJIT_DFG_ARG_MAX 10u
#define TJIT_SC_MAX 64
#define TJIT_DFG_SH_STRIDE 65u
typedef struct TJitSlotEntry {
    uint8_t valid;
    uint8_t is_arg;
    uint8_t is_vref;
    uint8_t ktag;
    int8_t xmm;     /* -1, or 4..15 */
    uint8_t pinned; /* 2 when locked across DFG-Lite v2 pinned loop */
    uint32_t idx;
} TJitSlotEntry;

typedef struct TJitCompiler {
    TJitBuf code;
    JSFunctionBytecode *b;
    int32_t *pc_labels;      /* pc_off -> label id */
    uint8_t *boundaries;     /* jump target bitmap */
    uint8_t *backedge_tgts;  /* back-edge target bitmap */
    uint8_t *gosub_ret_tgts; /* indirect OP_ret target bitmap (CET endbr64) */
    TJitSlowStub *stubs;
    uint32_t stub_cnt;
    uint32_t stub_cap;
    int32_t exit_return_lbl;
    int32_t exit_exception_lbl;
    int can_borrow_base;
    uint8_t is_coro_fn;
    uint8_t has_mapped_args;
    uint8_t has_fclosure_op;
    uint8_t has_high_loc_alias;
    uint8_t has_high_arg_alias;
    uint64_t aliased_loc_mask;
    uint64_t aliased_arg_mask;
    int vs_depth;
    struct {
        uint8_t kind;
        uint8_t base_reg;
        int32_t disp;
        int32_t imm;
        int32_t tag;
    } vs[2];
    /* Slot Known-Tag & XMM8..XMM11 Cache state */
    TJitCode *jc;
    TJitInlineCallSite inl_calls[64];
    uint16_t inl_call_cnt;
    uint8_t sc_next_xmm;
    TJitSlotEntry sc[TJIT_SC_MAX];
    uint8_t fn_has_cca_get;
    uint8_t lbbv_active;
    uint8_t lbbv_sid;
    uint8_t lbbv_is_str;
    JSShape *lbbv_shape;
    uint16_t dfg_res_xmm_mask;
    uint8_t cur_dfg_lp1;
    int8_t dfg_slot_xmm[TJIT_SC_MAX];
    struct TJitColdGf {
        uint8_t dfg_lp1;
        uint8_t kind; /* 1=vref, 2=this, 3=slot, 4=vs, 5=slot_anchor_deopt, 6=this_anchor_deopt */
        uint8_t is_f2;
        uint8_t is_vreg;
        uint8_t sp_x3;
        uint8_t base_reg;
        uint8_t strict_this;
        uint8_t vs0_kind;
        uint8_t vs0_breg;
        int32_t vs0_disp;
        int32_t vs0_imm;
        int32_t vs0_tag;
        int32_t disp;
        uint32_t vidx;
        int32_t fb_lbl;
        int32_t fb_spilled;
        int32_t fb_push;
        int32_t exc_vr;
        int32_t slow_res;
        int32_t slow_gf;
        int32_t slow_pt;
        int32_t cont;
    } *cold_gfs;
    uint32_t cold_gf_cnt;
    uint32_t cold_gf_cap;
} TJitCompiler;

static void tc_add_cold_gf(TJitCompiler *tc, struct TJitColdGf item)
{
    if (tc->cold_gf_cnt >= tc->cold_gf_cap) {
        uint32_t ncap = tc->cold_gf_cap ? tc->cold_gf_cap * 2u : 64u;
        struct TJitColdGf *nb = (struct TJitColdGf *)realloc(tc->cold_gfs, ncap * sizeof(*nb));
        if (!nb)
            return;
        tc->cold_gfs = nb;
        tc->cold_gf_cap = ncap;
    }
    tc->cold_gfs[tc->cold_gf_cnt++] = item;
}

enum {
    TJIT_VS_NONE = 0,
    TJIT_VS_INT_RAX = 1,
    TJIT_VS_BOOL_RAX = 2,
    TJIT_VS_F64_XMM0 = 3,
    TJIT_VS_CONST_IMM = 4,
    TJIT_VS_BORROW = 5,
    TJIT_VS_VAL_REG = 6,
    TJIT_VS_INT_XMM3 = 7,
    TJIT_VS_F64_XMM3 = 8,
    TJIT_VS_VAL_XMM3 = 9,
};

/* Emit materialization of a single virtual slot onto [R13]; R13 += 16.
 * Uses RCX/R8 as scratch for BORROW & F64 so live RAX/RDX/XMM0 in an upper slot stay intact! */
static void tc_emit_push_vslot_code(TJitBuf *c, uint8_t kind, uint8_t base_reg, int32_t disp,
                                    int32_t imm, int32_t tag)
{
    switch (kind) {
    case TJIT_VS_INT_RAX:
        x_store_u32_payload(c, X_R13, 0, X_RAX);
        x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
        x_add64_ri(c, X_R13, 16);
        break;
    case TJIT_VS_BOOL_RAX:
        x_store_u32_payload(c, X_R13, 0, X_RAX);
        x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
        x_add64_ri(c, X_R13, 16);
        break;
    case TJIT_VS_F64_XMM0:
        x_movq_rx(c, X_RCX, 0);
        x_mov_mr(c, X_R13, 0, X_RCX);
        x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
        x_add64_ri(c, X_R13, 16);
        break;
    case TJIT_VS_CONST_IMM:
        x_mov_mi32(c, X_R13, 0, imm);
        x_mov_mi32(c, X_R13, 8, tag);
        x_add64_ri(c, X_R13, 16);
        break;
    case TJIT_VS_BORROW:
        x_load_jsval(c, X_RCX, X_R8, base_reg, disp);
        x_dup_if_ref(c, X_RCX, X_R8, TJIT_RC_OFF);
        x_store_jsval(c, X_R13, 0, X_RCX, X_R8);
        x_add64_ri(c, X_R13, 16);
        break;
    case TJIT_VS_VAL_REG:
        x_store_jsval(c, X_R13, 0, X_RAX, X_RDX);
        x_add64_ri(c, X_R13, 16);
        break;
    case TJIT_VS_INT_XMM3:
        x_movd_rx(c, X_R11, 3);
        x_mov_mr(c, X_R13, 0, X_R11);
        x_mov_mi32(c, X_R13, 8, JS_TAG_INT);
        x_add64_ri(c, X_R13, 16);
        break;
    case TJIT_VS_F64_XMM3:
        x_movsd_mr(c, X_R13, 0, 3);
        x_mov_mi32(c, X_R13, 8, JS_TAG_FLOAT64);
        x_add64_ri(c, X_R13, 16);
        break;
    case TJIT_VS_VAL_XMM3:
        x_movdqu_mr(c, X_R13, 0, 3);
        x_add64_ri(c, X_R13, 16);
        break;
    default:
        break;
    }
}

static void tc_emit_push_vslot_code_nodup(TJitBuf *c, uint8_t kind, uint8_t base_reg, int32_t disp,
                                          int32_t imm, int32_t tag)
{
    if (kind == TJIT_VS_BORROW) {
        x_load_jsval(c, X_RCX, X_R8, base_reg, disp);
        x_store_jsval(c, X_R13, 0, X_RCX, X_R8);
        x_add64_ri(c, X_R13, 16);
        return;
    }
    tc_emit_push_vslot_code(c, kind, base_reg, disp, imm, tag);
}

static inline int tc_vs_is_nonref_or_borrow(uint8_t kind, int32_t tag, int *has_borrow)
{
    if (kind == TJIT_VS_BORROW) {
        *has_borrow = 1;
        return 1;
    }
    if (kind == TJIT_VS_INT_RAX || kind == TJIT_VS_BOOL_RAX || kind == TJIT_VS_F64_XMM0 ||
        kind == TJIT_VS_INT_XMM3 || kind == TJIT_VS_F64_XMM3)
        return 1;
    if (kind == TJIT_VS_CONST_IMM && tag >= 0)
        return 1;
    return 0;
}

static void tc_flush_tos(TJitCompiler *tc)
{
    for (int i = 0; i < tc->vs_depth; i++) {
        tc_emit_push_vslot_code(&tc->code, tc->vs[i].kind, tc->vs[i].base_reg, tc->vs[i].disp,
                                tc->vs[i].imm, tc->vs[i].tag);
    }
    tc->vs_depth = 0;
}

static void tc_vs_flush_bottom(TJitCompiler *tc)
{
    if (tc->vs_depth <= 0)
        return;
    tc_emit_push_vslot_code(&tc->code, tc->vs[0].kind, tc->vs[0].base_reg, tc->vs[0].disp,
                            tc->vs[0].imm, tc->vs[0].tag);
    if (tc->vs_depth == 2) {
        tc->vs[0] = tc->vs[1];
        tc->vs_depth = 1;
    } else {
        tc->vs_depth = 0;
    }
}

static inline int tc_vs_uses_rax(uint8_t kind)
{
    return kind == TJIT_VS_INT_RAX || kind == TJIT_VS_BOOL_RAX || kind == TJIT_VS_VAL_REG;
}

static inline int tc_vs_uses_xmm3(uint8_t kind)
{
    return kind == TJIT_VS_INT_XMM3 || kind == TJIT_VS_F64_XMM3 || kind == TJIT_VS_VAL_XMM3;
}

/* Restore XMM3 from [R13] after a temporary stack spill (uses ONLY R11 scratch; RAX:RDX intact!) */
static inline void tc_emit_reload_xmm3_from_r13(TJitBuf *c, uint8_t kind)
{
    if (kind == TJIT_VS_INT_XMM3) {
        x_mov32_rm(c, X_R11, X_R13, 0);
        x_movd_xr(c, 3, X_R11);
    } else if (kind == TJIT_VS_F64_XMM3) {
        x_movsd_rm(c, 3, X_R13, 0);
    } else if (kind == TJIT_VS_VAL_XMM3) {
        x_movdqu_rm(c, 3, X_R13, 0);
    }
}

static inline void tc_vs_normalize_single_xmm3(TJitCompiler *tc)
{
    if (tc->vs_depth == 1) {
        TJitBuf *c = &tc->code;
        if (tc->vs[0].kind == TJIT_VS_INT_XMM3) {
            x_movd_rx(c, X_RAX, 3);
            tc->vs[0].kind = TJIT_VS_INT_RAX;
        } else if (tc->vs[0].kind == TJIT_VS_F64_XMM3) {
            x_movapd_xx(c, 0, 3);
            tc->vs[0].kind = TJIT_VS_F64_XMM0;
        } else if (tc->vs[0].kind == TJIT_VS_VAL_XMM3) {
            x_movq_rx(c, X_RAX, 3);
            x_pshufd(c, 2, 3, 0xEE);
            x_movd_rx(c, X_RDX, 2);
            tc->vs[0].kind = TJIT_VS_VAL_REG;
        }
    }
}

static void tc_vs_prepare_push_no_reg(TJitCompiler *tc)
{
    if (tc->vs_depth == 2)
        tc_vs_flush_bottom(tc);
}

static void tc_vs_prepare_push_rax(TJitCompiler *tc)
{
    if (tc->vs_depth == 2)
        tc_vs_flush_bottom(tc);
    if (tc->vs_depth == 1) {
        if (tc->vs[0].kind == TJIT_VS_INT_RAX) {
            x_movd_xr(&tc->code, 3, X_RAX);
            tc->vs[0].kind = TJIT_VS_INT_XMM3;
        } else if (tc->vs[0].kind == TJIT_VS_F64_XMM0) {
            x_movapd_xx(&tc->code, 3, 0);
            tc->vs[0].kind = TJIT_VS_F64_XMM3;
        } else if (tc->vs[0].kind == TJIT_VS_VAL_REG) {
            /* G6-1a: Pack full 16B JSValue (RAX=u64, RDX=tag32) into 128-bit XMM3 without touching [R13]! */
            x_movq_xr(&tc->code, 3, X_RAX);
            x_movsxd(&tc->code, X_RDX, X_RDX);
            x_movq_xr(&tc->code, 2, X_RDX);
            x_punpcklqdq(&tc->code, 3, 2);
            tc->vs[0].kind = TJIT_VS_VAL_XMM3;
        } else if (tc_vs_uses_rax(tc->vs[0].kind)) {
            tc_vs_flush_bottom(tc);
        }
    }
}

static void tc_vs_prepare_push_xmm0(TJitCompiler *tc)
{
    if (tc->vs_depth == 2)
        tc_vs_flush_bottom(tc);
    if (tc->vs_depth == 1) {
        if (tc->vs[0].kind == TJIT_VS_F64_XMM0) {
            x_movapd_xx(&tc->code, 3, 0);
            tc->vs[0].kind = TJIT_VS_F64_XMM3;
        } else if (tc->vs[0].kind == TJIT_VS_INT_RAX) {
            x_movd_xr(&tc->code, 3, X_RAX);
            tc->vs[0].kind = TJIT_VS_INT_XMM3;
        } else if (tc->vs[0].kind == TJIT_VS_VAL_REG) {
            x_movq_xr(&tc->code, 3, X_RAX);
            x_movsxd(&tc->code, X_RDX, X_RDX);
            x_movq_xr(&tc->code, 2, X_RDX);
            x_punpcklqdq(&tc->code, 3, 2);
            tc->vs[0].kind = TJIT_VS_VAL_XMM3;
        }
    }
}

static inline void tc_vs_push_imm(TJitCompiler *tc, int32_t imm, int32_t tag)
{
    tc_vs_prepare_push_no_reg(tc);
    int d = tc->vs_depth++;
    tc->vs[d].kind = TJIT_VS_CONST_IMM;
    tc->vs[d].base_reg = 0;
    tc->vs[d].disp = 0;
    tc->vs[d].imm = imm;
    tc->vs[d].tag = tag;
}

static inline void tc_vs_push_borrow(TJitCompiler *tc, uint8_t base_reg, int32_t disp)
{
    tc_vs_prepare_push_no_reg(tc);
    int d = tc->vs_depth++;
    tc->vs[d].kind = TJIT_VS_BORROW;
    tc->vs[d].base_reg = base_reg;
    tc->vs[d].disp = disp;
    tc->vs[d].imm = 0;
    tc->vs[d].tag = 0;
}

static inline void tc_vs_push_reg(TJitCompiler *tc, uint8_t kind)
{
    int d = tc->vs_depth++;
    tc->vs[d].kind = kind;
    tc->vs[d].base_reg = 0;
    tc->vs[d].disp = 0;
    tc->vs[d].imm = 0;
    tc->vs[d].tag = 0;
}

static inline void tc_vs_unborrow_slot(TJitCompiler *tc, uint8_t base_reg, int32_t disp)
{
    for (int i = 0; i < tc->vs_depth; i++) {
        if (tc->vs[i].kind == TJIT_VS_BORROW && tc->vs[i].base_reg == base_reg &&
            tc->vs[i].disp == disp) {
            tc_flush_tos(tc);
            return;
        }
    }
}

static inline int tc_can_borrow_slot(const TJitCompiler *tc, int is_arg, uint32_t idx)
{
    if (!tc->can_borrow_base)
        return 0;
    const JSFunctionBytecode *b = tc->b;
    if (is_arg) {
        if (tc->has_mapped_args || idx >= (uint32_t)b->arg_count)
            return 0;
        if (idx < 64u ? ((tc->aliased_arg_mask >> idx) & 1u) : tc->has_high_arg_alias)
            return 0;
    } else {
        if (idx >= (uint32_t)b->var_count)
            return 0;
        if (idx < 64u ? ((tc->aliased_loc_mask >> idx) & 1u) : tc->has_high_loc_alias)
            return 0;
    }
    if (b->vardefs) {
        uint32_t vdi = is_arg ? idx : ((uint32_t)b->arg_count + idx);
        if (vdi < (uint32_t)(b->arg_count + b->var_count) && b->vardefs[vdi].is_captured)
            return 0;
        return 1;
    }
    return (b->var_ref_count == 0 && !tc->has_fclosure_op);
}

/* ---- G5-1 & G5-2: Two-Gear Zero-SSA Slot Known-Tag, XMM4..XMM11 & LICM Helpers ---- */
static void tc_sc_reset_all(TJitCompiler *tc)
{
    memset(tc->sc, 0, sizeof(tc->sc));
    for (int i = 0; i < TJIT_SC_MAX; i++)
        tc->sc[i].xmm = -1;
    tc->sc_next_xmm = 0;
}

static void tc_sc_on_label(TJitCompiler *tc)
{
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (tc->sc[i].valid && !tc->sc[i].pinned) {
            tc->sc[i].valid = 0;
            tc->sc[i].xmm = -1;
        }
    }
}

static int tc_has_live_xmm_or_vreg(const TJitCompiler *tc)
{
    for (int i = 0; i < tc->vs_depth; i++) {
        uint8_t k = tc->vs[i].kind;
        if (k != TJIT_VS_CONST_IMM && k != TJIT_VS_BORROW)
            return 1;
    }
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (tc->sc[i].valid && tc->sc[i].xmm >= 4 &&
            (tc->sc[i].ktag == TJIT_KTAG_INT || tc->sc[i].ktag == TJIT_KTAG_F64))
            return 1;
    }
    return 0;
}

static int tc_try_emit_compact_free_rax(TJitCompiler *tc, TJitRuntime *jrt, int allow_compact)
{
    if (!allow_compact || !tc->b || tc->b->byte_code_len < 640u || tc_has_live_xmm_or_vreg(tc))
        return 0;
    uint8_t *ds = tjit_ensure_dec_rc_rax_stub(jrt);
    if (!ds || !tjit_ptr_in_arena_res(jrt, ds))
        return 0;
    x_call_stub_r11(&tc->code, jrt, ds);
    return 1;
}

static void tc_sc_clear_xmm_unpinned(TJitCompiler *tc)
{
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (tc->sc[i].valid && !tc->sc[i].pinned)
            tc->sc[i].xmm = -1;
    }
}

/* Reload live XMM4..XMM15 using ONLY R11 as scratch so RAX, RDX, RCX, R8..R10, XMM0..XMM3 stay intact! */
static void tc_sc_emit_reload_live_xmm(TJitBuf *c, const TJitCompiler *tc)
{
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (tc->sc[i].valid && tc->sc[i].xmm >= 4 &&
            (tc->sc[i].ktag == TJIT_KTAG_INT || tc->sc[i].ktag == TJIT_KTAG_F64)) {
            if (tc->sc[i].is_vref) {
                x_mov_rm(c, X_R11, X_RBX, offsetof(TJitState, var_refs));
                x_mov_rm(c, X_R11, X_R11, (int32_t)(tc->sc[i].idx * 8));
                x_mov_rm(c, X_R11, X_R11, offsetof(JSVarRef, pvalue));
                if (tc->sc[i].ktag == TJIT_KTAG_F64) {
                    int32_t vr_f = tb_new_label(c), vr_d = tb_new_label(c);
                    x_cmp32_mi(c, X_R11, 8, JS_TAG_FLOAT64);
                    x_jcc(c, X_CC_E, vr_f);
                    x_cvtsi2sd_rm(c, tc->sc[i].xmm, X_R11, 0);
                    x_jmp(c, vr_d);
                    tb_bind(c, vr_f);
                    x_movsd_rm(c, tc->sc[i].xmm, X_R11, 0);
                    tb_bind(c, vr_d);
                } else {
                    x_mov32_rm(c, X_R11, X_R11, 0);
                    x_movd_xr(c, tc->sc[i].xmm, X_R11);
                }
            } else {
                int breg = tc->sc[i].is_arg ? X_R15 : X_R14;
                int32_t disp = (int32_t)(tc->sc[i].idx * 16);
                if (tc->sc[i].ktag == TJIT_KTAG_F64) {
                    int32_t sl_f = tb_new_label(c), sl_d = tb_new_label(c);
                    x_cmp32_mi(c, breg, disp + 8, JS_TAG_FLOAT64);
                    x_jcc(c, X_CC_E, sl_f);
                    x_cvtsi2sd_rm(c, tc->sc[i].xmm, breg, disp);
                    x_jmp(c, sl_d);
                    tb_bind(c, sl_f);
                    x_movsd_rm(c, tc->sc[i].xmm, breg, disp);
                    tb_bind(c, sl_d);
                } else {
                    x_mov32_rm(c, X_R11, breg, disp);
                    x_movd_xr(c, tc->sc[i].xmm, X_R11);
                }
            }
        }
    }
}

static TJitSlotEntry *tc_sc_find(TJitCompiler *tc, int is_arg, uint32_t idx)
{
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (tc->sc[i].valid && !tc->sc[i].is_vref && tc->sc[i].is_arg == (uint8_t)is_arg &&
            tc->sc[i].idx == idx)
            return &tc->sc[i];
    }
    return NULL;
}

static TJitSlotEntry *tc_sc_find_vref(TJitCompiler *tc, uint32_t vidx)
{
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (tc->sc[i].valid && tc->sc[i].is_vref && tc->sc[i].idx == vidx)
            return &tc->sc[i];
    }
    return NULL;
}

static inline int tc_sc_ktag_is_nonref(uint8_t kt)
{
    return kt >= TJIT_KTAG_INT && kt <= TJIT_KTAG_NONREF;
}

static TJitSlotEntry *tc_sc_get_or_alloc(TJitCompiler *tc, int is_arg, uint32_t idx)
{
    if (!tc_can_borrow_slot(tc, is_arg, idx) || idx > 0x7fffu)
        return NULL;
    TJitSlotEntry *e = tc_sc_find(tc, is_arg, idx);
    if (e)
        return e;
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (!tc->sc[i].valid) {
            memset(&tc->sc[i], 0, sizeof(tc->sc[i]));
            tc->sc[i].valid = 1;
            tc->sc[i].is_arg = (uint8_t)is_arg;
            tc->sc[i].xmm = -1;
            tc->sc[i].idx = idx;
            return &tc->sc[i];
        }
    }
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (!tc->sc[i].pinned && tc->sc[i].xmm < 0) {
            memset(&tc->sc[i], 0, sizeof(tc->sc[i]));
            tc->sc[i].valid = 1;
            tc->sc[i].is_arg = (uint8_t)is_arg;
            tc->sc[i].xmm = -1;
            tc->sc[i].idx = idx;
            return &tc->sc[i];
        }
    }
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        if (!tc->sc[i].pinned) {
            memset(&tc->sc[i], 0, sizeof(tc->sc[i]));
            tc->sc[i].valid = 1;
            tc->sc[i].is_arg = (uint8_t)is_arg;
            tc->sc[i].xmm = -1;
            tc->sc[i].idx = idx;
            return &tc->sc[i];
        }
    }
    return NULL;
}

static int tc_sc_assign_xmm(TJitCompiler *tc, TJitSlotEntry *e)
{
    if (!e)
        return -1;
    if (e->xmm >= 4)
        return e->xmm;
    if (!e->is_vref) {
        int sid = e->is_arg ? ((e->idx < TJIT_DFG_ARG_MAX) ? (int)(TJIT_DFG_LOC_MAX + e->idx) : -1)
                            : ((e->idx < TJIT_DFG_LOC_MAX) ? (int)e->idx : -1);
        if (sid >= 0 && tc->dfg_slot_xmm[sid] >= 4) {
            int cand = tc->dfg_slot_xmm[sid];
            int pinned_use = 0;
            for (int i = 0; i < TJIT_SC_MAX; i++) {
                if (&tc->sc[i] != e && tc->sc[i].valid && tc->sc[i].pinned &&
                    tc->sc[i].xmm == cand) {
                    pinned_use = 1;
                    break;
                }
            }
            if (!pinned_use) {
                for (int i = 0; i < TJIT_SC_MAX; i++) {
                    if (&tc->sc[i] != e && tc->sc[i].valid && !tc->sc[i].pinned &&
                        tc->sc[i].xmm == cand)
                        tc->sc[i].xmm = -1;
                }
                e->xmm = (int8_t)cand;
                return cand;
            }
        }
    }
    for (int att = 0; att < 12; att++) {
        int cand = 4 + ((tc->sc_next_xmm + att) % 12);
        if (tc->dfg_res_xmm_mask & (uint16_t)(1u << (cand - 4)))
            continue;
        int pinned_use = 0;
        for (int i = 0; i < TJIT_SC_MAX; i++) {
            if (tc->sc[i].valid && tc->sc[i].pinned && tc->sc[i].xmm == cand) {
                pinned_use = 1;
                break;
            }
        }
        if (pinned_use)
            continue;
        for (int i = 0; i < TJIT_SC_MAX; i++) {
            if (tc->sc[i].valid && !tc->sc[i].pinned && tc->sc[i].xmm == cand)
                tc->sc[i].xmm = -1;
        }
        tc->sc_next_xmm = (uint8_t)((cand - 4 + 1) % 12);
        e->xmm = (int8_t)cand;
        return cand;
    }
    return -1;
}

#ifdef QJS_PROPERTY_IC
static int tc_pic_site_has_getter(const JSPropertyICSite *site)
{
    if (!site || ((uintptr_t)site & 1u) != 0)
        return 1;
    if (site->primary.kind == JS_IC_GETTER)
        return 1;
    if (site->count >= 2 && site->count <= 4 && site->secondary) {
        for (int i = 0; i < (int)site->count - 1; i++) {
            if (site->secondary[i].kind == JS_IC_GETTER)
                return 1;
        }
    }
    return 0;
}
#endif

static int32_t tc_add_slow(TJitCompiler *tc, TJitSlowKind kind, uint32_t pc_off, int32_t resume_lbl,
                           int32_t branch_lbl, uint32_t arg1, uint32_t arg2)
{
    if (tc->code.oom)
        return -1;
    if (tc->stub_cnt >= tc->stub_cap) {
        uint32_t ncap = tc->stub_cap ? tc->stub_cap * 2 : 64;
        TJitSlowStub *ns = (TJitSlowStub *)realloc(tc->stubs, ncap * sizeof(TJitSlowStub));
        if (!ns) {
            tc->code.oom = 1;
            return -1;
        }
        tc->stubs = ns;
        tc->stub_cap = ncap;
    }
    int32_t lbl = tb_new_label(&tc->code);
    TJitSlowStub *s = &tc->stubs[tc->stub_cnt++];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->stub_lbl = lbl;
    s->resume_lbl = resume_lbl;
    s->branch_lbl = branch_lbl;
    s->pc_off = pc_off;
    s->arg1 = arg1;
    s->arg2 = arg2;
    s->ptr_arg = NULL;
    /* Snapshot live XMM4..XMM15 registers so Pass 2 restores them after any C call before jumping to resume_lbl! */
    for (int i = 0; i < TJIT_SC_MAX && s->xmm_rel_cnt < 12; i++) {
        if (tc->sc[i].valid && tc->sc[i].xmm >= 4 &&
            (tc->sc[i].ktag == TJIT_KTAG_INT || tc->sc[i].ktag == TJIT_KTAG_F64) &&
            tc->sc[i].idx <= 0xffffu) {
            if ((kind == TJIT_SLOW_INC_DEC_LOC || kind == TJIT_SLOW_ADD_LOC ||
                 kind == TJIT_SLOW_ADD_LOC_F64) &&
                !tc->sc[i].is_vref && !tc->sc[i].is_arg && tc->sc[i].idx == arg1)
                continue;
            TJitSlowXmmReload *xr = &s->xmm_rel[s->xmm_rel_cnt++];
            xr->xmm = (uint8_t)tc->sc[i].xmm;
            xr->kind = tc->sc[i].is_vref ? 2 : (tc->sc[i].is_arg ? 1 : 0);
            xr->is_f64 = (tc->sc[i].ktag == TJIT_KTAG_F64) ? 1 : 0;
            xr->idx = (uint16_t)tc->sc[i].idx;
        }
    }
    return lbl;
}

static void tc_emit_set_pc_sp(TJitBuf *c, JSFunctionBytecode *b, uint32_t pc_off)
{
    x_mov_mr(c, X_RBX, offsetof(TJitState, sp), X_R13);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)(b->byte_code_buf + pc_off));
    x_mov_mr(c, X_RBX, offsetof(TJitState, pc), X_RAX);
}

static uint8_t *tjit_ensure_call_helper_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->call_helper_stub)
        return jrt->call_helper_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t sf_ok = tb_new_label(c);
    x_arch_entry(c);
    x_cmp64_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
    x_jcc(c, X_CC_NE, sf_ok);
    x_sub64_ri(c, X_RSP, 56); /* 56 + 8 ret = 64B (16B aligned) */
    x_mov_mr(c, X_RSP, 0, X_RAX);
    x_mov_mr(c, X_RSP, 8, X_RSI);
    x_mov_mr(c, X_RSP, 16, X_RDX);
    x_mov_mr(c, X_RSP, 24, X_RCX);
    x_mov_mr(c, X_RSP, 32, X_R8);
    x_mov_mr(c, X_RSP, 40, X_R9);
    x_mov_rr(c, X_RDI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_RAX, X_RSP, 0);
    x_mov_rm(c, X_RSI, X_RSP, 8);
    x_mov_rm(c, X_RDX, X_RSP, 16);
    x_mov_rm(c, X_RCX, X_RSP, 24);
    x_mov_rm(c, X_R8, X_RSP, 32);
    x_mov_rm(c, X_R9, X_RSP, 40);
    x_add64_ri(c, X_RSP, 56);
    tb_bind(c, sf_ok);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_rr(c, X_RDI, X_RBX);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, sp));
    x_add64_ri(c, X_RSP, 8);
    x_ret(c);
    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->call_helper_stub = tjit_arena_publish_stub(jrt, &buf, "call_helper_stub");
    tb_free(&buf);
    return jrt->call_helper_stub;
}

static uint8_t *tjit_ensure_call_leaf_helper_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->call_leaf_helper_stub)
        return jrt->call_leaf_helper_stub;
    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    x_arch_entry(c);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_rr(c, X_RDI, X_RBX);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, sp));
    x_add64_ri(c, X_RSP, 8);
    x_ret(c);
    if (!tb_link(c) || c->oom) {
        tb_free(&buf);
        return NULL;
    }
    jrt->call_leaf_helper_stub = tjit_arena_publish_stub(jrt, &buf, "call_leaf_helper_stub");
    tb_free(&buf);
    return jrt->call_leaf_helper_stub;
}

static void tc_emit_call_helper_ex(TJitBuf *c, TJitRuntime *jrt, void *fn_ptr, int maybe_null_sf)
{
    int leaf_ok = (!maybe_null_sf || tjit_is_leaf_sf_safe_helper(fn_ptr));
    uint8_t *ch_stub =
        jrt ? (leaf_ok ? tjit_ensure_call_leaf_helper_stub(jrt) : tjit_ensure_call_helper_stub(jrt))
            : NULL;
    if (ch_stub) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)fn_ptr);
        x_call_stub(c, jrt, ch_stub);
        return;
    }
    if (leaf_ok)
        maybe_null_sf = 0;
    if (maybe_null_sf) {
        int32_t sf_ok = tb_new_label(c);
        x_cmp64_mi32(c, X_RBX, offsetof(TJitState, sf), 0);
        x_jcc(c, X_CC_NE, sf_ok);
        x_push(c, X_RSI);
        x_push(c, X_RDX);
        x_push(c, X_RCX);
        x_push(c, X_R8);
        x_mov_rr(c, X_RDI, X_RBX);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_lazy_init_leaf_sf);
        x_call_c_reg(c, X_RAX);
        x_pop(c, X_R8);
        x_pop(c, X_RCX);
        x_pop(c, X_RDX);
        x_pop(c, X_RSI);
        tb_bind(c, sf_ok);
    }
    x_mov_rr(c, X_RDI, X_RBX);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)fn_ptr);
    x_call_c_reg(c, X_RAX);
    x_mov_rm(c, X_R13, X_RBX, offsetof(TJitState, sp));
}
#define tc_emit_call_helper(c, fn_ptr) tc_emit_call_helper_ex((c), jrt, (fn_ptr), !is_coro)

static void tc_emit_bailout(TJitBuf *c, JSFunctionBytecode *b, uint32_t pc_off, int32_t exit_lbl)
{
    tc_emit_set_pc_sp(c, b, pc_off);
    x_mov32_mi32(c, X_RBX, offsetof(TJitState, exit_kind), TJIT_EXIT_BAILOUT);
    x_jmp(c, exit_lbl);
}

/* Shared tjit_op_size, tc_opcode_size & tc_branch_target live in tjit_internal.h */

static int tc_decode_get_slot(const uint8_t *bc, uint32_t pos, int *pbase, uint32_t *pidx,
                              uint32_t *psz)
{
    int op = bc[pos];
    if (op >= OP_get_loc0 && op <= OP_get_loc3) {
        *pbase = X_R14;
        *pidx = (uint32_t)(op - OP_get_loc0);
        *psz = 1;
        return 1;
    }
    if (op == OP_get_loc8) {
        *pbase = X_R14;
        *pidx = bc[pos + 1];
        *psz = 2;
        return 1;
    }
    if (op == OP_get_loc) {
        *pbase = X_R14;
        *pidx = get_u16(bc + pos + 1);
        *psz = 3;
        return 1;
    }
    if (op >= OP_get_arg0 && op <= OP_get_arg3) {
        *pbase = X_R15;
        *pidx = (uint32_t)(op - OP_get_arg0);
        *psz = 1;
        return 1;
    }
    if (op == OP_get_arg) {
        *pbase = X_R15;
        *pidx = get_u16(bc + pos + 1);
        *psz = 3;
        return 1;
    }
    return 0;
}

static int tc_decode_put_loc(const uint8_t *bc, uint32_t pos, uint32_t *pidx, uint32_t *psz)
{
    int op = bc[pos];
    if (op >= OP_put_loc0 && op <= OP_put_loc3) {
        *pidx = (uint32_t)(op - OP_put_loc0);
        *psz = 1;
        return 1;
    }
    if (op == OP_put_loc8) {
        *pidx = bc[pos + 1];
        *psz = 2;
        return 1;
    }
    if (op == OP_put_loc) {
        *pidx = get_u16(bc + pos + 1);
        *psz = 3;
        return 1;
    }
    return 0;
}

static int tc_decode_put_slot(const uint8_t *bc, uint32_t pos, int *pbase, uint32_t *pidx,
                              uint32_t *psz)
{
    int op = bc[pos];
    if (op >= OP_put_loc0 && op <= OP_put_loc3) {
        *pbase = X_R14;
        *pidx = (uint32_t)(op - OP_put_loc0);
        *psz = 1;
        return 1;
    }
    if (op == OP_put_loc8) {
        *pbase = X_R14;
        *pidx = bc[pos + 1];
        *psz = 2;
        return 1;
    }
    if (op == OP_put_loc) {
        *pbase = X_R14;
        *pidx = get_u16(bc + pos + 1);
        *psz = 3;
        return 1;
    }
    if (op >= OP_put_arg0 && op <= OP_put_arg3) {
        *pbase = X_R15;
        *pidx = (uint32_t)(op - OP_put_arg0);
        *psz = 1;
        return 1;
    }
    if (op == OP_put_arg) {
        *pbase = X_R15;
        *pidx = get_u16(bc + pos + 1);
        *psz = 3;
        return 1;
    }
    return 0;
}

static int tc_decode_set_slot(const uint8_t *bc, uint32_t pos, int *pbase, uint32_t *pidx,
                              uint32_t *psz)
{
    int op = bc[pos];
    if (op >= OP_set_loc0 && op <= OP_set_loc3) {
        *pbase = X_R14;
        *pidx = (uint32_t)(op - OP_set_loc0);
        *psz = 1;
        return 1;
    }
    if (op == OP_set_loc8) {
        *pbase = X_R14;
        *pidx = bc[pos + 1];
        *psz = 2;
        return 1;
    }
    if (op == OP_set_loc) {
        *pbase = X_R14;
        *pidx = get_u16(bc + pos + 1);
        *psz = 3;
        return 1;
    }
    if (op >= OP_set_arg0 && op <= OP_set_arg3) {
        *pbase = X_R15;
        *pidx = (uint32_t)(op - OP_set_arg0);
        *psz = 1;
        return 1;
    }
    if (op == OP_set_arg) {
        *pbase = X_R15;
        *pidx = get_u16(bc + pos + 1);
        *psz = 3;
        return 1;
    }
    return 0;
}

static int tc_decode_push_int(const uint8_t *bc, uint32_t pos, int32_t *pimm, uint32_t *psz)
{
    int op = bc[pos];
    if (op == OP_push_minus1) {
        *pimm = -1;
        *psz = 1;
        return 1;
    }
    if (op >= OP_push_0 && op <= OP_push_7) {
        *pimm = op - OP_push_0;
        *psz = 1;
        return 1;
    }
    if (op == OP_push_i8) {
        *pimm = (int8_t)bc[pos + 1];
        *psz = 2;
        return 1;
    }
    if (op == OP_push_i16) {
        *pimm = (int16_t)get_u16(bc + pos + 1);
        *psz = 3;
        return 1;
    }
    if (op == OP_push_i32) {
        *pimm = (int32_t)get_u32(bc + pos + 1);
        *psz = 5;
        return 1;
    }
    return 0;
}

static inline int tc_is_boundary(const uint8_t *boundaries, uint32_t p)
{
    return (boundaries[p >> 3] & (1u << (p & 7))) != 0;
}

static int tc_cmp_to_x86_cc(int op)
{
    switch (op) {
    case OP_lt:
        return X_CC_L;
    case OP_lte:
        return X_CC_LE;
    case OP_gt:
        return X_CC_G;
    case OP_gte:
        return X_CC_GE;
    case OP_eq:
    case OP_strict_eq:
        return X_CC_E;
    case OP_neq:
    case OP_strict_neq:
        return X_CC_NE;
    default:
        return -1;
    }
}

/* ---- DFG-Lite v2: Tier-2 Speculative & Branch-Refined Forward Abstract Interpreter ---- */
#define TJIT_DFG_TOP 0u
#define TJIT_DFG_BOT 7u
#define TJIT_DFG_SH_TOP 0xffu

typedef struct TJitDfgShapeInfo {
    JSShape *shape;
    void *anchor_site;
    uint32_t anchor_slot;
} TJitDfgShapeInfo;

typedef struct TJitDfgLoopXmm {
    uint32_t hdr_pc;
    uint32_t end_pc;
    int32_t orig_hdr_lbl;
    int32_t inner_hdr_lbl;
    uint8_t nslots;
    uint8_t has_spec_guard;
    struct {
        uint8_t is_arg;
        uint8_t ktag;
        uint8_t xmm;
        uint8_t spec_hdr;
        uint32_t idx;
    } slots[12];
} TJitDfgLoopXmm;

typedef struct TJitDfgPlan {
    uint8_t valid;
    uint8_t spec_enabled;
    uint8_t has_t2_cand;
    uint8_t has_loop_arith;
    uint8_t uses_jrt_scratch;
    TJitRuntime *scratch_owner;
    uint8_t *reached;
    uint8_t *ktag;
    uint8_t *sound_ktag;
    uint64_t *tdz;
    uint8_t *this_obj_known;
    uint8_t
        *spec_int_pc; /* 1 = Tier-2 speculative INT32 (deopts on jo), 2 = sound bounded non-ovf */
    uint8_t *anchor_gf_sh; /* at g_pos: 1..63 sh_id if active KnownShape Anchor */
    uint16_t
        *elide_gf_slot; /* at g_pos: (slot + 1) if dominated KnownShape Consumer (own data prop) */
    uint16_t *elide_pf_slot; /* at pf_pos: (slot + 1) if dominated KnownShape JS_IC_REPLACE */
    uint8_t *dfg_sh; /* [bc_len * 13] incoming KnownShape sh_id (0=unk, 1..63=sh_id, 255=TOP) */
    uint16_t
        *label_xmm_mask; /* [bc_len] 12-bit mask of XMM4..15 proven live across incoming edges */
    int8_t slot_xmm[TJIT_SC_MAX];
    uint16_t res_xmm_mask;
    uint8_t shape_cnt;
    TJitDfgShapeInfo shapes[64];
    uint8_t loop_cnt;
    TJitDfgLoopXmm loops[8];
} TJitDfgPlan;

static void tc_dfg_free(TJitDfgPlan *p)
{
    if (!p)
        return;
    if (p->uses_jrt_scratch) {
        if (p->scratch_owner)
            p->scratch_owner->dfg_scratch_busy = 0u;
    } else {
        free(p->reached);
        if (p->ktag != p->sound_ktag)
            free(p->ktag);
        free(p->sound_ktag);
        free(p->tdz);
        free(p->this_obj_known);
        free(p->spec_int_pc);
        free(p->anchor_gf_sh);
        free(p->elide_gf_slot);
        free(p->elide_pf_slot);
        free(p->dfg_sh);
        free(p->label_xmm_mask);
    }
    memset(p, 0, sizeof(*p));
}

static inline uint8_t tc_dfg_is_nonref(uint8_t k)
{
    return k >= TJIT_KTAG_INT && k <= TJIT_KTAG_NONREF;
}

static inline uint8_t tc_dfg_is_num(uint8_t k)
{
    return k == TJIT_KTAG_INT || k == TJIT_KTAG_F64 || k == TJIT_KTAG_NUM;
}

static inline uint8_t tc_dfg_is_num_or_bool(uint8_t k)
{
    return k >= TJIT_KTAG_INT && k <= TJIT_KTAG_NUM;
}

static inline uint8_t tc_dfg_meet(uint8_t a, uint8_t b)
{
    if (a == TJIT_DFG_TOP)
        return b;
    if (b == TJIT_DFG_TOP || a == b)
        return a;
    if (tc_dfg_is_num(a) && tc_dfg_is_num(b))
        return TJIT_KTAG_NUM;
    if (tc_dfg_is_nonref(a) && tc_dfg_is_nonref(b))
        return TJIT_KTAG_NONREF;
    return TJIT_DFG_BOT;
}

static inline uint8_t tc_dfg_meet_sh(uint8_t a, uint8_t b)
{
    if (a == TJIT_DFG_SH_TOP)
        return b;
    if (b == TJIT_DFG_SH_TOP || a == b)
        return a;
    return 0u;
}

static void tc_dfg_apply_on_label(TJitCompiler *tc, const uint8_t *in_kt, uint16_t xmm_mask)
{
    for (uint32_t s = 0; s < (uint32_t)TJIT_SC_MAX; s++) {
        uint8_t kt = in_kt[s];
        if (tc_dfg_is_nonref(kt) || kt == TJIT_KTAG_OBJECT) {
            int is_a = (s >= TJIT_DFG_LOC_MAX) ? 1 : 0;
            uint32_t idx = is_a ? (s - TJIT_DFG_LOC_MAX) : s;
            TJitSlotEntry *se = tc_sc_get_or_alloc(tc, is_a, idx);
            if (se && !se->pinned) {
                se->ktag = kt;
                int8_t dx = tc->dfg_slot_xmm[s];
                if ((kt == TJIT_KTAG_INT || kt == TJIT_KTAG_F64) && dx >= 4 &&
                    (xmm_mask & (uint16_t)(1u << (dx - 4)))) {
                    se->xmm = dx;
                } else {
                    se->xmm = -1;
                }
            }
        }
    }
}

static int tc_dfg_merge_edge_v2(uint32_t tgt, uint32_t n_loc, uint32_t n_arg,
                                const uint8_t cur_kt[TJIT_SC_MAX],
                                const uint8_t cur_sh[TJIT_DFG_SH_STRIDE], uint8_t cur_th_obj,
                                uint64_t cur_ub, uint64_t cur_lb, uint16_t cur_xm,
                                const uint8_t cur_stk[4], const uint8_t cur_stk_sh[4],
                                int32_t nxt_sp, uint64_t cur_tdz, uint8_t *reached, uint8_t *dfg_kt,
                                uint8_t *dfg_sh, uint8_t *dfg_th_obj, uint64_t *dfg_ub,
                                uint64_t *dfg_lb, uint16_t *dfg_xm, uint8_t *dfg_stk,
                                uint8_t *dfg_stk_sh, uint64_t *dfg_tdz)
{
    int chg = 0;
    int lim = (nxt_sp < 4) ? (int)nxt_sp : 4;
    if (!reached[tgt]) {
        reached[tgt] = 1u;
        chg = 1;
        uint8_t *dst0 = &dfg_kt[(size_t)tgt * (size_t)TJIT_SC_MAX];
        if (n_loc > 0)
            memcpy(dst0, cur_kt, n_loc);
        if (n_arg > 0)
            memcpy(dst0 + TJIT_DFG_LOC_MAX, cur_kt + TJIT_DFG_LOC_MAX, n_arg);
        if (dfg_sh) {
            uint8_t *dsh0 = &dfg_sh[(size_t)tgt * (size_t)TJIT_DFG_SH_STRIDE];
            if (n_loc > 0)
                memcpy(dsh0, cur_sh, n_loc);
            if (n_arg > 0)
                memcpy(dsh0 + TJIT_DFG_LOC_MAX, cur_sh + TJIT_DFG_LOC_MAX, n_arg);
            dsh0[TJIT_SC_MAX] = cur_sh[TJIT_SC_MAX];
        }
        dfg_th_obj[tgt] = cur_th_obj;
        dfg_ub[tgt] = cur_ub;
        dfg_lb[tgt] = cur_lb;
        dfg_xm[tgt] = cur_xm;
        for (int k = 0; k < lim; k++) {
            dfg_stk[(size_t)tgt * 4u + (size_t)k] = cur_stk[k];
            if (dfg_stk_sh)
                dfg_stk_sh[(size_t)tgt * 4u + (size_t)k] = cur_stk_sh[k];
        }
        dfg_tdz[tgt] = cur_tdz;
        return chg;
    }
    uint8_t *dst_kt = &dfg_kt[(size_t)tgt * (size_t)TJIT_SC_MAX];
    for (uint32_t s = 0; s < n_loc; s++) {
        uint8_t m = tc_dfg_meet(dst_kt[s], cur_kt[s]);
        if (m != dst_kt[s]) {
            dst_kt[s] = m;
            chg = 1;
        }
    }
    for (uint32_t a = 0; a < n_arg; a++) {
        uint32_t s = TJIT_DFG_LOC_MAX + a;
        uint8_t m = tc_dfg_meet(dst_kt[s], cur_kt[s]);
        if (m != dst_kt[s]) {
            dst_kt[s] = m;
            chg = 1;
        }
    }
    if (dfg_sh) {
        uint8_t *dst_sh = &dfg_sh[(size_t)tgt * (size_t)TJIT_DFG_SH_STRIDE];
        for (uint32_t s = 0; s < n_loc; s++) {
            uint8_t ms = tc_dfg_meet_sh(dst_sh[s], cur_sh[s]);
            if (ms != dst_sh[s]) {
                dst_sh[s] = ms;
                chg = 1;
            }
        }
        for (uint32_t a = 0; a < n_arg; a++) {
            uint32_t s = TJIT_DFG_LOC_MAX + a;
            uint8_t ms = tc_dfg_meet_sh(dst_sh[s], cur_sh[s]);
            if (ms != dst_sh[s]) {
                dst_sh[s] = ms;
                chg = 1;
            }
        }
        {
            uint8_t ms = tc_dfg_meet_sh(dst_sh[TJIT_SC_MAX], cur_sh[TJIT_SC_MAX]);
            if (ms != dst_sh[TJIT_SC_MAX]) {
                dst_sh[TJIT_SC_MAX] = ms;
                chg = 1;
            }
        }
    }
    uint8_t nth = (uint8_t)(dfg_th_obj[tgt] & cur_th_obj);
    if (nth != dfg_th_obj[tgt]) {
        dfg_th_obj[tgt] = nth;
        chg = 1;
    }
    uint64_t nub = dfg_ub[tgt] & cur_ub;
    if (nub != dfg_ub[tgt]) {
        dfg_ub[tgt] = nub;
        chg = 1;
    }
    uint64_t nlb = dfg_lb[tgt] & cur_lb;
    if (nlb != dfg_lb[tgt]) {
        dfg_lb[tgt] = nlb;
        chg = 1;
    }
    uint16_t nxm = (uint16_t)(dfg_xm[tgt] & cur_xm);
    if (nxm != dfg_xm[tgt]) {
        dfg_xm[tgt] = nxm;
        chg = 1;
    }
    uint8_t *dst_st = &dfg_stk[(size_t)tgt * 4u];
    uint8_t *dst_ssh = dfg_stk_sh ? &dfg_stk_sh[(size_t)tgt * 4u] : NULL;
    for (int k = 0; k < lim; k++) {
        uint8_t m = tc_dfg_meet(dst_st[k], cur_stk[k]);
        if (m != dst_st[k]) {
            dst_st[k] = m;
            chg = 1;
        }
        if (dst_ssh) {
            uint8_t ms = tc_dfg_meet_sh(dst_ssh[k], cur_stk_sh[k]);
            if (ms != dst_ssh[k]) {
                dst_ssh[k] = ms;
                chg = 1;
            }
        }
    }
    uint64_t nt = dfg_tdz[tgt] & cur_tdz;
    if (nt != dfg_tdz[tgt]) {
        dfg_tdz[tgt] = nt;
        chg = 1;
    }
    return chg;
}

static uint8_t tc_dfg_intern_shape(TJitDfgPlan *plan, JSShape *sh, void *site, uint32_t slot)
{
    if (!sh || !sh->is_hashed)
        return 0u;
    for (uint8_t id = 1; id <= plan->shape_cnt; id++) {
        if (plan->shapes[id].shape == sh)
            return id;
    }
    if (plan->shape_cnt >= 63u)
        return 0u;
    uint8_t nid = ++plan->shape_cnt;
    plan->shapes[nid].shape = sh;
    plan->shapes[nid].anchor_site = site;
    plan->shapes[nid].anchor_slot = slot;
    return nid;
}

static int tc_dfg_run_fixed_point(JSContext *ctx, TJitRuntime *jrt, const TJitCompiler *tc,
                                  const JSFunctionBytecode *b, const uint8_t *bc, uint32_t bc_len,
                                  const int16_t *sp_h, const uint8_t *op_npop,
                                  const uint8_t *op_npush, uint64_t slot_ok,
                                  uint64_t tdz_track_mask,
#ifdef QJS_PROPERTY_IC
                                  JSPropertyIC *ic_slab,
#endif
                                  int allow_spec, TJitDfgPlan *plan, uint8_t *reached,
                                  uint8_t *dfg_kt, uint8_t *dfg_sh, uint8_t *dfg_th_obj,
                                  uint16_t *dfg_xm, uint64_t *dfg_tdz, uint8_t *spec_int_out)
{
    const uint32_t n_loc =
        ((uint32_t)b->var_count < TJIT_DFG_LOC_MAX) ? (uint32_t)b->var_count : TJIT_DFG_LOC_MAX;
    const uint32_t n_arg =
        ((uint32_t)b->arg_count < TJIT_DFG_ARG_MAX) ? (uint32_t)b->arg_count : TJIT_DFG_ARG_MAX;
    const size_t stk_clr_len =
        ((size_t)b->stack_size + 4u < 132u) ? ((size_t)b->stack_size + 4u) : 132u;
    uint8_t *dfg_stk = (uint8_t *)calloc((size_t)bc_len * 4u, 1);
    uint8_t *dfg_stk_sh = (allow_spec && dfg_sh) ? (uint8_t *)malloc((size_t)bc_len * 4u) : NULL;
    uint64_t *dfg_ub = (uint64_t *)malloc((size_t)bc_len * sizeof(uint64_t));
    uint64_t *dfg_lb = (uint64_t *)malloc((size_t)bc_len * sizeof(uint64_t));
    if (!dfg_stk || ((allow_spec && dfg_sh) && !dfg_stk_sh) || !dfg_ub || !dfg_lb) {
        free(dfg_stk);
        free(dfg_stk_sh);
        free(dfg_ub);
        free(dfg_lb);
        return 0;
    }
    memset(reached, 0, bc_len);
    memset(dfg_kt, 0, (size_t)bc_len * (size_t)TJIT_SC_MAX);
    if (dfg_sh)
        memset(dfg_sh, TJIT_DFG_SH_TOP, (size_t)bc_len * (size_t)TJIT_DFG_SH_STRIDE);
    if (dfg_stk_sh)
        memset(dfg_stk_sh, TJIT_DFG_SH_TOP, (size_t)bc_len * 4u);
    memset(dfg_th_obj, 1, bc_len);
    memset(dfg_ub, 0xff, (size_t)bc_len * sizeof(uint64_t));
    memset(dfg_lb, 0xff, (size_t)bc_len * sizeof(uint64_t));
    for (uint32_t xi = 0; xi < bc_len; xi++)
        dfg_xm[xi] = 0x0fffu;
    memset(dfg_tdz, 0xff, (size_t)bc_len * sizeof(uint64_t));
    if (spec_int_out)
        memset(spec_int_out, 0, bc_len);

    reached[0] = 1u;
    for (uint32_t s = 0; s < (uint32_t)TJIT_SC_MAX; s++) {
        uint8_t kt0 = (s < TJIT_DFG_LOC_MAX && (slot_ok & (UINT64_C(1) << s))) ? TJIT_KTAG_NONREF
                                                                               : TJIT_DFG_BOT;
        if (allow_spec && s >= TJIT_DFG_LOC_MAX && (s - TJIT_DFG_LOC_MAX) < 5u &&
            (slot_ok & (UINT64_C(1) << s)) && b->aot_arg_types != 0u) {
            uint32_t at = (b->aot_arg_types >> ((s - TJIT_DFG_LOC_MAX) * 3u)) & 7u;
            if (at == QBC_AOT_ARG_INT)
                kt0 = TJIT_KTAG_INT;
            else if (at == QBC_AOT_ARG_F64)
                kt0 = TJIT_KTAG_F64;
            else if (at == QBC_AOT_ARG_BOOL)
                kt0 = TJIT_KTAG_BOOL;
        }
        dfg_kt[s] = kt0;
    }
    if (dfg_sh)
        memset(&dfg_sh[0], 0, (size_t)TJIT_DFG_SH_STRIDE);
    dfg_th_obj[0] = 0u;
    dfg_ub[0] = 0u;
    dfg_lb[0] = 0u;
    dfg_xm[0] = 0u;
    dfg_tdz[0] = tdz_track_mask;

    int converged = 0;
    for (int pass = 0; pass < 18; pass++) {
        int chg = 0;
        int8_t pred_sid = -1;
        int32_t pred_sp = -1;
        uint8_t pred_t_kt = 0, pred_f_kt = 0;
        uint8_t pred_t_sh = 0, pred_f_sh = 0;
        uint8_t pred_t_ub = 0, pred_f_ub = 0;
        uint8_t pred_t_lb = 0, pred_f_lb = 0;
        int8_t stk_src[132];
        int32_t stk_cval[132];
        uint8_t stk_has_cint[132];
        memset(stk_src, -1, stk_clr_len);
        memset(stk_has_cint, 0, stk_clr_len);

        for (uint32_t p = 0; p < bc_len;) {
            int op = bc[p];
            int sz = tc_opcode_size(op);
            if (tc->pc_labels[p] >= 0 || tc_is_boundary(tc->boundaries, p)) {
                pred_sid = -1;
                memset(stk_src, -1, stk_clr_len);
                memset(stk_has_cint, 0, stk_clr_len);
            }
            if (!reached[p] || sp_h[p] < 0) {
                pred_sid = -1;
                p += (uint32_t)sz;
                continue;
            }
            int spec_here = allow_spec && (dfg_sh != NULL);
            int32_t cur_sp = sp_h[p];
            uint8_t cur_kt[TJIT_SC_MAX] = {0};
            uint8_t cur_sh[TJIT_DFG_SH_STRIDE] = {0};
            uint8_t stk[132];
            uint8_t stk_sh[132];
            const uint8_t *src_kt = &dfg_kt[(size_t)p * (size_t)TJIT_SC_MAX];
            if (n_loc > 0)
                memcpy(cur_kt, src_kt, n_loc);
            if (n_arg > 0)
                memcpy(cur_kt + TJIT_DFG_LOC_MAX, src_kt + TJIT_DFG_LOC_MAX, n_arg);
            if (dfg_sh) {
                const uint8_t *src_sh = &dfg_sh[(size_t)p * (size_t)TJIT_DFG_SH_STRIDE];
                for (uint32_t s = 0; s < n_loc; s++)
                    cur_sh[s] = (src_sh[s] == TJIT_DFG_SH_TOP) ? 0u : src_sh[s];
                for (uint32_t a = 0; a < n_arg; a++) {
                    uint32_t s = TJIT_DFG_LOC_MAX + a;
                    cur_sh[s] = (src_sh[s] == TJIT_DFG_SH_TOP) ? 0u : src_sh[s];
                }
                cur_sh[TJIT_SC_MAX] =
                    (src_sh[TJIT_SC_MAX] == TJIT_DFG_SH_TOP) ? 0u : src_sh[TJIT_SC_MAX];
            }
            uint8_t cur_th_obj = dfg_th_obj[p];
            uint64_t cur_ub = dfg_ub[p];
            uint64_t cur_lb = dfg_lb[p];
            if (tc->backedge_tgts[p >> 3] & (1u << (p & 7)))
                dfg_xm[p] = 0u;
            uint16_t cur_xm = (uint16_t)(dfg_xm[p] & plan->res_xmm_mask);
            for (int k = 0; k < cur_sp; k++) {
                stk[k] = (k < 4) ? dfg_stk[(size_t)p * 4u + (size_t)k] : TJIT_DFG_BOT;
                uint8_t sks = (dfg_stk_sh && k < 4) ? dfg_stk_sh[(size_t)p * 4u + (size_t)k] : 0u;
                stk_sh[k] = (sks == TJIT_DFG_SH_TOP) ? 0u : sks;
            }
            uint64_t cur_tdz = dfg_tdz[p];
            if (spec_int_out)
                spec_int_out[p] = 0u;

            int npop = op_npop[op], npush = op_npush[op];
            if (op == OP_call || op == OP_call_constructor || op == OP_call_method ||
                op == OP_array_from)
                npop += (int)get_u16(bc + p + 1);
            else if (op >= OP_call0 && op <= OP_call3)
                npop += (op - OP_call0);
            else if (op == OP_tail_call || op == OP_tail_call_method)
                npop += (int)get_u16(bc + p + 1);

            if (op == OP_return || op == OP_return_undef || op == OP_return_async ||
                op == OP_throw || op == OP_throw_error || op == OP_tail_call ||
                op == OP_tail_call_method) {
                pred_sid = -1;
                p += (uint32_t)sz;
                continue;
            }

            /* Peephole KnownShape Anchor/Consumer lookahead for `OP_push_this + OP_get_field*` & `get_slot + OP_get_field*` */
#ifdef QJS_PROPERTY_IC
            if (allow_spec && ic_slab && ctx->rt->property_ic_mode == 1 &&
                b->property_ic != JS_IC_DISABLED) {
                int p_rb = 0;
                uint32_t p_idx = 0, p_sz = 0;
                int cand_sid = -1;
                uint32_t g_pos = 0;
                if (op == OP_push_this && p + 1u < bc_len &&
                    !tc_is_boundary(tc->boundaries, p + 1u) &&
                    (bc[p + 1u] == OP_get_field || bc[p + 1u] == OP_get_field2)) {
                    cand_sid = TJIT_SC_MAX;
                    g_pos = p + 1u;
                } else if (tc_decode_get_slot(bc, p, &p_rb, &p_idx, &p_sz) && p + p_sz < bc_len &&
                           !tc_is_boundary(tc->boundaries, p + p_sz) &&
                           (bc[p + p_sz] == OP_get_field || bc[p + p_sz] == OP_get_field2)) {
                    int is_a = (p_rb == X_R15);
                    if ((is_a ? (p_idx < TJIT_DFG_ARG_MAX) : (p_idx < TJIT_DFG_LOC_MAX)) &&
                        (slot_ok & (UINT64_C(1) << (is_a ? (TJIT_DFG_LOC_MAX + p_idx) : p_idx)))) {
                        cand_sid = (int)(is_a ? (TJIT_DFG_LOC_MAX + p_idx) : p_idx);
                        g_pos = p + p_sz;
                    }
                }
                /* Exclude `<slot>.charCodeAt(<slot>)` string peephole from object KnownShape anchoring */
                if (cand_sid >= 0 && cand_sid < TJIT_SC_MAX && bc[g_pos] == OP_get_field2 &&
                    (tc_try_prepare_cca_stub(ctx, jrt, get_u32(bc + g_pos + 1)) ||
                     tc_try_prepare_arr_pop_push_stub(ctx, jrt, get_u32(bc + g_pos + 1), 0) ||
                     tc_try_prepare_arr_pop_push_stub(ctx, jrt, get_u32(bc + g_pos + 1), 1))) {
                    cand_sid = -1;
                }
                if (cand_sid >= 0 && g_pos + 5u <= bc_len) {
                    int is_f2 = (bc[g_pos] == OP_get_field2);
                    JSPropertyICSite *gsite =
                        ((g_pos >> 2) < ic_slab->map_count) ? ic_slab->map[g_pos >> 2] : NULL;
                    int monomorphic_own =
                        (tjit_ic_is_site_ptr(gsite) && !gsite->megamorphic && gsite->count == 1 &&
                         gsite->primary.kind == JS_IC_OWN && gsite->primary.shape &&
                         gsite->primary.shape->is_hashed && gsite->primary.slot <= 4096u);
                    if (monomorphic_own) {
                        uint8_t cur_s = cur_sh[cand_sid];
                        if (cur_s != 0u && plan->shapes[cur_s].shape == gsite->primary.shape) {
                            /* Dominated Consumer! Pure own-slot load -> preserves ALL KnownShapes & XMM! */
                            pred_sid = -1;
                            if (is_f2) {
                                stk[cur_sp] = TJIT_KTAG_OBJECT;
                                stk_sh[cur_sp] = cur_s;
                                stk_src[cur_sp] = (int8_t)cand_sid;
                                stk_has_cint[cur_sp] = 0;
                                stk[cur_sp + 1] = TJIT_DFG_BOT;
                                stk_sh[cur_sp + 1] = 0u;
                                stk_src[cur_sp + 1] = -1;
                                stk_has_cint[cur_sp + 1] = 0;
                            } else {
                                stk[cur_sp] = TJIT_DFG_BOT;
                                stk_sh[cur_sp] = 0u;
                                stk_src[cur_sp] = -1;
                                stk_has_cint[cur_sp] = 0;
                            }
                            int32_t af_sp = cur_sp + (is_f2 ? 2 : 1);
                            uint8_t out_s4[4] = {TJIT_DFG_BOT, TJIT_DFG_BOT, TJIT_DFG_BOT,
                                                 TJIT_DFG_BOT};
                            uint8_t out_sh4[4] = {0, 0, 0, 0};
                            for (int k = 0; k < 4 && k < af_sp; k++) {
                                out_s4[k] = stk[k];
                                out_sh4[k] = stk_sh[k];
                            }
                            /* Also populate intermediate g_pos state for inspection */
                            reached[g_pos] = 1u;
                            if (n_loc > 0)
                                memcpy(&dfg_kt[(size_t)g_pos * (size_t)TJIT_SC_MAX], cur_kt, n_loc);
                            if (n_arg > 0)
                                memcpy(
                                    &dfg_kt[(size_t)g_pos * (size_t)TJIT_SC_MAX + TJIT_DFG_LOC_MAX],
                                    cur_kt + TJIT_DFG_LOC_MAX, n_arg);
                            if (dfg_sh)
                                memcpy(&dfg_sh[(size_t)g_pos * (size_t)TJIT_DFG_SH_STRIDE], cur_sh,
                                       (size_t)TJIT_DFG_SH_STRIDE);
                            dfg_th_obj[g_pos] = cur_th_obj;
                            dfg_tdz[g_pos] = cur_tdz;
                            if (g_pos + 5u < bc_len)
                                chg |= tc_dfg_merge_edge_v2(
                                    g_pos + 5u, n_loc, n_arg, cur_kt, cur_sh, cur_th_obj, cur_ub,
                                    cur_lb, cur_xm, out_s4, out_sh4, af_sp, cur_tdz, reached,
                                    dfg_kt, dfg_sh, dfg_th_obj, dfg_ub, dfg_lb, dfg_xm, dfg_stk,
                                    dfg_stk_sh, dfg_tdz);
                            p = g_pos + 5u;
                            continue;
                        } else if (spec_here && cur_s == 0u) {
                            /* Candidate Anchor! Establishes KnownShape on fallthrough */
                            uint8_t nsh = tc_dfg_intern_shape(plan, gsite->primary.shape, gsite,
                                                              gsite->primary.slot);
                            if (nsh != 0u) {
                                reached[g_pos] = 1u;
                                if (n_loc > 0)
                                    memcpy(&dfg_kt[(size_t)g_pos * (size_t)TJIT_SC_MAX], cur_kt,
                                           n_loc);
                                if (n_arg > 0)
                                    memcpy(&dfg_kt[(size_t)g_pos * (size_t)TJIT_SC_MAX +
                                                   TJIT_DFG_LOC_MAX],
                                           cur_kt + TJIT_DFG_LOC_MAX, n_arg);
                                if (dfg_sh)
                                    memcpy(&dfg_sh[(size_t)g_pos * (size_t)TJIT_DFG_SH_STRIDE],
                                           cur_sh, (size_t)TJIT_DFG_SH_STRIDE);
                                dfg_th_obj[g_pos] = cur_th_obj;
                                dfg_tdz[g_pos] = cur_tdz;
                                cur_sh[cand_sid] = nsh;
                                if (cand_sid == TJIT_SC_MAX)
                                    cur_th_obj = 1u;
                                else
                                    cur_kt[cand_sid] = TJIT_KTAG_OBJECT;
                                pred_sid = -1;
                                if (is_f2) {
                                    stk[cur_sp] = TJIT_KTAG_OBJECT;
                                    stk_sh[cur_sp] = nsh;
                                    stk_src[cur_sp] = (int8_t)cand_sid;
                                    stk_has_cint[cur_sp] = 0;
                                    stk[cur_sp + 1] = TJIT_DFG_BOT;
                                    stk_sh[cur_sp + 1] = 0u;
                                    stk_src[cur_sp + 1] = -1;
                                    stk_has_cint[cur_sp + 1] = 0;
                                } else {
                                    stk[cur_sp] = TJIT_DFG_BOT;
                                    stk_sh[cur_sp] = 0u;
                                    stk_src[cur_sp] = -1;
                                    stk_has_cint[cur_sp] = 0;
                                }
                                int32_t af_sp = cur_sp + (is_f2 ? 2 : 1);
                                uint8_t out_s4[4] = {TJIT_DFG_BOT, TJIT_DFG_BOT, TJIT_DFG_BOT,
                                                     TJIT_DFG_BOT};
                                uint8_t out_sh4[4] = {0, 0, 0, 0};
                                for (int k = 0; k < 4 && k < af_sp; k++) {
                                    out_s4[k] = stk[k];
                                    out_sh4[k] = stk_sh[k];
                                }
                                if (g_pos + 5u < bc_len)
                                    chg |= tc_dfg_merge_edge_v2(
                                        g_pos + 5u, n_loc, n_arg, cur_kt, cur_sh, cur_th_obj,
                                        cur_ub, cur_lb, cur_xm, out_s4, out_sh4, af_sp, cur_tdz,
                                        reached, dfg_kt, dfg_sh, dfg_th_obj, dfg_ub, dfg_lb, dfg_xm,
                                        dfg_stk, dfg_stk_sh, dfg_tdz);
                                p = g_pos + 5u;
                                continue;
                            }
                        }
                    }
                }
            }
#endif
            /* G5-1b Super-Fusion lookahead: `get_slot X + (inc|dec|post_inc|post_dec) + (set_slot|put_slot) X` */
            {
                int g_b1 = 0;
                uint32_t g_l1 = 0, g_s1 = 0;
                if (cur_sp >= 0 && cur_sp < 60 && tc_decode_get_slot(bc, p, &g_b1, &g_l1, &g_s1) &&
                    p + g_s1 + 1u < bc_len && !tc_is_boundary(tc->boundaries, p + g_s1) &&
                    !tc_is_boundary(tc->boundaries, p + g_s1 + 1u)) {
                    int nop1 = bc[p + g_s1];
                    if (nop1 == OP_inc || nop1 == OP_dec || nop1 == OP_post_inc ||
                        nop1 == OP_post_dec) {
                        int is_post = (nop1 == OP_post_inc || nop1 == OP_post_dec);
                        int is_inc = (nop1 == OP_inc || nop1 == OP_post_inc);
                        int sb2 = 0;
                        uint32_t sl2 = 0, ss2 = 0;
                        int m_st = is_post
                                       ? tc_decode_put_slot(bc, p + g_s1 + 1u, &sb2, &sl2, &ss2)
                                       : tc_decode_set_slot(bc, p + g_s1 + 1u, &sb2, &sl2, &ss2);
                        int is_a1 = (g_b1 == X_R15);
                        uint32_t sid1 = is_a1 ? (TJIT_DFG_LOC_MAX + g_l1) : g_l1;
                        if (m_st && sb2 == g_b1 && sl2 == g_l1 &&
                            (is_a1 ? (g_l1 < TJIT_DFG_ARG_MAX) : (g_l1 < TJIT_DFG_LOC_MAX)) &&
                            (slot_ok & (UINT64_C(1) << sid1)) && cur_kt[sid1] == TJIT_KTAG_INT) {
                            int bounded_ok = is_inc ? ((cur_ub & (UINT64_C(1) << sid1)) != 0)
                                                    : ((cur_lb & (UINT64_C(1) << sid1)) != 0);
                            if (bounded_ok || spec_here) {
                                uint32_t after_g5 = p + g_s1 + 1u + ss2;
                                if (spec_int_out)
                                    spec_int_out[p] = bounded_ok ? 2u : 1u;
                                cur_kt[sid1] = TJIT_KTAG_INT;
                                cur_sh[sid1] = 0u;
                                cur_ub &= ~(UINT64_C(1) << sid1);
                                cur_lb &= ~(UINT64_C(1) << sid1);
                                if (!is_a1 && g_l1 < 64u &&
                                    (tdz_track_mask & (UINT64_C(1) << g_l1)))
                                    cur_tdz |= (UINT64_C(1) << g_l1);
                                if (plan->slot_xmm[sid1] >= 4)
                                    cur_xm |= (uint16_t)(1u << (plan->slot_xmm[sid1] - 4));
                                for (int k = 0; k < cur_sp; k++)
                                    if (stk_src[k] == (int8_t)sid1)
                                        stk_src[k] = -1;
                                pred_sid = -1;
                                stk[cur_sp] = TJIT_KTAG_INT;
                                stk_sh[cur_sp] = 0u;
                                stk_src[cur_sp] = is_post ? -1 : (int8_t)sid1;
                                stk_has_cint[cur_sp] = 0;
                                uint8_t out_s4[4] = {TJIT_DFG_BOT, TJIT_DFG_BOT, TJIT_DFG_BOT,
                                                     TJIT_DFG_BOT};
                                uint8_t out_sh4[4] = {0, 0, 0, 0};
                                for (int k = 0; k <= cur_sp && k < 4; k++) {
                                    out_s4[k] = stk[k];
                                    out_sh4[k] = stk_sh[k];
                                }
                                if (after_g5 < bc_len)
                                    chg |= tc_dfg_merge_edge_v2(
                                        after_g5, n_loc, n_arg, cur_kt, cur_sh, cur_th_obj, cur_ub,
                                        cur_lb, cur_xm, out_s4, out_sh4, cur_sp + 1, cur_tdz,
                                        reached, dfg_kt, dfg_sh, dfg_th_obj, dfg_ub, dfg_lb, dfg_xm,
                                        dfg_stk, dfg_stk_sh, dfg_tdz);
                                p = after_g5;
                                continue;
                            }
                        }
                    }
                }
            }

            int32_t nxt_sp = cur_sp - npop + npush;
            int handled = 1;
            int keep_pred = 0;
            int rb = 0;
            uint32_t ridx = 0, rsz = 0;

            if (tc_decode_get_slot(bc, p, &rb, &ridx, &rsz)) {
                int is_a = (rb == X_R15);
                uint32_t sid = is_a ? (TJIT_DFG_LOC_MAX + ridx) : ridx;
                if ((is_a ? (ridx < TJIT_DFG_ARG_MAX) : (ridx < TJIT_DFG_LOC_MAX)) &&
                    (slot_ok & (UINT64_C(1) << sid))) {
                    stk[cur_sp] = cur_kt[sid];
                    stk_sh[cur_sp] = cur_sh[sid];
                    stk_src[cur_sp] = (int8_t)sid;
                } else {
                    stk[cur_sp] = TJIT_DFG_BOT;
                    stk_sh[cur_sp] = 0u;
                    stk_src[cur_sp] = -1;
                }
                stk_has_cint[cur_sp] = 0;
            } else if (tc_decode_put_slot(bc, p, &rb, &ridx, &rsz) ||
                       tc_decode_set_slot(bc, p, &rb, &ridx, &rsz)) {
                int is_set = tc_decode_set_slot(bc, p, &rb, &ridx, &rsz);
                int is_a = (rb == X_R15);
                uint8_t v = stk[cur_sp - 1];
                uint8_t vsh = stk_sh[cur_sp - 1];
                uint32_t sid = is_a ? (TJIT_DFG_LOC_MAX + ridx) : ridx;
                for (int k = 0; k < cur_sp - (is_set ? 0 : 1); k++)
                    if (stk_src[k] == (int8_t)sid)
                        stk_src[k] = -1;
                if ((is_a ? (ridx < TJIT_DFG_ARG_MAX) : (ridx < TJIT_DFG_LOC_MAX)) &&
                    (slot_ok & (UINT64_C(1) << sid))) {
                    cur_kt[sid] = v;
                    cur_sh[sid] = vsh;
                    cur_ub &= ~(UINT64_C(1) << sid);
                    cur_lb &= ~(UINT64_C(1) << sid);
                    if (plan->slot_xmm[sid] >= 4) {
                        uint16_t xb = (uint16_t)(1u << (plan->slot_xmm[sid] - 4));
                        if (!is_set && cur_sp == 1 && v == TJIT_KTAG_INT && stk_has_cint[0])
                            cur_xm |= xb;
                        else if (v != TJIT_KTAG_INT && v != TJIT_KTAG_F64)
                            cur_xm &= (uint16_t)~xb;
                        else
                            cur_xm &= (uint16_t)~xb;
                    }
                    if (is_set)
                        stk_src[cur_sp - 1] = (int8_t)sid;
                }
                if (!is_a && ridx < 64u && (tdz_track_mask & (UINT64_C(1) << ridx))) {
                    if (v != TJIT_DFG_BOT && v != TJIT_KTAG_NONREF)
                        cur_tdz |= (UINT64_C(1) << ridx);
                    else
                        cur_tdz &= ~(UINT64_C(1) << ridx);
                }
            } else {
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
                case OP_push_i32: {
                    int32_t iv = 0;
                    uint32_t dsz = 0;
                    (void)tc_decode_push_int(bc, p, &iv, &dsz);
                    stk[cur_sp] = TJIT_KTAG_INT;
                    stk_sh[cur_sp] = 0u;
                    stk_src[cur_sp] = -1;
                    stk_cval[cur_sp] = iv;
                    stk_has_cint[cur_sp] = 1u;
                    break;
                }
                case OP_push_true:
                case OP_push_false:
                    stk[cur_sp] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp] = 0u;
                    stk_src[cur_sp] = -1;
                    stk_has_cint[cur_sp] = 0u;
                    break;
                case OP_undefined:
                case OP_null:
                case OP_push_bigint_i32:
                    stk[cur_sp] = TJIT_KTAG_NONREF;
                    stk_sh[cur_sp] = 0u;
                    stk_src[cur_sp] = -1;
                    stk_has_cint[cur_sp] = 0u;
                    break;
                case OP_push_this:
                    stk[cur_sp] =
                        (!b->is_strict_mode || cur_th_obj) ? TJIT_KTAG_OBJECT : TJIT_DFG_BOT;
                    stk_sh[cur_sp] = cur_sh[TJIT_SC_MAX];
                    stk_src[cur_sp] = (int8_t)TJIT_SC_MAX;
                    stk_has_cint[cur_sp] = 0u;
                    break;
                case OP_push_const8:
                case OP_push_const: {
                    uint32_t cidx = (op == OP_push_const8) ? bc[p + 1] : get_u32(bc + p + 1);
                    uint8_t cvk = TJIT_DFG_BOT;
                    stk_has_cint[cur_sp] = 0u;
                    if (b->cpool && cidx < (uint32_t)b->cpool_count) {
                        int ctg = JS_VALUE_GET_TAG(b->cpool[cidx]);
                        if (ctg == JS_TAG_INT) {
                            cvk = TJIT_KTAG_INT;
                            stk_cval[cur_sp] = JS_VALUE_GET_INT(b->cpool[cidx]);
                            stk_has_cint[cur_sp] = 1u;
                        } else if (ctg == JS_TAG_FLOAT64)
                            cvk = TJIT_KTAG_F64;
                        else if (ctg == JS_TAG_BOOL)
                            cvk = TJIT_KTAG_BOOL;
                        else if (ctg == JS_TAG_NULL || ctg == JS_TAG_UNDEFINED ||
                                 ctg == JS_TAG_SHORT_BIG_INT)
                            cvk = TJIT_KTAG_NONREF;
                    }
                    stk[cur_sp] = cvk;
                    stk_sh[cur_sp] = 0u;
                    stk_src[cur_sp] = -1;
                    break;
                }
                case OP_push_atom_value:
                case OP_push_empty_string:
                case OP_object:
                case OP_regexp:
                case OP_fclosure:
                case OP_fclosure8:
                    stk[cur_sp] = (op == OP_object || op == OP_regexp || op == OP_fclosure ||
                                   op == OP_fclosure8)
                                      ? TJIT_KTAG_OBJECT
                                      : TJIT_DFG_BOT;
                    stk_sh[cur_sp] = 0u;
                    stk_src[cur_sp] = -1;
                    stk_has_cint[cur_sp] = 0u;
                    if (op == OP_fclosure || op == OP_fclosure8 || op == OP_regexp)
                        cur_xm = 0u;
                    break;
                case OP_set_loc_uninitialized: {
                    uint32_t idx = get_u16(bc + p + 1);
                    if (idx < TJIT_DFG_LOC_MAX && (slot_ok & (UINT64_C(1) << idx))) {
                        cur_kt[idx] = TJIT_KTAG_NONREF;
                        cur_sh[idx] = 0u;
                        cur_ub &= ~(UINT64_C(1) << idx);
                        cur_lb &= ~(UINT64_C(1) << idx);
                        if (plan->slot_xmm[idx] >= 4)
                            cur_xm &= (uint16_t)~(1u << (plan->slot_xmm[idx] - 4));
                        for (int k = 0; k < cur_sp; k++)
                            if (stk_src[k] == (int8_t)idx)
                                stk_src[k] = -1;
                    }
                    if (idx < 64u)
                        cur_tdz &= ~(UINT64_C(1) << idx);
                    break;
                }
                case OP_get_loc_check: {
                    uint32_t idx = get_u16(bc + p + 1);
                    if (idx < 64u && (tdz_track_mask & (UINT64_C(1) << idx)))
                        cur_tdz |= (UINT64_C(1) << idx);
                    if (idx < TJIT_DFG_LOC_MAX && (slot_ok & (UINT64_C(1) << idx))) {
                        stk[cur_sp] = cur_kt[idx];
                        stk_sh[cur_sp] = cur_sh[idx];
                        stk_src[cur_sp] = (int8_t)idx;
                    } else {
                        stk[cur_sp] = TJIT_DFG_BOT;
                        stk_sh[cur_sp] = 0u;
                        stk_src[cur_sp] = -1;
                    }
                    stk_has_cint[cur_sp] = 0u;
                    break;
                }
                case OP_put_loc_check:
                case OP_put_loc_check_init: {
                    uint32_t idx = get_u16(bc + p + 1);
                    uint8_t v = stk[cur_sp - 1];
                    if (idx < TJIT_DFG_LOC_MAX && (slot_ok & (UINT64_C(1) << idx))) {
                        cur_kt[idx] = v;
                        cur_sh[idx] = stk_sh[cur_sp - 1];
                        cur_ub &= ~(UINT64_C(1) << idx);
                        cur_lb &= ~(UINT64_C(1) << idx);
                        if (plan->slot_xmm[idx] >= 4)
                            cur_xm &= (uint16_t)~(1u << (plan->slot_xmm[idx] - 4));
                        for (int k = 0; k < cur_sp - 1; k++)
                            if (stk_src[k] == (int8_t)idx)
                                stk_src[k] = -1;
                    }
                    if (idx < 64u && (tdz_track_mask & (UINT64_C(1) << idx))) {
                        if (v != TJIT_DFG_BOT && v != TJIT_KTAG_NONREF)
                            cur_tdz |= (UINT64_C(1) << idx);
                        else
                            cur_tdz &= ~(UINT64_C(1) << idx);
                    }
                    break;
                }
                case OP_get_loc0_loc1:
                    stk[cur_sp] = (slot_ok & 1u) ? cur_kt[0] : TJIT_DFG_BOT;
                    stk_sh[cur_sp] = (slot_ok & 1u) ? cur_sh[0] : 0u;
                    stk_src[cur_sp] = (slot_ok & 1u) ? 0 : -1;
                    stk_has_cint[cur_sp] = 0u;
                    stk[cur_sp + 1] = (slot_ok & 2u) ? cur_kt[1] : TJIT_DFG_BOT;
                    stk_sh[cur_sp + 1] = (slot_ok & 2u) ? cur_sh[1] : 0u;
                    stk_src[cur_sp + 1] = (slot_ok & 2u) ? 1 : -1;
                    stk_has_cint[cur_sp + 1] = 0u;
                    break;
                case OP_inc_loc:
                case OP_dec_loc: {
                    uint32_t idx = bc[p + 1];
                    for (int k = 0; k < cur_sp; k++)
                        if (stk_src[k] == (int8_t)idx)
                            stk_src[k] = -1;
                    if (idx < TJIT_DFG_LOC_MAX && (slot_ok & (UINT64_C(1) << idx))) {
                        cur_sh[idx] = 0u;
                        if (cur_kt[idx] == TJIT_KTAG_INT) {
                            int bnd_ok = (op == OP_inc_loc)
                                             ? ((cur_ub & (UINT64_C(1) << idx)) != 0)
                                             : ((cur_lb & (UINT64_C(1) << idx)) != 0);
                            if (bnd_ok || spec_here) {
                                cur_kt[idx] = TJIT_KTAG_INT;
                                if (spec_int_out)
                                    spec_int_out[p] = bnd_ok ? 2u : 1u;
                                if (plan->slot_xmm[idx] >= 4)
                                    cur_xm |= (uint16_t)(1u << (plan->slot_xmm[idx] - 4));
                            } else {
                                cur_kt[idx] = TJIT_KTAG_NUM;
                                if (plan->slot_xmm[idx] >= 4)
                                    cur_xm &= (uint16_t)~(1u << (plan->slot_xmm[idx] - 4));
                            }
                        } else {
                            if (!tc_dfg_is_nonref(cur_kt[idx]))
                                memset(cur_sh, 0, sizeof(cur_sh));
                            cur_kt[idx] =
                                tc_dfg_is_num_or_bool(cur_kt[idx]) ? TJIT_KTAG_NUM : TJIT_DFG_BOT;
                            if (plan->slot_xmm[idx] >= 4)
                                cur_xm &= (uint16_t)~(1u << (plan->slot_xmm[idx] - 4));
                        }
                        cur_ub &= ~(UINT64_C(1) << idx);
                        cur_lb &= ~(UINT64_C(1) << idx);
                    } else {
                        memset(cur_sh, 0, sizeof(cur_sh));
                    }
                    break;
                }
                case OP_add_loc: {
                    uint32_t idx = bc[p + 1];
                    uint8_t rhs = stk[cur_sp - 1];
                    for (int k = 0; k < cur_sp - 1; k++)
                        if (stk_src[k] == (int8_t)idx)
                            stk_src[k] = -1;
                    if (idx < TJIT_DFG_LOC_MAX && (slot_ok & (UINT64_C(1) << idx))) {
                        cur_sh[idx] = 0u;
                        if (spec_here && cur_kt[idx] == TJIT_KTAG_INT && rhs == TJIT_KTAG_INT) {
                            cur_kt[idx] = TJIT_KTAG_INT;
                            if (spec_int_out)
                                spec_int_out[p] = 1u;
                            if (plan->slot_xmm[idx] >= 4)
                                cur_xm |= (uint16_t)(1u << (plan->slot_xmm[idx] - 4));
                        } else {
                            if (!tc_dfg_is_nonref(cur_kt[idx]) || !tc_dfg_is_nonref(rhs))
                                memset(cur_sh, 0, sizeof(cur_sh));
                            cur_kt[idx] =
                                (tc_dfg_is_num_or_bool(cur_kt[idx]) && tc_dfg_is_num_or_bool(rhs))
                                    ? TJIT_KTAG_NUM
                                    : TJIT_DFG_BOT;
                            if (plan->slot_xmm[idx] >= 4)
                                cur_xm &= (uint16_t)~(1u << (plan->slot_xmm[idx] - 4));
                        }
                        cur_ub &= ~(UINT64_C(1) << idx);
                        cur_lb &= ~(UINT64_C(1) << idx);
                    } else {
                        memset(cur_sh, 0, sizeof(cur_sh));
                    }
                    break;
                }
                case OP_dup:
                    stk[cur_sp] = stk[cur_sp - 1];
                    stk_sh[cur_sp] = stk_sh[cur_sp - 1];
                    stk_src[cur_sp] = stk_src[cur_sp - 1];
                    stk_cval[cur_sp] = stk_cval[cur_sp - 1];
                    stk_has_cint[cur_sp] = stk_has_cint[cur_sp - 1];
                    break;
                case OP_drop:
                case OP_goto8:
                case OP_goto16:
                case OP_goto:
                    break;
                case OP_nop:
#ifdef QJS_DEBUGGER
                    for (int k = 0; k < TJIT_SC_MAX; k++)
                        cur_kt[k] = TJIT_DFG_BOT;
                    memset(cur_sh, 0, sizeof(cur_sh));
                    cur_th_obj = 0u;
                    cur_ub = 0u;
                    cur_lb = 0u;
                    cur_xm = 0u;
                    pred_sid = -1;
                    for (int k = 0; k < cur_sp; k++) {
                        stk_sh[k] = 0u;
                        stk_src[k] = -1;
                        stk_has_cint[k] = 0u;
                    }
#endif
                    break;
                case OP_if_false8:
                case OP_if_false:
                case OP_if_true8:
                case OP_if_true: {
                    /* Branch-sensitive path type & bound refinement! */
                    int is_if_false = (op == OP_if_false8 || op == OP_if_false);
                    uint8_t cond_kt = stk[cur_sp - 1];
                    if (cond_kt != TJIT_KTAG_INT && cond_kt != TJIT_KTAG_BOOL)
                        cur_xm =
                            0u; /* slow to_bool branch stub does not reload unpinned XMM on branch_lbl */
                    uint8_t tk_kt[TJIT_SC_MAX], fk_kt[TJIT_SC_MAX];
                    uint8_t tk_sh[TJIT_DFG_SH_STRIDE], fk_sh[TJIT_DFG_SH_STRIDE];
                    uint64_t tk_ub = cur_ub, fk_ub = cur_ub;
                    uint64_t tk_lb = cur_lb, fk_lb = cur_lb;
                    uint8_t tk_th = cur_th_obj, fk_th = cur_th_obj;
                    memcpy(tk_kt, cur_kt, (size_t)TJIT_SC_MAX);
                    memcpy(fk_kt, cur_kt, (size_t)TJIT_SC_MAX);
                    memcpy(tk_sh, cur_sh, (size_t)TJIT_DFG_SH_STRIDE);
                    memcpy(fk_sh, cur_sh, (size_t)TJIT_DFG_SH_STRIDE);

                    /* Direct truthiness check on `this` or slot (`if (x)` / `if (!x)`): if falsy, cannot be normal non-HTMLDDA JS_TAG_OBJECT with KnownShape */
                    int8_t direct_s =
                        (pred_sid >= 0 && pred_sp == cur_sp - 1) ? -1 : stk_src[cur_sp - 1];
                    if (direct_s >= 0 && direct_s < (int)TJIT_DFG_SH_STRIDE &&
                        tk_sh[direct_s] != 0u) {
                        /* KnownShape is hashed JS_IC_OWN normal object (truthy!) */
                    }
                    if (pred_sid >= 0 && pred_sp == cur_sp - 1) {
                        int ps = pred_sid;
                        if (ps < TJIT_SC_MAX && (slot_ok & (UINT64_C(1) << ps))) {
                            if (pred_t_kt &&
                                (tk_kt[ps] == TJIT_DFG_BOT ||
                                 (tk_kt[ps] == TJIT_KTAG_NONREF && pred_t_kt != TJIT_KTAG_NONREF)))
                                tk_kt[ps] = pred_t_kt;
                            if (pred_f_kt &&
                                (fk_kt[ps] == TJIT_DFG_BOT ||
                                 (fk_kt[ps] == TJIT_KTAG_NONREF && pred_f_kt != TJIT_KTAG_NONREF)))
                                fk_kt[ps] = pred_f_kt;
                            if (pred_t_ub && tk_kt[ps] == TJIT_KTAG_INT)
                                tk_ub |= (UINT64_C(1) << ps);
                            if (pred_f_ub && fk_kt[ps] == TJIT_KTAG_INT)
                                fk_ub |= (UINT64_C(1) << ps);
                            if (pred_t_lb && tk_kt[ps] == TJIT_KTAG_INT)
                                tk_lb |= (UINT64_C(1) << ps);
                            if (pred_f_lb && fk_kt[ps] == TJIT_KTAG_INT)
                                fk_lb |= (UINT64_C(1) << ps);
                        }
                        if (ps < (int)TJIT_DFG_SH_STRIDE) {
                            if (pred_t_sh && tk_sh[ps] == 0u) {
                                tk_sh[ps] = pred_t_sh;
                                if (ps == TJIT_SC_MAX)
                                    tk_th = 1u;
                            }
                            if (pred_f_sh && fk_sh[ps] == 0u) {
                                fk_sh[ps] = pred_f_sh;
                                if (ps == TJIT_SC_MAX)
                                    fk_th = 1u;
                            }
                        }
                    }
                    pred_sid = -1;

                    uint8_t out_stk4[4] = {TJIT_DFG_BOT, TJIT_DFG_BOT, TJIT_DFG_BOT, TJIT_DFG_BOT};
                    uint8_t out_sh4[4] = {0, 0, 0, 0};
                    for (int k = 0; k < 4 && k < nxt_sp; k++) {
                        out_stk4[k] = stk[k];
                        out_sh4[k] = stk_sh[k];
                    }
                    int32_t bt = tc_branch_target(bc, p, op);
                    if (bt >= 0 && (uint32_t)bt < bc_len) {
                        chg |= tc_dfg_merge_edge_v2(
                            (uint32_t)bt, n_loc, n_arg, is_if_false ? fk_kt : tk_kt,
                            is_if_false ? fk_sh : tk_sh, is_if_false ? fk_th : tk_th,
                            is_if_false ? fk_ub : tk_ub, is_if_false ? fk_lb : tk_lb, cur_xm,
                            out_stk4, out_sh4, nxt_sp, cur_tdz, reached, dfg_kt, dfg_sh, dfg_th_obj,
                            dfg_ub, dfg_lb, dfg_xm, dfg_stk, dfg_stk_sh, dfg_tdz);
                    }
                    if (p + (uint32_t)sz < bc_len) {
                        chg |= tc_dfg_merge_edge_v2(
                            p + (uint32_t)sz, n_loc, n_arg, is_if_false ? tk_kt : fk_kt,
                            is_if_false ? tk_sh : fk_sh, is_if_false ? tk_th : fk_th,
                            is_if_false ? tk_ub : fk_ub, is_if_false ? tk_lb : fk_lb, cur_xm,
                            out_stk4, out_sh4, nxt_sp, cur_tdz, reached, dfg_kt, dfg_sh, dfg_th_obj,
                            dfg_ub, dfg_lb, dfg_xm, dfg_stk, dfg_stk_sh, dfg_tdz);
                    }
                    p += (uint32_t)sz;
                    continue;
                }
                case OP_nip:
                    stk[cur_sp - 2] = stk[cur_sp - 1];
                    stk_sh[cur_sp - 2] = stk_sh[cur_sp - 1];
                    stk_src[cur_sp - 2] = stk_src[cur_sp - 1];
                    stk_cval[cur_sp - 2] = stk_cval[cur_sp - 1];
                    stk_has_cint[cur_sp - 2] = stk_has_cint[cur_sp - 1];
                    break;
                case OP_swap: {
                    uint8_t t = stk[cur_sp - 1];
                    stk[cur_sp - 1] = stk[cur_sp - 2];
                    stk[cur_sp - 2] = t;
                    uint8_t ts = stk_sh[cur_sp - 1];
                    stk_sh[cur_sp - 1] = stk_sh[cur_sp - 2];
                    stk_sh[cur_sp - 2] = ts;
                    int8_t tr = stk_src[cur_sp - 1];
                    stk_src[cur_sp - 1] = stk_src[cur_sp - 2];
                    stk_src[cur_sp - 2] = tr;
                    int32_t tv = stk_cval[cur_sp - 1];
                    stk_cval[cur_sp - 1] = stk_cval[cur_sp - 2];
                    stk_cval[cur_sp - 2] = tv;
                    uint8_t tc2 = stk_has_cint[cur_sp - 1];
                    stk_has_cint[cur_sp - 1] = stk_has_cint[cur_sp - 2];
                    stk_has_cint[cur_sp - 2] = tc2;
                    break;
                }
                case OP_lnot:
                    if (pred_sid >= 0 && pred_sp == cur_sp - 1) {
                        uint8_t t;
                        t = pred_t_kt;
                        pred_t_kt = pred_f_kt;
                        pred_f_kt = t;
                        t = pred_t_sh;
                        pred_t_sh = pred_f_sh;
                        pred_f_sh = t;
                        t = pred_t_ub;
                        pred_t_ub = pred_f_ub;
                        pred_f_ub = t;
                        t = pred_t_lb;
                        pred_t_lb = pred_f_lb;
                        pred_f_lb = t;
                        keep_pred = 1;
                    } else if (stk_src[cur_sp - 1] >= 0 && stk_src[cur_sp - 1] < TJIT_SC_MAX) {
                        /* `!x` without prior predicate */
                    }
                    stk[cur_sp - 1] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp - 1] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    break;
                case OP_is_undefined:
                case OP_is_null:
                    if (stk_src[cur_sp - 1] >= 0 && stk_src[cur_sp - 1] < TJIT_SC_MAX) {
                        pred_sid = stk_src[cur_sp - 1];
                        pred_sp = cur_sp - 1;
                        pred_t_kt = TJIT_KTAG_NONREF;
                        pred_f_kt = 0;
                        pred_t_sh = 0;
                        pred_f_sh = 0;
                        pred_t_ub = 0;
                        pred_f_ub = 0;
                        pred_t_lb = 0;
                        pred_f_lb = 0;
                        keep_pred = 1;
                    }
                    stk[cur_sp - 1] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp - 1] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    break;
                case OP_is_undefined_or_null:
                case OP_typeof_is_undefined:
                    stk[cur_sp - 1] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp - 1] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    break;
                case OP_typeof_is_function:
                    if (stk_src[cur_sp - 1] >= 0 && stk_src[cur_sp - 1] < TJIT_SC_MAX) {
                        pred_sid = stk_src[cur_sp - 1];
                        pred_sp = cur_sp - 1;
                        pred_t_kt = TJIT_KTAG_OBJECT;
                        pred_f_kt = 0;
                        pred_t_sh = 0;
                        pred_f_sh = 0;
                        pred_t_ub = 0;
                        pred_f_ub = 0;
                        pred_t_lb = 0;
                        pred_f_lb = 0;
                        keep_pred = 1;
                    }
                    stk[cur_sp - 1] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp - 1] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    cur_xm = 0u;
                    break;
                case OP_strict_eq:
                case OP_strict_neq: {
                    int is_neq = (op == OP_strict_neq);
                    uint8_t lkt = stk[cur_sp - 2], rkt = stk[cur_sp - 1];
                    uint8_t lsh = stk_sh[cur_sp - 2], rsh = stk_sh[cur_sp - 1];
                    int8_t ls = stk_src[cur_sp - 2], rs = stk_src[cur_sp - 1];
                    if ((lkt != TJIT_KTAG_INT && lkt != TJIT_KTAG_F64) ||
                        (rkt != TJIT_KTAG_INT && rkt != TJIT_KTAG_F64))
                        cur_xm = 0u;
                    int8_t ts = -1;
                    uint8_t ok_kt = 0, ok_sh = 0;
                    if (ls >= 0 && ls < (int)TJIT_DFG_SH_STRIDE &&
                        (tc_dfg_is_nonref(rkt) || rsh != 0u || rkt == TJIT_KTAG_OBJECT)) {
                        ts = ls;
                        if (rkt == TJIT_KTAG_BOOL)
                            ok_kt = TJIT_KTAG_BOOL;
                        else if (tc_dfg_is_nonref(rkt))
                            ok_kt = TJIT_KTAG_NONREF;
                        else if (rkt == TJIT_KTAG_OBJECT)
                            ok_kt = TJIT_KTAG_OBJECT;
                        ok_sh = rsh;
                    } else if (rs >= 0 && rs < (int)TJIT_DFG_SH_STRIDE &&
                               (tc_dfg_is_nonref(lkt) || lsh != 0u || lkt == TJIT_KTAG_OBJECT)) {
                        ts = rs;
                        if (lkt == TJIT_KTAG_BOOL)
                            ok_kt = TJIT_KTAG_BOOL;
                        else if (tc_dfg_is_nonref(lkt))
                            ok_kt = TJIT_KTAG_NONREF;
                        else if (lkt == TJIT_KTAG_OBJECT)
                            ok_kt = TJIT_KTAG_OBJECT;
                        ok_sh = lsh;
                    }
                    if (ts >= 0 && (ok_kt || ok_sh)) {
                        pred_sid = ts;
                        pred_sp = cur_sp - 2;
                        pred_t_kt = is_neq ? 0 : ok_kt;
                        pred_f_kt = is_neq ? ok_kt : 0;
                        pred_t_sh = is_neq ? 0 : ok_sh;
                        pred_f_sh = is_neq ? ok_sh : 0;
                        pred_t_ub = 0;
                        pred_f_ub = 0;
                        pred_t_lb = 0;
                        pred_f_lb = 0;
                        keep_pred = 1;
                    }
                    stk[cur_sp - 2] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp - 2] = 0u;
                    stk_src[cur_sp - 2] = -1;
                    stk_has_cint[cur_sp - 2] = 0u;
                    break;
                }
                case OP_lt:
                case OP_lte:
                case OP_gt:
                case OP_gte: {
                    uint8_t lkt = stk[cur_sp - 2], rkt = stk[cur_sp - 1];
                    int8_t ls = stk_src[cur_sp - 2], rs = stk_src[cur_sp - 1];
                    if (!tc_dfg_is_nonref(lkt) || !tc_dfg_is_nonref(rkt))
                        memset(cur_sh, 0, sizeof(cur_sh));
                    if ((lkt != TJIT_KTAG_INT && lkt != TJIT_KTAG_F64) ||
                        (rkt != TJIT_KTAG_INT && rkt != TJIT_KTAG_F64))
                        cur_xm = 0u;
                    if (ls >= 0 && ls < TJIT_SC_MAX && lkt == TJIT_KTAG_INT &&
                        rkt == TJIT_KTAG_INT) {
                        pred_sid = ls;
                        pred_sp = cur_sp - 2;
                        pred_t_kt = 0;
                        pred_f_kt = 0;
                        pred_t_sh = 0;
                        pred_f_sh = 0;
                        pred_t_ub = (op == OP_lt || (op == OP_lte && stk_has_cint[cur_sp - 1] &&
                                                     stk_cval[cur_sp - 1] < INT32_MAX))
                                        ? 1u
                                        : 0u;
                        pred_f_ub = (op == OP_gte) ? 1u : 0u;
                        pred_t_lb = (op == OP_gt || (op == OP_gte && stk_has_cint[cur_sp - 1] &&
                                                     stk_cval[cur_sp - 1] > INT32_MIN))
                                        ? 1u
                                        : 0u;
                        pred_f_lb = (op == OP_lte) ? 1u : 0u;
                        if (pred_t_ub || pred_f_ub || pred_t_lb || pred_f_lb)
                            keep_pred = 1;
                    } else if (rs >= 0 && rs < TJIT_SC_MAX && rkt == TJIT_KTAG_INT &&
                               lkt == TJIT_KTAG_INT) {
                        pred_sid = rs;
                        pred_sp = cur_sp - 2;
                        pred_t_kt = 0;
                        pred_f_kt = 0;
                        pred_t_sh = 0;
                        pred_f_sh = 0;
                        pred_t_ub = (op == OP_gt || (op == OP_gte && stk_has_cint[cur_sp - 2] &&
                                                     stk_cval[cur_sp - 2] < INT32_MAX))
                                        ? 1u
                                        : 0u;
                        pred_f_ub = (op == OP_lte) ? 1u : 0u;
                        pred_t_lb = (op == OP_lt || (op == OP_lte && stk_has_cint[cur_sp - 2] &&
                                                     stk_cval[cur_sp - 2] > INT32_MIN))
                                        ? 1u
                                        : 0u;
                        pred_f_lb = (op == OP_gte) ? 1u : 0u;
                        if (pred_t_ub || pred_f_ub || pred_t_lb || pred_f_lb)
                            keep_pred = 1;
                    }
                    stk[cur_sp - 2] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp - 2] = 0u;
                    stk_src[cur_sp - 2] = -1;
                    stk_has_cint[cur_sp - 2] = 0u;
                    break;
                }
                case OP_eq:
                case OP_neq:
                    if (!tc_dfg_is_nonref(stk[cur_sp - 2]) || !tc_dfg_is_nonref(stk[cur_sp - 1]))
                        memset(cur_sh, 0, sizeof(cur_sh));
                    cur_xm = 0u;
                    stk[cur_sp - 2] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp - 2] = 0u;
                    stk_src[cur_sp - 2] = -1;
                    stk_has_cint[cur_sp - 2] = 0u;
                    break;
                case OP_in:
                case OP_instanceof:
                    memset(cur_sh, 0, sizeof(cur_sh));
                    cur_xm = 0u;
                    stk[cur_sp - 2] = TJIT_KTAG_BOOL;
                    stk_sh[cur_sp - 2] = 0u;
                    stk_src[cur_sp - 2] = -1;
                    stk_has_cint[cur_sp - 2] = 0u;
                    break;
                case OP_not:
                    if (!tc_dfg_is_nonref(stk[cur_sp - 1]))
                        memset(cur_sh, 0, sizeof(cur_sh));
                    stk[cur_sp - 1] =
                        tc_dfg_is_num_or_bool(stk[cur_sp - 1]) ? TJIT_KTAG_INT : TJIT_DFG_BOT;
                    stk_sh[cur_sp - 1] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    break;
                case OP_shl:
                case OP_sar:
                case OP_and:
                case OP_xor:
                case OP_or:
                    if (!tc_dfg_is_nonref(stk[cur_sp - 2]) || !tc_dfg_is_nonref(stk[cur_sp - 1]))
                        memset(cur_sh, 0, sizeof(cur_sh));
                    stk[cur_sp - 2] = (tc_dfg_is_num_or_bool(stk[cur_sp - 2]) ||
                                       tc_dfg_is_num_or_bool(stk[cur_sp - 1]))
                                          ? TJIT_KTAG_INT
                                          : TJIT_DFG_BOT;
                    stk_sh[cur_sp - 2] = 0u;
                    stk_src[cur_sp - 2] = -1;
                    stk_has_cint[cur_sp - 2] = 0u;
                    break;
                case OP_add:
                case OP_sub:
                    if (spec_here && stk[cur_sp - 2] == TJIT_KTAG_INT &&
                        stk[cur_sp - 1] == TJIT_KTAG_INT) {
                        stk[cur_sp - 2] = TJIT_KTAG_INT;
                        if (spec_int_out)
                            spec_int_out[p] = 1u;
                    } else {
                        if (!tc_dfg_is_nonref(stk[cur_sp - 2]) ||
                            !tc_dfg_is_nonref(stk[cur_sp - 1]))
                            memset(cur_sh, 0, sizeof(cur_sh));
                        uint8_t lkt = stk[cur_sp - 2], rkt = stk[cur_sp - 1];
                        int both_num = ((lkt == TJIT_KTAG_INT || lkt == TJIT_KTAG_F64) &&
                                        (rkt == TJIT_KTAG_INT || rkt == TJIT_KTAG_F64));
                        if (tc_dfg_is_num_or_bool(lkt) && tc_dfg_is_num_or_bool(rkt)) {
                            stk[cur_sp - 2] = (op == OP_sub && both_num &&
                                               (lkt == TJIT_KTAG_F64 || rkt == TJIT_KTAG_F64))
                                                  ? TJIT_KTAG_F64
                                                  : TJIT_KTAG_NUM;
                        } else if (op == OP_sub &&
                                   (tc_dfg_is_num_or_bool(lkt) || tc_dfg_is_num_or_bool(rkt))) {
                            stk[cur_sp - 2] = TJIT_KTAG_NUM;
                        } else {
                            stk[cur_sp - 2] = TJIT_DFG_BOT;
                        }
                    }
                    stk_sh[cur_sp - 2] = 0u;
                    stk_src[cur_sp - 2] = -1;
                    stk_has_cint[cur_sp - 2] = 0u;
                    break;
                case OP_shr:
                case OP_mul:
                case OP_div:
                case OP_mod:
                case OP_pow: {
                    uint8_t lkt = stk[cur_sp - 2], rkt = stk[cur_sp - 1];
                    int both_num = ((lkt == TJIT_KTAG_INT || lkt == TJIT_KTAG_F64) &&
                                    (rkt == TJIT_KTAG_INT || rkt == TJIT_KTAG_F64));
                    if (op == OP_mul && spec_here && lkt == TJIT_KTAG_INT && rkt == TJIT_KTAG_INT &&
                        ((stk_has_cint[cur_sp - 2] && stk_cval[cur_sp - 2] >= 1 &&
                          stk_cval[cur_sp - 2] <= 4096) ||
                         (stk_has_cint[cur_sp - 1] && stk_cval[cur_sp - 1] >= 1 &&
                          stk_cval[cur_sp - 1] <= 4096))) {
                        stk[cur_sp - 2] = TJIT_KTAG_INT;
                        if (spec_int_out)
                            spec_int_out[p] = 1u;
                    } else {
                        if (!tc_dfg_is_nonref(lkt) || !tc_dfg_is_nonref(rkt))
                            memset(cur_sh, 0, sizeof(cur_sh));
                        if (op == OP_pow)
                            cur_xm = 0u;
                        if (tc_dfg_is_num_or_bool(lkt) && tc_dfg_is_num_or_bool(rkt)) {
                            stk[cur_sp - 2] =
                                (both_num &&
                                 (op == OP_div ||
                                  (op == OP_mul && (lkt == TJIT_KTAG_F64 || rkt == TJIT_KTAG_F64))))
                                    ? TJIT_KTAG_F64
                                    : TJIT_KTAG_NUM;
                        } else if (tc_dfg_is_num_or_bool(lkt) || tc_dfg_is_num_or_bool(rkt)) {
                            stk[cur_sp - 2] = TJIT_KTAG_NUM;
                        } else {
                            stk[cur_sp - 2] = TJIT_DFG_BOT;
                        }
                    }
                    stk_sh[cur_sp - 2] = 0u;
                    stk_src[cur_sp - 2] = -1;
                    stk_has_cint[cur_sp - 2] = 0u;
                    break;
                }
                case OP_plus:
                    if (!tc_dfg_is_nonref(stk[cur_sp - 1]))
                        memset(cur_sh, 0, sizeof(cur_sh));
                    stk[cur_sp - 1] = TJIT_KTAG_NUM;
                    stk_sh[cur_sp - 1] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    break;
                case OP_neg:
                case OP_inc:
                case OP_dec:
                    if (!tc_dfg_is_nonref(stk[cur_sp - 1]))
                        memset(cur_sh, 0, sizeof(cur_sh));
                    stk[cur_sp - 1] =
                        tc_dfg_is_num_or_bool(stk[cur_sp - 1]) ? TJIT_KTAG_NUM : TJIT_DFG_BOT;
                    stk_sh[cur_sp - 1] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    break;
                case OP_post_inc:
                case OP_post_dec: {
                    if (!tc_dfg_is_nonref(stk[cur_sp - 1]))
                        memset(cur_sh, 0, sizeof(cur_sh));
                    uint8_t ok_nb = tc_dfg_is_num_or_bool(stk[cur_sp - 1]);
                    stk[cur_sp - 1] = ok_nb ? TJIT_KTAG_NUM : TJIT_DFG_BOT;
                    stk[cur_sp] = ok_nb ? TJIT_KTAG_NUM : TJIT_DFG_BOT;
                    stk_sh[cur_sp - 1] = 0u;
                    stk_sh[cur_sp] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_src[cur_sp] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    stk_has_cint[cur_sp] = 0u;
                    break;
                }
                case OP_get_length: {
                    /* Note: OP_get_length on an unknown Proxy can invoke a handler; clear cur_sh unless KnownShape */
                    uint8_t recv_sh = stk_sh[cur_sp - 1];
                    if (recv_sh == 0u)
                        memset(cur_sh, 0, sizeof(cur_sh));
                    int gl_arith_cmp = 0;
                    if (spec_here && recv_sh == 0u && p + 1u < bc_len &&
                        !tc_is_boundary(tc->boundaries, p + 1u)) {
                        int nop_gl = bc[p + 1u];
                        if (nop_gl == OP_lt || nop_gl == OP_lte || nop_gl == OP_gt ||
                            nop_gl == OP_gte || nop_gl == OP_add || nop_gl == OP_sub ||
                            nop_gl == OP_add_loc || nop_gl == OP_shl || nop_gl == OP_sar ||
                            nop_gl == OP_shr || nop_gl == OP_and || nop_gl == OP_or ||
                            nop_gl == OP_xor)
                            gl_arith_cmp = 1;
                    }
                    if (gl_arith_cmp) {
                        stk[cur_sp - 1] = TJIT_KTAG_INT;
                        if (spec_int_out)
                            spec_int_out[p] = 1u;
                    } else {
                        stk[cur_sp - 1] = TJIT_DFG_BOT;
                    }
                    stk_sh[cur_sp - 1] = 0u;
                    stk_src[cur_sp - 1] = -1;
                    stk_has_cint[cur_sp - 1] = 0u;
                    break;
                }
                case OP_get_field:
                case OP_get_field2: {
                    int is_f2 = (op == OP_get_field2);
                    int preserved = 0;
#ifdef QJS_PROPERTY_IC
                    if (ic_slab && ctx->rt->property_ic_mode == 1 &&
                        b->property_ic != JS_IC_DISABLED) {
                        uint8_t rsh = stk_sh[cur_sp - 1];
                        JSPropertyICSite *gs =
                            ((p >> 2) < ic_slab->map_count) ? ic_slab->map[p >> 2] : NULL;
                        if (rsh != 0u && tjit_ic_is_site_ptr(gs) && !gs->megamorphic &&
                            gs->count == 1 && gs->primary.kind == JS_IC_OWN &&
                            gs->primary.shape == plan->shapes[rsh].shape &&
                            gs->primary.slot <= 4096u) {
                            preserved = 1;
                            if (is_f2) {
                                stk[cur_sp - 1] = TJIT_KTAG_OBJECT;
                                stk[cur_sp] = TJIT_DFG_BOT;
                                stk_sh[cur_sp] = 0u;
                                stk_src[cur_sp] = -1;
                                stk_has_cint[cur_sp] = 0u;
                            } else {
                                stk[cur_sp - 1] = TJIT_DFG_BOT;
                                stk_sh[cur_sp - 1] = 0u;
                                stk_src[cur_sp - 1] = -1;
                                stk_has_cint[cur_sp - 1] = 0u;
                            }
                        }
                        if (tc_pic_site_has_getter(gs) || (gs && gs->megamorphic))
                            cur_xm = 0u;
                    } else {
                        cur_xm = 0u;
                    }
#else
                    cur_xm = 0u;
#endif
                    if (!preserved) {
                        memset(cur_sh, 0, sizeof(cur_sh));
                        for (int k = 0; k < npush; k++) {
                            stk[cur_sp - npop + k] = TJIT_DFG_BOT;
                            stk_sh[cur_sp - npop + k] = 0u;
                            stk_src[cur_sp - npop + k] = -1;
                            stk_has_cint[cur_sp - npop + k] = 0u;
                        }
                    }
                    break;
                }
                case OP_put_field: {
                    int preserved_pf = 0;
#ifdef QJS_PROPERTY_IC
                    if (ic_slab && ctx->rt->property_ic_mode == 1 &&
                        b->property_ic != JS_IC_DISABLED) {
                        uint8_t rsh = stk_sh[cur_sp - 2];
                        JSPropertyICSite *ps =
                            ((p >> 2) < ic_slab->map_count) ? ic_slab->map[p >> 2] : NULL;
                        if (rsh != 0u && tjit_ic_is_site_ptr(ps) && !ps->megamorphic &&
                            ps->count == 1 && ps->primary.kind == JS_IC_REPLACE &&
                            ps->primary.shape == plan->shapes[rsh].shape &&
                            ps->primary.slot <= 4096u) {
                            preserved_pf = 1;
                        }
                    }
#endif
                    if (!preserved_pf)
                        memset(cur_sh, 0, sizeof(cur_sh));
                    break;
                }
                case OP_get_var_ref0:
                case OP_get_var_ref1:
                case OP_get_var_ref2:
                case OP_get_var_ref3:
                case OP_get_var_ref:
                case OP_get_var_ref_check:
                    stk[cur_sp] = TJIT_DFG_BOT;
                    stk_sh[cur_sp] = 0u;
                    stk_src[cur_sp] = -1;
                    stk_has_cint[cur_sp] = 0u;
                    break;
                case OP_put_var_ref0:
                case OP_put_var_ref1:
                case OP_put_var_ref2:
                case OP_put_var_ref3:
                case OP_put_var_ref:
                case OP_put_var_ref_check:
                case OP_put_var_ref_check_init:
                case OP_set_var_ref0:
                case OP_set_var_ref1:
                case OP_set_var_ref2:
                case OP_set_var_ref3:
                case OP_set_var_ref:
                    break;
                default:
                    handled = 0;
                    break;
                }
            }
            if (!keep_pred)
                pred_sid = -1;
            if (!handled) {
                if (dfg_sh) {
                    if (n_loc > 0)
                        memset(cur_sh, 0, n_loc);
                    if (n_arg > 0)
                        memset(cur_sh + TJIT_DFG_LOC_MAX, 0, n_arg);
                    cur_sh[TJIT_SC_MAX] = 0u;
                }
                if (op == OP_init_ctor)
                    cur_th_obj = 0u;
                switch (op) {
                case OP_get_array_el:
                case OP_get_array_el2:
                case OP_put_array_el:
                case OP_define_field:
                case OP_check_object:
                case OP_to_object:
                case OP_to_propkey:
                case OP_to_propkey2:
                case OP_dup1:
                case OP_dup2:
                case OP_dup3:
                case OP_insert2:
                case OP_insert3:
                case OP_insert4:
                case OP_perm3:
                case OP_perm4:
                case OP_perm5:
                case OP_rot3l:
                case OP_rot3r:
                case OP_rot4l:
                case OP_rot5l:
                case OP_nip1:
                case OP_swap2:
                    break;
                default:
                    cur_xm = 0u;
                    break;
                }
                for (int k = 0; k < npush; k++) {
                    stk[cur_sp - npop + k] = TJIT_DFG_BOT;
                    stk_sh[cur_sp - npop + k] = 0u;
                    stk_src[cur_sp - npop + k] = -1;
                    stk_has_cint[cur_sp - npop + k] = 0u;
                }
            }

            uint8_t out_stk4[4] = {TJIT_DFG_BOT, TJIT_DFG_BOT, TJIT_DFG_BOT, TJIT_DFG_BOT};
            uint8_t out_sh4[4] = {0, 0, 0, 0};
            for (int k = 0; k < 4 && k < nxt_sp; k++) {
                out_stk4[k] = stk[k];
                out_sh4[k] = stk_sh[k];
            }

            int32_t bt = tc_branch_target(bc, p, op);
            if (bt >= 0 && (uint32_t)bt < bc_len)
                chg |= tc_dfg_merge_edge_v2((uint32_t)bt, n_loc, n_arg, cur_kt, cur_sh, cur_th_obj,
                                            cur_ub, cur_lb, cur_xm, out_stk4, out_sh4, nxt_sp,
                                            cur_tdz, reached, dfg_kt, dfg_sh, dfg_th_obj, dfg_ub,
                                            dfg_lb, dfg_xm, dfg_stk, dfg_stk_sh, dfg_tdz);
            if (op != OP_goto8 && op != OP_goto16 && op != OP_goto && p + (uint32_t)sz < bc_len)
                chg |= tc_dfg_merge_edge_v2(p + (uint32_t)sz, n_loc, n_arg, cur_kt, cur_sh,
                                            cur_th_obj, cur_ub, cur_lb, cur_xm, out_stk4, out_sh4,
                                            nxt_sp, cur_tdz, reached, dfg_kt, dfg_sh, dfg_th_obj,
                                            dfg_ub, dfg_lb, dfg_xm, dfg_stk, dfg_stk_sh, dfg_tdz);

            p += (uint32_t)sz;
        }
        if (!chg) {
            converged = 1;
            break;
        }
    }
    free(dfg_stk);
    free(dfg_stk_sh);
    free(dfg_ub);
    free(dfg_lb);
    return converged;
}

static int tc_dfg_lite_analyze_v2(JSContext *ctx, TJitRuntime *jrt, TJitCompiler *tc,
                                  const JSFunctionBytecode *b, const uint8_t *bc, uint32_t bc_len,
                                  const int16_t *sp_h, const uint8_t *op_npop,
                                  const uint8_t *op_npush, int tier, int force_no_spec,
#ifdef QJS_PROPERTY_IC
                                  JSPropertyIC *ic_slab,
#endif
                                  TJitDfgPlan *out)
{
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < TJIT_SC_MAX; i++) {
        out->slot_xmm[i] = -1;
        tc->dfg_slot_xmm[i] = -1;
    }
    tc->dfg_res_xmm_mask = 0u;
#ifdef QJS_DEBUGGER
    if (qjs_debug_script_registry(ctx->rt) != NULL)
        return 0;
#endif
    if (!tc->can_borrow_base || bc_len == 0 || bc_len > (tc->is_coro_fn ? 512u : 4608u) ||
        b->stack_size > 128)
        return 0;
    uint64_t slot_ok = 0;
    for (uint32_t i = 0; i < TJIT_DFG_LOC_MAX && i < (uint32_t)b->var_count; i++) {
        if (tc_can_borrow_slot(tc, 0, i))
            slot_ok |= (UINT64_C(1) << i);
    }
    for (uint32_t i = 0; i < TJIT_DFG_ARG_MAX && i < (uint32_t)b->arg_count; i++) {
        if (tc_can_borrow_slot(tc, 1, i))
            slot_ok |= (UINT64_C(1) << (TJIT_DFG_LOC_MAX + i));
    }
    uint64_t tdz_track_mask = 0;
    uint32_t ntdz = ((uint32_t)b->var_count < 64u) ? (uint32_t)b->var_count : 64u;
    for (uint32_t i = 0; i < ntdz; i++) {
        if (b->vardefs ? !b->vardefs[b->arg_count + i].is_captured : !tc->has_fclosure_op)
            tdz_track_mask |= (UINT64_C(1) << i);
    }
    if (slot_ok == 0 && tdz_track_mask == 0)
        return 0;

    uint16_t s_freq[TJIT_SC_MAX] = {0};
    uint32_t gf_on_this = 0;
    uint16_t gf_on_slot[TJIT_SC_MAX] = {0};
    uint32_t nga_lo[16], nga_hi[16];
    uint32_t n_nga = 0;
    int has_call_or_ctor = 0;
    uint32_t arr_el_ops = 0;
    uint32_t num_alu_ops = 0;
    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len)
            return 0;
        if (op == OP_catch || op == OP_gosub || op == OP_ret || op == OP_eval ||
            op == OP_using_dispose || op == OP_using_dispose_async ||
            (op >= OP_with_get_var && op <= OP_with_get_ref_undef))
            return 0;
        if ((!sp_h || sp_h[p] >= 0) &&
            ((op >= OP_call_constructor && op <= OP_apply_eval) || op == OP_iterator_call ||
             (op >= OP_call0 && op <= OP_call3)))
            has_call_or_ctor = 1;
        int32_t bt_s = tc_branch_target(bc, p, op);
        if (bt_s >= 0 && (uint32_t)bt_s <= p && n_nga < 16u) {
            nga_lo[n_nga] = (uint32_t)bt_s;
            nga_hi[n_nga] = p + (uint32_t)sz;
            n_nga++;
        }
        int rb = 0;
        uint32_t ridx = 0, rsz = 0;
        if (tc_decode_get_slot(bc, p, &rb, &ridx, &rsz)) {
            uint32_t sid = (rb == X_R15) ? (TJIT_DFG_LOC_MAX + ridx) : ridx;
            if ((rb == X_R15 ? (ridx < TJIT_DFG_ARG_MAX) : (ridx < TJIT_DFG_LOC_MAX)) &&
                (slot_ok & (UINT64_C(1) << sid))) {
                s_freq[sid]++;
                if (p + rsz < bc_len && (bc[p + rsz] == OP_get_field ||
                                         (bc_len <= 96u && bc[p + rsz] == OP_get_field2)))
                    gf_on_slot[sid]++;
            }
        } else if (tc_decode_put_slot(bc, p, &rb, &ridx, &rsz) ||
                   tc_decode_set_slot(bc, p, &rb, &ridx, &rsz)) {
            uint32_t sid = (rb == X_R15) ? (TJIT_DFG_LOC_MAX + ridx) : ridx;
            if ((rb == X_R15 ? (ridx < TJIT_DFG_ARG_MAX) : (ridx < TJIT_DFG_LOC_MAX)) &&
                (slot_ok & (UINT64_C(1) << sid)))
                s_freq[sid] += 2u;
        } else if (op == OP_inc_loc || op == OP_dec_loc || op == OP_add_loc) {
            uint32_t idx = bc[p + 1];
            if (idx < TJIT_DFG_LOC_MAX && (slot_ok & (UINT64_C(1) << idx)))
                s_freq[idx] += 3u;
        } else if (op == OP_push_this && p + 1u < bc_len &&
                   (bc[p + 1u] == OP_get_field || (bc_len <= 96u && bc[p + 1u] == OP_get_field2))) {
            gf_on_this++;
        } else if (op == OP_get_array_el || op == OP_put_array_el) {
            arr_el_ops++;
        } else if (op >= OP_neg && op <= OP_xor) {
            num_alu_ops++;
        }
        p += (uint32_t)sz;
    }

    int has_loop_arith = 0;
    if (n_nga > 0u && bc_len <= 4608u) {
        for (uint32_t p = 0; p < bc_len && !has_loop_arith;) {
            int op = bc[p], sz = tc_opcode_size(op);
            {
                int in_lp = 0;
                for (uint32_t li = 0; li < n_nga; li++) {
                    if (p >= nga_lo[li] && p < nga_hi[li]) {
                        in_lp = 1;
                        break;
                    }
                }
                if (in_lp) {
                    int rb = 0;
                    uint32_t ridx = 0, rsz = 0;
                    if (op == OP_inc_loc || op == OP_dec_loc || op == OP_add_loc || op == OP_sub) {
                        has_loop_arith = 1;
                    } else if (tc_decode_get_slot(bc, p, &rb, &ridx, &rsz) &&
                               p + rsz + 1u < bc_len) {
                        int nop1 = bc[p + rsz];
                        if (nop1 == OP_inc || nop1 == OP_dec || nop1 == OP_post_inc ||
                            nop1 == OP_post_dec)
                            has_loop_arith = 1;
                    } else if (op == OP_get_length && p + 1u < bc_len) {
                        int ng = bc[p + 1u];
                        if (ng == OP_lt || ng == OP_lte || ng == OP_gt || ng == OP_gte ||
                            ng == OP_add || ng == OP_sub || ng == OP_add_loc)
                            has_loop_arith = 1;
                    }
                }
            }
            p += (uint32_t)sz;
        }
    }

    /* Deterministically assign XMM4..XMM15 to top-12 hot borrowable slots (non-coro only) */
    for (int lane = 0; !tc->is_coro_fn && lane < 12; lane++) {
        int best_s = -1;
        uint16_t best_w = 2u;
        for (int s = 0; s < TJIT_SC_MAX; s++) {
            if (out->slot_xmm[s] < 0 && s_freq[s] >= best_w) {
                best_w = s_freq[s];
                best_s = s;
            }
        }
        if (best_s < 0)
            break;
        out->slot_xmm[best_s] = (int8_t)(4 + lane);
        out->res_xmm_mask |= (uint16_t)(1u << lane);
        tc->dfg_slot_xmm[best_s] = (int8_t)(4 + lane);
    }
    tc->dfg_res_xmm_mask = out->res_xmm_mask;

    /* Check if Tier-1 has worthwhile Tier-2 DFG-Lite v2 specialization potential */
    int any_multi_gf = (gf_on_this >= 2u), any_dense_gf = (gf_on_this >= 4u);
    int has_arr_alu = (arr_el_ops >= 4u && num_alu_ops >= 4u);
    for (int s = 0; s < TJIT_SC_MAX; s++) {
        if (gf_on_slot[s] >= 2u)
            any_multi_gf = 1;
        if (gf_on_slot[s] >= 4u)
            any_dense_gf = 1;
    }
    const uint32_t spec_max_bc =
        (n_nga > 0u && (has_loop_arith || has_arr_alu ||
                        (b->aot_flags & (QBC_AOT_FLAG_TIER2_DIRECT | QBC_AOT_FLAG_OSR_TIER2))))
            ? 4608u
            : (has_call_or_ctor ? (any_dense_gf ? 576u : 384u) : 960u);
    if (!tc->is_coro_fn && tier == 1 &&
        (bc_len <= 320u || (any_dense_gf && bc_len <= 576u) ||
         (!has_call_or_ctor && bc_len <= 640u) ||
         (!has_call_or_ctor && has_arr_alu && bc_len <= 4608u) ||
         (has_loop_arith && bc_len <= 4608u)) &&
        (any_multi_gf || has_loop_arith || has_arr_alu)) {
        out->has_t2_cand = 1u;
        out->has_loop_arith = (uint8_t)(has_loop_arith || has_arr_alu);
    }

    int want_spec = (!tc->is_coro_fn && tier >= 2 && !force_no_spec && bc_len <= spec_max_bc);
    if (jrt && !jrt->dfg_scratch_busy) {
        size_t sz_tdz = ((size_t)bc_len * sizeof(uint64_t) + 7u) & ~(size_t)7u;
        size_t sz_u16 = ((size_t)bc_len * sizeof(uint16_t) + 7u) & ~(size_t)7u;
        size_t sz_u8 = ((size_t)bc_len + 7u) & ~(size_t)7u;
        size_t sz_kt = ((size_t)bc_len * (size_t)TJIT_SC_MAX + 7u) & ~(size_t)7u;
        size_t sz_sh =
            want_spec ? (((size_t)bc_len * (size_t)TJIT_DFG_SH_STRIDE + 7u) & ~(size_t)7u) : 0u;
        size_t need = sz_tdz + 3u * sz_u16 + 4u * sz_u8 + (want_spec ? 2u : 1u) * sz_kt + sz_sh;
        if (need > jrt->dfg_scratch_cap) {
            size_t ncap = (need < 131072u) ? 131072u : ((need + 65535u) & ~(size_t)65535u);
            void *nb = realloc(jrt->dfg_scratch, ncap);
            if (nb) {
                jrt->dfg_scratch = nb;
                jrt->dfg_scratch_cap = ncap;
            }
        }
        if (jrt->dfg_scratch && jrt->dfg_scratch_cap >= need) {
            uint8_t *cur = (uint8_t *)jrt->dfg_scratch;
            jrt->dfg_scratch_busy = 1u;
            out->uses_jrt_scratch = 1u;
            out->scratch_owner = jrt;
            out->tdz = (uint64_t *)cur;
            cur += sz_tdz;
            out->elide_gf_slot = (uint16_t *)cur;
            memset(cur, 0, (size_t)bc_len * sizeof(uint16_t));
            cur += sz_u16;
            out->elide_pf_slot = (uint16_t *)cur;
            memset(cur, 0, (size_t)bc_len * sizeof(uint16_t));
            cur += sz_u16;
            out->label_xmm_mask = (uint16_t *)cur;
            cur += sz_u16;
            out->reached = cur;
            cur += sz_u8;
            out->this_obj_known = cur;
            cur += sz_u8;
            out->spec_int_pc = cur;
            cur += sz_u8;
            out->anchor_gf_sh = cur;
            memset(cur, 0, bc_len);
            cur += sz_u8;
            out->sound_ktag = cur;
            cur += sz_kt;
            if (want_spec) {
                out->ktag = cur;
                cur += sz_kt;
                out->dfg_sh = cur;
            } else {
                out->ktag = out->sound_ktag;
                out->dfg_sh = NULL;
            }
        }
    }
    if (!out->uses_jrt_scratch) {
        out->reached = (uint8_t *)calloc(bc_len, 1);
        out->sound_ktag = (uint8_t *)calloc((size_t)bc_len * (size_t)TJIT_SC_MAX, 1);
        out->ktag = want_spec ? (uint8_t *)calloc((size_t)bc_len * (size_t)TJIT_SC_MAX, 1)
                              : out->sound_ktag;
        out->tdz = (uint64_t *)malloc((size_t)bc_len * sizeof(uint64_t));
        out->this_obj_known = (uint8_t *)calloc(bc_len, 1);
        out->spec_int_pc = (uint8_t *)calloc(bc_len, 1);
        out->anchor_gf_sh = (uint8_t *)calloc(bc_len, 1);
        out->elide_gf_slot = (uint16_t *)calloc(bc_len, sizeof(uint16_t));
        out->elide_pf_slot = (uint16_t *)calloc(bc_len, sizeof(uint16_t));
        out->dfg_sh =
            want_spec ? (uint8_t *)calloc((size_t)bc_len * (size_t)TJIT_DFG_SH_STRIDE, 1) : NULL;
        out->label_xmm_mask = (uint16_t *)calloc(bc_len, sizeof(uint16_t));
        if (!out->reached || !out->ktag || !out->sound_ktag || !out->tdz || !out->this_obj_known ||
            !out->spec_int_pc || !out->anchor_gf_sh || !out->elide_gf_slot || !out->elide_pf_slot ||
            (want_spec && !out->dfg_sh) || !out->label_xmm_mask) {
            tc_dfg_free(out);
            return 0;
        }
    }

    if (!tc_dfg_run_fixed_point(ctx, jrt, tc, b, bc, bc_len, sp_h, op_npop, op_npush, slot_ok,
                                tdz_track_mask,
#ifdef QJS_PROPERTY_IC
                                ic_slab,
#endif
                                0, out, out->reached, out->sound_ktag, NULL, out->this_obj_known,
                                out->label_xmm_mask, out->tdz, out->spec_int_pc)) {
        tc_dfg_free(out);
        return 0;
    }

    if (want_spec) {
        out->shape_cnt = 0;
        if (tc_dfg_run_fixed_point(
                ctx, jrt, tc, b, bc, bc_len, sp_h, op_npop, op_npush, slot_ok, tdz_track_mask,
#ifdef QJS_PROPERTY_IC
                ic_slab,
#endif
                1, out, out->reached, out->ktag, out->dfg_sh, out->this_obj_known,
                out->label_xmm_mask, out->tdz, out->spec_int_pc)) {
            out->spec_enabled = 1u;
        } else {
            out->shape_cnt = 0;
            memcpy(out->ktag, out->sound_ktag, (size_t)bc_len * (size_t)TJIT_SC_MAX);
            memset(out->dfg_sh, 0, (size_t)bc_len * (size_t)TJIT_DFG_SH_STRIDE);
        }
    }

    if (force_no_spec) {
        memset(out->label_xmm_mask, 0, (size_t)bc_len * sizeof(uint16_t));
    } else {
        for (uint32_t p = 0; p < bc_len; p++) {
            if (tc->backedge_tgts[p >> 3] & (1u << (p & 7)))
                out->label_xmm_mask[p] = 0u;
        }
    }

    /* Post-pass 1 (2c): Materialize KnownShape Consumers & mark ONLY Anchors whose KnownShape is actually consumed! */
#ifdef QJS_PROPERTY_IC
    uint32_t ks_poly_sites = 0;
    if (out->spec_enabled && out->shape_cnt > 0 && bc_len <= spec_max_bc && ic_slab) {
        for (uint32_t mi = 0; mi < ic_slab->site_count; mi++) {
            const JSPropertyICSite *ms = &ic_slab->sites[mi];
            if (ms->megamorphic || ms->count >= 2u)
                ks_poly_sites++;
        }
    }
    if (out->spec_enabled && out->shape_cnt > 0 && bc_len <= spec_max_bc && ks_poly_sites == 0u &&
        ic_slab && ctx->rt->property_ic_mode == 1 && b->property_ic != JS_IC_DISABLED) {
        uint8_t sh_used[64] = {0};
        for (uint32_t p = 0; p < bc_len;) {
            int op = bc[p];
            int sz = tc_opcode_size(op);
            if (!out->reached[p]) {
                p += (uint32_t)sz;
                continue;
            }
            /* Check Pattern 0b (`OP_push_this + OP_get_field*`) & Pattern 0 (`get_slot + OP_get_field*`) */
            int p_rb = 0;
            uint32_t p_idx = 0, p_sz = 0;
            int cand_sid = -1;
            uint32_t g_pos = 0;
            if (op == OP_push_this && p + 1u < bc_len && !tc_is_boundary(tc->boundaries, p + 1u) &&
                (bc[p + 1u] == OP_get_field || bc[p + 1u] == OP_get_field2)) {
                cand_sid = TJIT_SC_MAX;
                g_pos = p + 1u;
            } else if (tc_decode_get_slot(bc, p, &p_rb, &p_idx, &p_sz) && p + p_sz < bc_len &&
                       !tc_is_boundary(tc->boundaries, p + p_sz) &&
                       (bc[p + p_sz] == OP_get_field || bc[p + p_sz] == OP_get_field2)) {
                int is_a = (p_rb == X_R15);
                if ((is_a ? (p_idx < TJIT_DFG_ARG_MAX) : (p_idx < TJIT_DFG_LOC_MAX)) &&
                    (slot_ok & (UINT64_C(1) << (is_a ? (TJIT_DFG_LOC_MAX + p_idx) : p_idx)))) {
                    cand_sid = (int)(is_a ? (TJIT_DFG_LOC_MAX + p_idx) : p_idx);
                    g_pos = p + p_sz;
                }
            }
            if (cand_sid >= 0 && cand_sid < TJIT_SC_MAX && bc[g_pos] == OP_get_field2 &&
                (tc_try_prepare_cca_stub(ctx, jrt, get_u32(bc + g_pos + 1)) ||
                 tc_try_prepare_arr_pop_push_stub(ctx, jrt, get_u32(bc + g_pos + 1), 0) ||
                 tc_try_prepare_arr_pop_push_stub(ctx, jrt, get_u32(bc + g_pos + 1), 1)))
                cand_sid = -1;
            if (cand_sid >= 0 && g_pos + 5u <= bc_len) {
                uint8_t in_s =
                    out->dfg_sh[(size_t)p * (size_t)TJIT_DFG_SH_STRIDE + (size_t)cand_sid];
                JSPropertyICSite *gs =
                    ((g_pos >> 2) < ic_slab->map_count) ? ic_slab->map[g_pos >> 2] : NULL;
                if (in_s > 0u && in_s < 64u && tjit_ic_is_site_ptr(gs) && !gs->megamorphic &&
                    gs->count == 1 && gs->primary.kind == JS_IC_OWN &&
                    gs->primary.shape == out->shapes[in_s].shape && gs->primary.slot <= 4096u) {
                    /* Also skip if 2-hop watchpoint method inline would consume this OP_get_field2 */
                    out->elide_gf_slot[g_pos] = (uint16_t)(gs->primary.slot + 1u);
                    sh_used[in_s] = 1u;
                }
                p = g_pos + 5u;
                continue;
            }
            p += (uint32_t)sz;
        }
        /* Mark every Anchor site that establishes a `sh_used[sh_id]` shape */
        for (uint32_t p = 0; p < bc_len;) {
            int op = bc[p];
            int sz = tc_opcode_size(op);
            if (!out->reached[p]) {
                p += (uint32_t)sz;
                continue;
            }
            int p_rb = 0;
            uint32_t p_idx = 0, p_sz = 0;
            int cand_sid = -1;
            uint32_t g_pos = 0;
            if (op == OP_push_this && p + 1u < bc_len && !tc_is_boundary(tc->boundaries, p + 1u) &&
                (bc[p + 1u] == OP_get_field || bc[p + 1u] == OP_get_field2)) {
                cand_sid = TJIT_SC_MAX;
                g_pos = p + 1u;
            } else if (tc_decode_get_slot(bc, p, &p_rb, &p_idx, &p_sz) && p + p_sz < bc_len &&
                       !tc_is_boundary(tc->boundaries, p + p_sz) &&
                       (bc[p + p_sz] == OP_get_field || bc[p + p_sz] == OP_get_field2)) {
                int is_a = (p_rb == X_R15);
                if ((is_a ? (p_idx < TJIT_DFG_ARG_MAX) : (p_idx < TJIT_DFG_LOC_MAX)) &&
                    (slot_ok & (UINT64_C(1) << (is_a ? (TJIT_DFG_LOC_MAX + p_idx) : p_idx)))) {
                    cand_sid = (int)(is_a ? (TJIT_DFG_LOC_MAX + p_idx) : p_idx);
                    g_pos = p + p_sz;
                }
            }
            if (cand_sid >= 0 && cand_sid < TJIT_SC_MAX && bc[g_pos] == OP_get_field2 &&
                (tc_try_prepare_cca_stub(ctx, jrt, get_u32(bc + g_pos + 1)) ||
                 tc_try_prepare_arr_pop_push_stub(ctx, jrt, get_u32(bc + g_pos + 1), 0) ||
                 tc_try_prepare_arr_pop_push_stub(ctx, jrt, get_u32(bc + g_pos + 1), 1)))
                cand_sid = -1;
            if (cand_sid >= 0 && g_pos + 5u <= bc_len) {
                uint8_t in_s =
                    out->dfg_sh[(size_t)p * (size_t)TJIT_DFG_SH_STRIDE + (size_t)cand_sid];
                JSPropertyICSite *gs =
                    ((g_pos >> 2) < ic_slab->map_count) ? ic_slab->map[g_pos >> 2] : NULL;
                if ((in_s == 0u || in_s == TJIT_DFG_SH_TOP) && tjit_ic_is_site_ptr(gs) &&
                    !gs->megamorphic && gs->count == 1 && gs->primary.kind == JS_IC_OWN &&
                    gs->primary.shape && gs->primary.slot <= 4096u) {
                    for (uint8_t id = 1; id <= out->shape_cnt; id++) {
                        if (sh_used[id] && out->shapes[id].shape == gs->primary.shape) {
                            out->anchor_gf_sh[g_pos] = id;
                            break;
                        }
                    }
                }
                p = g_pos + 5u;
                continue;
            }
            p += (uint32_t)sz;
        }
        /* Clear unused dfg_sh & non-strict this_obj_known where Anchor was not materialized as a guard */
        int any_used_sh = 0;
        for (uint8_t id = 1; id <= out->shape_cnt; id++)
            if (sh_used[id])
                any_used_sh = 1;
        int any_this_anchor = 0;
        for (uint32_t q = 1; q < bc_len; q++) {
            if (out->anchor_gf_sh[q] > 0 && bc[q - 1] == OP_push_this)
                any_this_anchor = 1;
        }
        if (!any_this_anchor)
            memset(out->this_obj_known, 0, bc_len);
        if (!any_used_sh) {
            memset(out->dfg_sh, 0, (size_t)bc_len * (size_t)TJIT_DFG_SH_STRIDE);
        } else {
            for (size_t k = 0; k < (size_t)bc_len * (size_t)TJIT_DFG_SH_STRIDE; k++) {
                uint8_t sid_v = out->dfg_sh[k];
                if (sid_v >= 64u || !sh_used[sid_v])
                    out->dfg_sh[k] = 0u;
            }
        }
    } else {
        if (out->dfg_sh)
            memset(out->dfg_sh, 0, (size_t)bc_len * (size_t)TJIT_DFG_SH_STRIDE);
        memset(out->this_obj_known, 0, bc_len);
    }
    if (out->spec_enabled) {
        /* Recompute sound `ktag == OBJECT` whenever a slot lacks a materialized KnownShape Consumer! */
        for (uint32_t p = 0; p < bc_len; p++) {
            for (uint32_t s = 0; s < (uint32_t)TJIT_SC_MAX; s++) {
                if (out->ktag[(size_t)p * (size_t)TJIT_SC_MAX + s] == TJIT_KTAG_OBJECT &&
                    out->sound_ktag[(size_t)p * (size_t)TJIT_SC_MAX + s] != TJIT_KTAG_OBJECT &&
                    out->dfg_sh[(size_t)p * (size_t)TJIT_DFG_SH_STRIDE + s] == 0u) {
                    out->ktag[(size_t)p * (size_t)TJIT_SC_MAX + s] =
                        out->sound_ktag[(size_t)p * (size_t)TJIT_SC_MAX + s];
                }
            }
        }
    }
#endif

    /* Post-pass 2 (2d): Plan non-Gear-A natural loop XMM8..XMM11 pinning (`se->pinned = 2`)! */
    if (!force_no_spec && out->res_xmm_mask != 0u) {
        uint32_t cand_h[16], cand_e[16];
        uint32_t ncand = 0;
        for (uint32_t h = 0; h < bc_len && ncand < 16u; h++) {
            if (!(tc->backedge_tgts[h >> 3] & (1u << (h & 7))))
                continue;
            uint32_t end_pc = 0;
            for (uint32_t p = h; p < bc_len;) {
                int op = bc[p], sz = tc_opcode_size(op);
                if (tc_branch_target(bc, p, op) == (int32_t)h)
                    end_pc = p + (uint32_t)sz;
                p += (uint32_t)sz;
            }
            if (end_pc <= h || !out->reached[h] || sp_h[h] != 0)
                continue;
            cand_h[ncand] = h;
            cand_e[ncand] = end_pc;
            ncand++;
        }
        /* Pick innermost non-overlapping qualifying loops (up to 8) */
        for (uint32_t i = 0; i < ncand && out->loop_cnt < 8u; i++) {
            uint32_t h = cand_h[i], e = cand_e[i];
            int contains_inner = 0;
            for (uint32_t j = 0; j < ncand; j++) {
                if (j != i && cand_h[j] >= h && cand_e[j] <= e) {
                    contains_inner = 1;
                    break;
                }
            }
            if (contains_inner)
                continue;
            int overlaps = 0;
            for (uint8_t k = 0; k < out->loop_cnt; k++) {
                if (!(e <= out->loops[k].hdr_pc || h >= out->loops[k].end_pc))
                    overlaps = 1;
            }
            if (overlaps)
                continue;
            /* Verify no external jump enters middle (h, e) */
            int ok_loop = 1;
            for (uint32_t p = 0; p < bc_len && ok_loop;) {
                int op = bc[p], sz = tc_opcode_size(op);
                if (p < h || p >= e) {
                    int32_t bt = tc_branch_target(bc, p, op);
                    if (bt > (int32_t)h && bt < (int32_t)e) {
                        ok_loop = 0;
                        break;
                    }
                }
                p += (uint32_t)sz;
            }
            /* Verify all ops inside [h, e) preserve pinned XMM8..XMM11 (or reload via tc_sc_emit_reload_live_xmm) */
            uint64_t td_check_slots = 0;
            for (uint32_t p = h; p < e && ok_loop;) {
                int op = bc[p], sz = tc_opcode_size(op);
                switch (op) {
#ifndef QJS_DEBUGGER
                case OP_nop:
#endif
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
                case OP_push_bigint_i32:
                case OP_undefined:
                case OP_null:
                case OP_push_false:
                case OP_push_true:
                case OP_push_const8:
                case OP_push_const:
                case OP_push_this:
                case OP_push_atom_value:
                case OP_push_empty_string:
                case OP_drop:
                case OP_dup:
                case OP_swap:
                case OP_nip:
                case OP_nip1:
                case OP_dup1:
                case OP_dup2:
                case OP_dup3:
                case OP_insert2:
                case OP_insert3:
                case OP_insert4:
                case OP_perm3:
                case OP_perm4:
                case OP_perm5:
                case OP_rot3l:
                case OP_rot3r:
                case OP_rot4l:
                case OP_rot5l:
                case OP_swap2:
                case OP_get_loc0_loc1:
                case OP_get_loc0:
                case OP_get_loc1:
                case OP_get_loc2:
                case OP_get_loc3:
                case OP_get_loc8:
                case OP_get_loc:
                case OP_get_loc_check:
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
                case OP_set_loc:
                case OP_get_arg0:
                case OP_get_arg1:
                case OP_get_arg2:
                case OP_get_arg3:
                case OP_get_arg:
                case OP_put_arg0:
                case OP_put_arg1:
                case OP_put_arg2:
                case OP_put_arg3:
                case OP_put_arg:
                case OP_set_arg0:
                case OP_set_arg1:
                case OP_set_arg2:
                case OP_set_arg3:
                case OP_set_arg:
                case OP_inc_loc:
                case OP_dec_loc:
                case OP_add_loc:
                case OP_get_var_ref0:
                case OP_get_var_ref1:
                case OP_get_var_ref2:
                case OP_get_var_ref3:
                case OP_get_var_ref:
                case OP_get_var_ref_check:
                case OP_put_var_ref0:
                case OP_put_var_ref1:
                case OP_put_var_ref2:
                case OP_put_var_ref3:
                case OP_put_var_ref:
                case OP_put_var_ref_check:
                case OP_put_var_ref_check_init:
                case OP_set_var_ref0:
                case OP_set_var_ref1:
                case OP_set_var_ref2:
                case OP_set_var_ref3:
                case OP_set_var_ref:
                case OP_add:
                case OP_sub:
                case OP_mul:
                case OP_div:
                case OP_mod:
                case OP_shl:
                case OP_sar:
                case OP_shr:
                case OP_and:
                case OP_xor:
                case OP_or:
                case OP_not:
                case OP_neg:
                case OP_inc:
                case OP_dec:
                case OP_post_inc:
                case OP_post_dec:
                case OP_plus:
                case OP_lnot:
                case OP_is_undefined:
                case OP_is_null:
                case OP_is_undefined_or_null:
                case OP_typeof_is_undefined:
                case OP_typeof_is_function:
                case OP_lt:
                case OP_lte:
                case OP_gt:
                case OP_gte:
                case OP_eq:
                case OP_neq:
                case OP_strict_eq:
                case OP_strict_neq:
                case OP_goto8:
                case OP_goto16:
                case OP_goto:
                case OP_if_false8:
                case OP_if_false:
                case OP_if_true8:
                case OP_if_true:
                case OP_get_array_el:
                case OP_get_array_el2:
                case OP_put_array_el:
                case OP_get_length:
                case OP_object:
                case OP_define_field:
                case OP_check_object:
                case OP_return:
                case OP_return_undef:
                    break;
                case OP_put_loc_check:
                case OP_put_loc_check_init:
                case OP_set_loc_uninitialized: {
                    uint32_t lidx = get_u16(bc + p + 1);
                    if (lidx < TJIT_DFG_LOC_MAX)
                        td_check_slots |= (UINT64_C(1) << lidx);
                    break;
                }
                case OP_get_field:
                case OP_get_field2: {
#ifdef QJS_PROPERTY_IC
                    JSPropertyICSite *gs =
                        (ic_slab && (p >> 2) < ic_slab->map_count) ? ic_slab->map[p >> 2] : NULL;
                    if (b->property_ic == JS_IC_DISABLED || (gs && gs->megamorphic) ||
                        tc_pic_site_has_getter(gs))
                        ok_loop = 0;
#else
                    ok_loop = 0;
#endif
                    break;
                }
                case OP_put_field:
                    ok_loop = 0;
                    break;
                default:
                    ok_loop = 0;
                    break;
                }
                p += (uint32_t)sz;
            }
            if (!ok_loop)
                continue;

            TJitDfgLoopXmm lp;
            memset(&lp, 0, sizeof(lp));
            lp.hdr_pc = h;
            lp.end_pc = e;
            uint8_t n_int_pinned = 0;
            for (int s = 0; s < TJIT_SC_MAX; s++) {
                if (out->slot_xmm[s] < 4 || (td_check_slots & (UINT64_C(1) << s)))
                    continue;
                uint8_t kt_h = out->ktag[(size_t)h * (size_t)TJIT_SC_MAX + (size_t)s];
                if (kt_h != TJIT_KTAG_INT && kt_h != TJIT_KTAG_F64)
                    continue;
                if (kt_h == TJIT_KTAG_INT && n_int_pinned >= 4u)
                    continue;
                int inv_ok = 1;
                int used_in_loop = 0;
                for (uint32_t p = h; p < e;) {
                    int op = bc[p], sz = tc_opcode_size(op);
                    if (out->reached[p] &&
                        out->ktag[(size_t)p * (size_t)TJIT_SC_MAX + (size_t)s] != kt_h) {
                        inv_ok = 0;
                        break;
                    }
                    int rb = 0;
                    uint32_t ridx = 0, rsz = 0;
                    if ((tc_decode_get_slot(bc, p, &rb, &ridx, &rsz) ||
                         tc_decode_put_slot(bc, p, &rb, &ridx, &rsz) ||
                         tc_decode_set_slot(bc, p, &rb, &ridx, &rsz)) &&
                        ((rb == X_R15) ? (TJIT_DFG_LOC_MAX + ridx) : ridx) == (uint32_t)s)
                        used_in_loop = 1;
                    else if ((op == OP_inc_loc || op == OP_dec_loc || op == OP_add_loc) &&
                             s < (int)TJIT_DFG_LOC_MAX && bc[p + 1] == (uint8_t)s)
                        used_in_loop = 1;
                    p += (uint32_t)sz;
                }
                if (!inv_ok || !used_in_loop)
                    continue;
                if (kt_h == TJIT_KTAG_INT)
                    n_int_pinned++;
                uint8_t si = lp.nslots++;
                lp.slots[si].is_arg = (uint8_t)(s >= (int)TJIT_DFG_LOC_MAX ? 1 : 0);
                lp.slots[si].idx =
                    (uint32_t)(s >= (int)TJIT_DFG_LOC_MAX ? (s - (int)TJIT_DFG_LOC_MAX) : s);
                lp.slots[si].ktag = kt_h;
                lp.slots[si].xmm = (uint8_t)out->slot_xmm[s];
                lp.slots[si].spec_hdr =
                    (uint8_t)(kt_h == TJIT_KTAG_INT &&
                              out->sound_ktag[(size_t)h * (size_t)TJIT_SC_MAX + (size_t)s] !=
                                  TJIT_KTAG_INT);
                if (lp.slots[si].spec_hdr)
                    lp.has_spec_guard = 1u;
                if (lp.nslots >= 12u)
                    break;
            }
            if (lp.nslots > 0u) {
                if (tc->pc_labels[h] < 0)
                    tc->pc_labels[h] = tb_new_label(&tc->code);
                if (e < bc_len) {
                    if (tc->pc_labels[e] < 0)
                        tc->pc_labels[e] = tb_new_label(&tc->code);
                    tc->boundaries[e >> 3] |= (uint8_t)(1u << (e & 7));
                }
                lp.orig_hdr_lbl = tc->pc_labels[h];
                lp.inner_hdr_lbl = tb_new_label(&tc->code);
                out->loops[out->loop_cnt++] = lp;
            }
        }
    }

    out->valid = 1u;
    return 1;
}

/* TS2-2c: Shared Pure-ASM Out-of-Line Cold Tail Stubs (saves 3.5+ MB of I-cache bloat across TypeScript!)
 * Note on RSP alignment: On entry to every JIT-called stub, RSP % 16 == 8.
 * Whenever calling a C helper or sub-stub inside these stubs, align RSP via sub rsp, 8 ... add rsp, 8! */

/* 1. Shared Non-Int32 Compare + Branch Stub (for OP_lt .. OP_strict_neq):
 * Inputs: RDX = sp[-2].tag, R8D = sp[-1].tag, R12 = JSContext*, R13 = sp
 * Outputs:
 *   EAX =  1 -> condition (op) is TRUE  (sp popped: R13 -= 32, refs released)
 *   EAX =  0 -> condition (op) is FALSE (sp popped: R13 -= 32, refs released)
 *   EAX = -1 -> slow fallback required  (R13 & stack untouched!) */

static void tjit_emit_cmp_core_shared(TJitBuf *c, int op, int is_val_mode)
{
    int is_neq = (op == OP_neq || op == OP_strict_neq);
    int32_t ret_cond_true = tb_new_label(c);
    int32_t ret_cond_false = tb_new_label(c);
    int32_t slow_lbl = tb_new_label(c);
    int32_t eq_true_lbl = is_neq ? ret_cond_false : ret_cond_true;
    int32_t eq_false_lbl = is_neq ? ret_cond_true : ret_cond_false;

    JSString ds_atm, ds_atv, d_km, d_kn;
    memset(&ds_atm, 0, sizeof(ds_atm));
    ds_atm.atom_type = 3;
    memset(&ds_atv, 0, sizeof(ds_atv));
    ds_atv.atom_type = JS_ATOM_TYPE_STRING;
    memset(&d_km, 0, sizeof(d_km));
    d_km.kind = 3;
    memset(&d_kn, 0, sizeof(d_kn));
    d_kn.kind = JS_STRING_KIND_NORMAL;
    uint32_t at_m = 0, at_v = 0, km_m = 0, kn_v = 0;
    memcpy(&at_m, (const uint8_t *)&ds_atm + 4, 4);
    memcpy(&at_v, (const uint8_t *)&ds_atv + 4, 4);
    memcpy(&km_m, (const uint8_t *)&d_km + 4, 4);
    memcpy(&kn_v, (const uint8_t *)&d_kn + 4, 4);

    x_arch_entry(c);
    if (op == OP_eq || op == OP_neq || op == OP_strict_eq || op == OP_strict_neq) {
        int is_strict = (op == OP_strict_eq || op == OP_strict_neq);
        int32_t try_num_cmp = tb_new_label(c);
        int32_t same_tag_lbl = tb_new_label(c);
        x_cmp32_rr(c, X_RDX, X_R8);
        x_jcc(c, X_CC_E, same_tag_lbl);
        if (is_strict) {
            /* AG3: O(1) zero-RC fast exit when neither different-tag operand is refcounted or float64 */
            int32_t has_ref_diff = tb_new_label(c);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, try_num_cmp);
            x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, try_num_cmp);
            x_mov32_rr(c, X_R9, X_RDX);
            x_or32_rr(c, X_R9, X_R8);
            x_jcc(c, X_CC_S, has_ref_diff);
            x_sub64_ri(c, X_R13, 32);
            x_jmp(c, eq_false_lbl);

            tb_bind(c, has_ref_diff);
            x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
            x_jcc(c, X_CC_E, slow_lbl);
            x_cmp32_ri(c, X_R8, JS_TAG_STRING_ROPE);
            x_jcc(c, X_CC_E, slow_lbl);
            int32_t chk_b = tb_new_label(c), do_pop_neq = tb_new_label(c);
            int32_t dec_b = tb_new_label(c), done_dec = tb_new_label(c);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NS, chk_b);
            x_mov_rm(c, X_RAX, X_R13, -32);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            tb_bind(c, chk_b);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_NS, do_pop_neq);
            x_mov_rm(c, X_RCX, X_R13, -16);
            x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            tb_bind(c, do_pop_neq);
            x_test32_rr(c, X_RDX, X_RDX);
            x_jcc(c, X_CC_NS, dec_b);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            tb_bind(c, dec_b);
            x_test32_rr(c, X_R8, X_R8);
            x_jcc(c, X_CC_NS, done_dec);
            x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            tb_bind(c, done_dec);
            x_sub64_ri(c, X_R13, 32);
            x_jmp(c, eq_false_lbl);
        } else {
            int32_t b_is_nu = tb_new_label(c), a_is_nu = tb_new_label(c);
            size_t hdda_off = 0;
            uint8_t hdda_mask = 0;
            {
                hdda_off = tjit_bf_layout()->obj_htmldda_off;
                hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
            }
            x_cmp32_ri(c, X_R8, JS_TAG_NULL);
            x_jcc(c, X_CC_E, b_is_nu);
            x_cmp32_ri(c, X_R8, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_E, b_is_nu);
            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
            x_jcc(c, X_CC_E, a_is_nu);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_NE, try_num_cmp);

            tb_bind(c, a_is_nu);
            {
                int32_t pop_f = tb_new_label(c);
                x_test32_rr(c, X_R8, X_R8);
                x_jcc(c, X_CC_NS, pop_f);
                x_mov_rm(c, X_RCX, X_R13, -16);
                if (hdda_mask) {
                    int32_t nb_o = tb_new_label(c);
                    x_cmp32_ri(c, X_R8, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, nb_o);
                    x_test8_mi(c, X_RCX, (int32_t)hdda_off, hdda_mask);
                    x_jcc(c, X_CC_NE, slow_lbl);
                    tb_bind(c, nb_o);
                }
                x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, slow_lbl);
                x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                tb_bind(c, pop_f);
                x_sub64_ri(c, X_R13, 32);
                x_jmp(c, eq_false_lbl);
            }

            tb_bind(c, b_is_nu);
            {
                int32_t a_also_nu = tb_new_label(c), pop_f2 = tb_new_label(c);
                x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
                x_jcc(c, X_CC_E, a_also_nu);
                x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
                x_jcc(c, X_CC_E, a_also_nu);
                x_test32_rr(c, X_RDX, X_RDX);
                x_jcc(c, X_CC_NS, pop_f2);
                x_mov_rm(c, X_RAX, X_R13, -32);
                if (hdda_mask) {
                    int32_t na_o = tb_new_label(c);
                    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                    x_jcc(c, X_CC_NE, na_o);
                    x_test8_mi(c, X_RAX, (int32_t)hdda_off, hdda_mask);
                    x_jcc(c, X_CC_NE, slow_lbl);
                    tb_bind(c, na_o);
                }
                x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                x_jcc(c, X_CC_LE, slow_lbl);
                x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                tb_bind(c, pop_f2);
                x_sub64_ri(c, X_R13, 32);
                x_jmp(c, eq_false_lbl);
                tb_bind(c, a_also_nu);
                x_sub64_ri(c, X_R13, 32);
                x_jmp(c, eq_true_lbl);
            }
        }
        tb_bind(c, same_tag_lbl);
        {
            /* AG3: Hot-first same-tag dispatch: STRING -> OBJECT -> UNDEFINED/NULL -> FLOAT64 -> BOOL -> SYMBOL */
            int32_t chk_ptr = tb_new_label(c), ptr_eq_chk = tb_new_label(c),
                    ptr_diff = tb_new_label(c);
            int32_t always_eq = tb_new_label(c), chk_str = tb_new_label(c),
                    do_stk_eq = tb_new_label(c);
            x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
            x_jcc(c, X_CC_E, do_stk_eq);
            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_E, ptr_eq_chk);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_E, always_eq);
            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
            x_jcc(c, X_CC_E, always_eq);
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, try_num_cmp);
            x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
            x_jcc(c, X_CC_NE, chk_ptr);
            tb_bind(c, ptr_eq_chk);
            x_mov_rm(c, X_RAX, X_R13, -32);
            x_mov_rm(c, X_RCX, X_R13, -16);
            x_cmp64_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_NE, ptr_diff);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 2);
            x_sub64_ri(c, X_R13, 32);
            x_jmp(c, eq_true_lbl);
            tb_bind(c, ptr_diff);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 32);
            x_jmp(c, eq_false_lbl);

            tb_bind(c, chk_ptr);
            x_cmp32_ri(c, X_RDX, JS_TAG_BOOL);
            x_jcc(c, X_CC_NE, chk_str);
            x_mov32_rm(c, X_RAX, X_R13, -32);
            x_mov32_rm(c, X_RCX, X_R13, -16);
            x_sub64_ri(c, X_R13, 32);
            x_cmp32_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_E, eq_true_lbl);
            x_jmp(c, eq_false_lbl);

            tb_bind(c, always_eq);
            x_sub64_ri(c, X_R13, 32);
            x_jmp(c, eq_true_lbl);

            tb_bind(c, chk_str);
            {
                int32_t chk_sb_s = tb_new_label(c);
                x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
                x_jcc(c, X_CC_NE, chk_sb_s);
                x_mov32_rm(c, X_RAX, X_R13, -32);
                x_mov32_rm(c, X_RCX, X_R13, -16);
                x_sub64_ri(c, X_R13, 32);
                x_cmp32_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_E, eq_true_lbl);
                x_jmp(c, eq_false_lbl);

                tb_bind(c, chk_sb_s);
                x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
                x_jcc(c, X_CC_NE, try_num_cmp);
                x_mov_rm(c, X_RAX, X_R13, -32);
                x_mov_rm(c, X_RCX, X_R13, -16);
                x_cmp64_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_E, ptr_eq_chk);
                x_jmp(c, slow_lbl);

                /* AC4: 100% Pure-ASM JS_TAG_STRING equality (0 C calls, preserves XMM3..XMM15!) */
                tb_bind(c, do_stk_eq);
                {

                    int32_t str_neq_pop = tb_new_label(c), str_eq_pop = tb_new_label(c);
                    int32_t str_chk_bytes = tb_new_label(c), str_lp8 = tb_new_label(c);
                    int32_t str_lp1_chk = tb_new_label(c), str_lp1 = tb_new_label(c);

                    x_mov_rm(c, X_RAX, X_R13, -32);
                    x_mov_rm(c, X_RCX, X_R13, -16);
                    x_cmp64_rr(c, X_RAX, X_RCX);
                    x_jcc(c, X_CC_E, ptr_eq_chk);
                    x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, slow_lbl);
                    x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                    x_jcc(c, X_CC_LE, slow_lbl);

                    x_mov32_rm(c, X_R9, X_RAX, 0);
                    x_mov32_rm(c, X_R10, X_RCX, 0);
                    x_mov32_rr(c, X_R11, X_R9);
                    x_xor32_rr(c, X_R11, X_R10);
                    x_and32_ri(c, X_R11, 0x7fffffff);
                    x_jcc(c, X_CC_NE, str_neq_pop);

                    x_mov32_rm(c, X_RSI, X_RAX, 4);
                    x_mov32_rm(c, X_RDI, X_RCX, 4);
                    x_mov32_rr(c, X_R11, X_RSI);
                    x_and32_ri(c, X_R11, (int32_t)at_m);
                    x_cmp32_ri(c, X_R11, (int32_t)at_v);
                    x_jcc(c, X_CC_NE, str_chk_bytes);
                    x_mov32_rr(c, X_R11, X_RDI);
                    x_and32_ri(c, X_R11, (int32_t)at_m);
                    x_cmp32_ri(c, X_R11, (int32_t)at_v);
                    x_jcc(c, X_CC_E, str_neq_pop);

                    tb_bind(c, str_chk_bytes);
                    /* Require both is_wide_char == 0 (R9 == R10 >= 0) and both JS_STRING_KIND_NORMAL */
                    x_mov32_rr(c, X_R11, X_R9);
                    x_or32_rr(c, X_R11, X_R10);
                    x_test32_rr(c, X_R11, X_R11);
                    x_jcc(c, X_CC_S, slow_lbl);
                    x_and32_ri(c, X_RSI, (int32_t)km_m);
                    x_cmp32_ri(c, X_RSI, (int32_t)kn_v);
                    x_jcc(c, X_CC_NE, slow_lbl);
                    x_and32_ri(c, X_RDI, (int32_t)km_m);
                    x_cmp32_ri(c, X_RDI, (int32_t)kn_v);
                    x_jcc(c, X_CC_NE, slow_lbl);

                    x_test32_rr(c, X_R9, X_R9);
                    x_jcc(c, X_CC_E, str_eq_pop);
                    x_lea(c, X_RSI, X_RAX, (int32_t)sizeof(JSString));
                    x_lea(c, X_RDI, X_RCX, (int32_t)sizeof(JSString));
                    tb_bind(c, str_lp8);
                    x_cmp32_ri(c, X_R9, 8);
                    x_jcc(c, X_CC_B, str_lp1_chk);
                    x_mov_rm(c, X_R10, X_RSI, 0);
                    x_cmp64_rm(c, X_R10, X_RDI, 0);
                    x_jcc(c, X_CC_NE, str_neq_pop);
                    x_add64_ri(c, X_RSI, 8);
                    x_add64_ri(c, X_RDI, 8);
                    x_sub32_ri(c, X_R9, 8);
                    x_jcc(c, X_CC_NE, str_lp8);
                    x_jmp(c, str_eq_pop);

                    tb_bind(c, str_lp1_chk);
                    x_test32_rr(c, X_R9, X_R9);
                    x_jcc(c, X_CC_E, str_eq_pop);
                    tb_bind(c, str_lp1);
                    x_movzx8_rm(c, X_R10, X_RSI, 0);
                    x_movzx8_rm(c, X_R11, X_RDI, 0);
                    x_cmp32_rr(c, X_R10, X_R11);
                    x_jcc(c, X_CC_NE, str_neq_pop);
                    x_add64_ri(c, X_RSI, 1);
                    x_add64_ri(c, X_RDI, 1);
                    x_sub32_ri(c, X_R9, 1);
                    x_jcc(c, X_CC_NE, str_lp1);

                    tb_bind(c, str_eq_pop);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                    x_sub64_ri(c, X_R13, 32);
                    x_jmp(c, eq_true_lbl);

                    tb_bind(c, str_neq_pop);
                    x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
                    x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
                    x_sub64_ri(c, X_R13, 32);
                    x_jmp(c, eq_false_lbl);
                }
            }
        }
        tb_bind(c, try_num_cmp);
    }
    if (op == OP_lt || op == OP_lte || op == OP_gt || op == OP_gte) {
        int cc = tc_cmp_to_x86_cc(op);
        int ucc = (op == OP_lt)    ? X_CC_B
                  : (op == OP_lte) ? X_CC_BE
                  : (op == OP_gt)  ? X_CC_A
                                   : X_CC_AE;
        int32_t not_str_rel = tb_new_label(c);
        int32_t not_bi_fc = tb_new_label(c), bi_lhs_fc = tb_new_label(c),
                sbi_bi_fc = tb_new_label(c);

        /* AG3: Pure-ASM 8-bit JS_STRING_KIND_NORMAL relational (<, <=, >, >=) comparison (lodash-es sortBy/orderBy) */
        x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, not_str_rel);
        x_cmp32_ri(c, X_R8, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, slow_lbl);
        {
            int32_t srel_diff_ptr = tb_new_label(c), srel_min_ok = tb_new_label(c);
            int32_t srel_lp8 = tb_new_label(c), srel_lp1_chk = tb_new_label(c),
                    srel_lp1 = tb_new_label(c);
            int32_t srel_tie = tb_new_label(c), srel_finish = tb_new_label(c);
            x_mov_rm(c, X_RAX, X_R13, -32);
            x_mov_rm(c, X_RCX, X_R13, -16);
            x_cmp64_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_NE, srel_diff_ptr);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 2);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 2);
            x_sub64_ri(c, X_R13, 32);
            x_jmp(c, (op == OP_lte || op == OP_gte) ? ret_cond_true : ret_cond_false);

            tb_bind(c, srel_diff_ptr);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_mov32_rm(c, X_R9, X_RAX, 0);
            x_mov32_rm(c, X_R10, X_RCX, 0);
            x_mov32_rr(c, X_R11, X_R9);
            x_or32_rr(c, X_R11, X_R10);
            x_test32_rr(c, X_R11, X_R11);
            x_jcc(c, X_CC_S, slow_lbl);
            x_mov32_rm(c, X_RSI, X_RAX, 4);
            x_and32_ri(c, X_RSI, (int32_t)km_m);
            x_cmp32_ri(c, X_RSI, (int32_t)kn_v);
            x_jcc(c, X_CC_NE, slow_lbl);
            x_mov32_rm(c, X_RDI, X_RCX, 4);
            x_and32_ri(c, X_RDI, (int32_t)km_m);
            x_cmp32_ri(c, X_RDI, (int32_t)kn_v);
            x_jcc(c, X_CC_NE, slow_lbl);

            x_mov32_rr(c, X_R11, X_R9);
            x_cmp32_rr(c, X_R10, X_R11);
            x_jcc(c, X_CC_AE, srel_min_ok);
            x_mov32_rr(c, X_R11, X_R10);
            tb_bind(c, srel_min_ok);
            x_lea(c, X_RSI, X_RAX, (int32_t)sizeof(JSString));
            x_lea(c, X_RDI, X_RCX, (int32_t)sizeof(JSString));

            tb_bind(c, srel_lp8);
            x_cmp32_ri(c, X_R11, 8);
            x_jcc(c, X_CC_B, srel_lp1_chk);
            x_mov_rm(c, X_R9, X_RSI, 0);
            x_cmp64_rm(c, X_R9, X_RDI, 0);
            x_jcc(c, X_CC_NE, srel_lp1);
            x_add64_ri(c, X_RSI, 8);
            x_add64_ri(c, X_RDI, 8);
            x_sub32_ri(c, X_R11, 8);
            x_jcc(c, X_CC_NE, srel_lp8);
            x_jmp(c, srel_tie);

            tb_bind(c, srel_lp1_chk);
            x_test32_rr(c, X_R11, X_R11);
            x_jcc(c, X_CC_E, srel_tie);
            tb_bind(c, srel_lp1);
            x_movzx8_rm(c, X_R9, X_RSI, 0);
            x_movzx8_rm(c, X_R10, X_RDI, 0);
            x_cmp32_rr(c, X_R9, X_R10);
            x_jcc(c, X_CC_NE, srel_finish);
            x_add64_ri(c, X_RSI, 1);
            x_add64_ri(c, X_RDI, 1);
            x_sub32_ri(c, X_R11, 1);
            x_jcc(c, X_CC_NE, srel_lp1);

            tb_bind(c, srel_tie);
            x_mov32_rm(c, X_R9, X_RAX, 0);
            x_mov32_rm(c, X_R10, X_RCX, 0);

            tb_bind(c, srel_finish);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 32);
            x_cmp32_rr(c, X_R9, X_R10);
            x_jcc(c, ucc, ret_cond_true);
            x_jmp(c, ret_cond_false);
        }

        tb_bind(c, not_str_rel);
        x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, bi_lhs_fc);
        x_cmp32_ri(c, X_R8, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, sbi_bi_fc);
        x_mov32_rm(c, X_RAX, X_R13, -32);
        x_mov32_rm(c, X_RCX, X_R13, -16);
        x_sub64_ri(c, X_R13, 32);
        x_cmp32_rr(c, X_RAX, X_RCX);
        x_jcc(c, cc, ret_cond_true);
        x_jmp(c, ret_cond_false);

        tb_bind(c, sbi_bi_fc);
        x_cmp32_ri(c, X_R8, JS_TAG_BIG_INT);
        x_jcc(c, X_CC_NE, not_bi_fc);
        {
            x_mov_rm(c, X_RCX, X_R13, -16);
            x_cmp32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_mov32_rm(c, X_RAX, X_RCX, offsetof(JSBigInt, len));
            x_shl64_ri(c, X_RAX, 2);
            x_add64_rr(c, X_RAX, X_RCX);
            x_mov32_rm(c, X_R9, X_RAX, (int32_t)offsetof(JSBigInt, tab) - 4);
            x_sub32_mi(c, X_RCX, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 32);
            x_test32_rr(c, X_R9, X_R9);
            x_jcc(c, (op == OP_lt || op == OP_lte) ? X_CC_NS : X_CC_S, ret_cond_true);
            x_jmp(c, ret_cond_false);
        }

        tb_bind(c, bi_lhs_fc);
        x_cmp32_ri(c, X_RDX, JS_TAG_BIG_INT);
        x_jcc(c, X_CC_NE, not_bi_fc);
        x_cmp32_ri(c, X_R8, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, slow_lbl);
        {
            x_mov_rm(c, X_RAX, X_R13, -32);
            x_cmp32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_jcc(c, X_CC_LE, slow_lbl);
            x_mov32_rm(c, X_RCX, X_RAX, offsetof(JSBigInt, len));
            x_shl64_ri(c, X_RCX, 2);
            x_add64_rr(c, X_RCX, X_RAX);
            x_mov32_rm(c, X_R9, X_RCX, (int32_t)offsetof(JSBigInt, tab) - 4);
            x_sub32_mi(c, X_RAX, TJIT_RC_OFF, 1);
            x_sub64_ri(c, X_R13, 32);
            x_test32_rr(c, X_R9, X_R9);
            x_jcc(c, (op == OP_gt || op == OP_gte) ? X_CC_NS : X_CC_S, ret_cond_true);
            x_jmp(c, ret_cond_false);
        }
        tb_bind(c, not_bi_fc);
    }
    {
        int32_t a_is_f64 = tb_new_label(c), a_done = tb_new_label(c);
        int32_t b_is_f64 = tb_new_label(c), b_done = tb_new_label(c);
        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_E, a_is_f64);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NE, slow_lbl);
        x_mov32_rm(c, X_RAX, X_R13, -32);
        x_cvtsi2sd(c, 1, X_RAX);
        x_jmp(c, a_done);
        tb_bind(c, a_is_f64);
        x_mov_rm(c, X_RAX, X_R13, -32);
        x_movq_xr(c, 1, X_RAX);
        tb_bind(c, a_done);

        x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_E, b_is_f64);
        x_test32_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_NE, slow_lbl);
        x_mov32_rm(c, X_RCX, X_R13, -16);
        x_cvtsi2sd(c, 2, X_RCX);
        x_jmp(c, b_done);
        tb_bind(c, b_is_f64);
        x_mov_rm(c, X_RCX, X_R13, -16);
        x_movq_xr(c, 2, X_RCX);
        tb_bind(c, b_done);

        x_sub64_ri(c, X_R13, 32);
        x_ucomisd(c, 1, 2);
        x_jcc(c, TJIT_CC_FP_NAN, is_neq ? ret_cond_true : ret_cond_false);
        int fcc = (op == OP_lt)                         ? X_CC_B
                  : (op == OP_lte)                      ? X_CC_BE
                  : (op == OP_gt)                       ? X_CC_A
                  : (op == OP_gte)                      ? X_CC_AE
                  : (op == OP_eq || op == OP_strict_eq) ? X_CC_E
                                                        : X_CC_NE;
        x_jcc(c, fcc, ret_cond_true);
    }
    if (is_val_mode) {
        tb_bind(c, ret_cond_false);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_store_u32_payload(c, X_R13, 0, X_RAX);
        x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
        x_add64_ri(c, X_R13, 16);
        x_ret(c);

        tb_bind(c, ret_cond_true);
        x_mov_ri32(c, X_RAX, 1);
        x_store_u32_payload(c, X_R13, 0, X_RAX);
        x_mov_mi32(c, X_R13, 8, JS_TAG_BOOL);
        x_add64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, slow_lbl);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);
    } else {
        tb_bind(c, ret_cond_false);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, ret_cond_true);
        x_mov_ri32(c, X_RAX, 1);
        x_ret(c);

        tb_bind(c, slow_lbl);
        x_mov_ri32(c, X_RAX, -1);
        x_ret(c);
    }
}

static uint8_t *tjit_ensure_cmp_br_stub(TJitRuntime *jrt, int op)
{
    int idx = op - OP_lt;
    if (!jrt || idx < 0 || idx >= 10 || idx == 4 || idx == 5)
        return NULL;
    if (jrt->cmp_br_stub[idx])
        return jrt->cmp_br_stub[idx];

    TJitBuf buf;
    tb_init(&buf);
    tjit_emit_cmp_core_shared(&buf, op, 0);
    if (!tb_link(&buf)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "cmp_br_stub");
    tb_free(&buf);
    jrt->cmp_br_stub[idx] = rx;
    return rx;
}

/* AC4: Zero-Stack, Zero-RC Pure-ASM Register Compare + Branch Stub (OP_lt .. OP_strict_neq)
 * For borrowed / immediate / unboxed VStack operands (0 stack pushes, 0 rc++/rc--, 0 XMM3..XMM15 clobbers!):
 * Inputs:  (RAX, EDX) = LHS (payload, tag), (RCX, R8D) = RHS (payload, tag)
 * Outputs: EAX = 1 (TRUE), EAX = 0 (FALSE), EAX = -1 (slow fallback required; caller materializes VSlots) */
static uint8_t *tjit_ensure_cmp_br_reg_stub(TJitRuntime *jrt, int op)
{
    int idx = op - OP_lt;
    if (!jrt || idx < 0 || idx >= 10 || idx == 4 || idx == 5)
        return NULL;
    if (jrt->cmp_br_reg_stub[idx])
        return jrt->cmp_br_reg_stub[idx];

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int is_neq = (op == OP_neq || op == OP_strict_neq);
    int32_t ret_cond_true = tb_new_label(c);
    int32_t ret_cond_false = tb_new_label(c);
    int32_t slow_lbl = tb_new_label(c);
    int32_t eq_true_lbl = is_neq ? ret_cond_false : ret_cond_true;
    int32_t eq_false_lbl = is_neq ? ret_cond_true : ret_cond_false;

    x_arch_entry(c);
    if (op == OP_eq || op == OP_neq || op == OP_strict_eq || op == OP_strict_neq) {
        int is_strict = (op == OP_strict_eq || op == OP_strict_neq);
        int32_t try_num_cmp = tb_new_label(c);
        int32_t same_tag_lbl = tb_new_label(c);
        x_cmp32_rr(c, X_RDX, X_R8);
        x_jcc(c, X_CC_E, same_tag_lbl);
        if (is_strict) {
            x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, try_num_cmp);
            x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
            x_jcc(c, X_CC_E, try_num_cmp);
            x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
            x_jcc(c, X_CC_E, slow_lbl);
            x_cmp32_ri(c, X_R8, JS_TAG_STRING_ROPE);
            x_jcc(c, X_CC_E, slow_lbl);
            x_jmp(c, eq_false_lbl);
        } else {
            int32_t b_is_nu = tb_new_label(c), a_is_nu = tb_new_label(c);
            size_t hdda_off = tjit_bf_layout()->obj_htmldda_off;
            uint8_t hdda_mask = tjit_bf_layout()->obj_htmldda_mask;
            x_cmp32_ri(c, X_R8, JS_TAG_NULL);
            x_jcc(c, X_CC_E, b_is_nu);
            x_cmp32_ri(c, X_R8, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_E, b_is_nu);
            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
            x_jcc(c, X_CC_E, a_is_nu);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_NE, try_num_cmp);

            tb_bind(c, a_is_nu);
            if (hdda_mask) {
                x_cmp32_ri(c, X_R8, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, eq_false_lbl);
                x_test8_mi(c, X_RCX, (int32_t)hdda_off, hdda_mask);
                x_jcc(c, X_CC_NE, slow_lbl);
            }
            x_jmp(c, eq_false_lbl);

            tb_bind(c, b_is_nu);
            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
            x_jcc(c, X_CC_E, eq_true_lbl);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_E, eq_true_lbl);
            if (hdda_mask) {
                x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
                x_jcc(c, X_CC_NE, eq_false_lbl);
                x_test8_mi(c, X_RAX, (int32_t)hdda_off, hdda_mask);
                x_jcc(c, X_CC_NE, slow_lbl);
            }
            x_jmp(c, eq_false_lbl);
        }

        tb_bind(c, same_tag_lbl);
        {
            int32_t chk_val32 = tb_new_label(c), chk_str = tb_new_label(c),
                    do_val32 = tb_new_label(c);
            x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
            x_jcc(c, X_CC_E, chk_val32);
            x_cmp32_ri(c, X_RDX, JS_TAG_SYMBOL);
            x_jcc(c, X_CC_NE, do_val32);
            tb_bind(c, chk_val32);
            x_cmp64_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_E, eq_true_lbl);
            x_jmp(c, eq_false_lbl);

            tb_bind(c, do_val32);
            x_cmp32_ri(c, X_RDX, JS_TAG_NULL);
            x_jcc(c, X_CC_E, eq_true_lbl);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNDEFINED);
            x_jcc(c, X_CC_E, eq_true_lbl);
            x_test32_rr(c, X_RDX, X_RDX); /* JS_TAG_INT */
            int32_t cmp_i32_lbl = tb_new_label(c);
            x_jcc(c, X_CC_E, cmp_i32_lbl);
            x_cmp32_ri(c, X_RDX, JS_TAG_BOOL);
            x_jcc(c, X_CC_E, cmp_i32_lbl);
            x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
            x_jcc(c, X_CC_NE, chk_str);
            tb_bind(c, cmp_i32_lbl);
            x_cmp32_rr(c, X_RAX, X_RCX);
            x_jcc(c, X_CC_E, eq_true_lbl);
            x_jmp(c, eq_false_lbl);

            tb_bind(c, chk_str);
            x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
            x_jcc(c, X_CC_NE, try_num_cmp);
            {
                JSString ds_atm, ds_atv, d_km, d_kn;
                memset(&ds_atm, 0, sizeof(ds_atm));
                ds_atm.atom_type = 3;
                memset(&ds_atv, 0, sizeof(ds_atv));
                ds_atv.atom_type = JS_ATOM_TYPE_STRING;
                memset(&d_km, 0, sizeof(d_km));
                d_km.kind = 3;
                memset(&d_kn, 0, sizeof(d_kn));
                d_kn.kind = JS_STRING_KIND_NORMAL;
                uint32_t at_m = 0, at_v = 0, km_m = 0, kn_v = 0;
                memcpy(&at_m, (const uint8_t *)&ds_atm + 4, 4);
                memcpy(&at_v, (const uint8_t *)&ds_atv + 4, 4);
                memcpy(&km_m, (const uint8_t *)&d_km + 4, 4);
                memcpy(&kn_v, (const uint8_t *)&d_kn + 4, 4);

                int32_t s_bytes = tb_new_label(c), s_lp8 = tb_new_label(c);
                int32_t s_lp1_chk = tb_new_label(c), s_lp1 = tb_new_label(c);
                x_cmp64_rr(c, X_RAX, X_RCX);
                x_jcc(c, X_CC_E, eq_true_lbl);
                x_mov32_rm(c, X_R9, X_RAX, 0);
                x_mov32_rm(c, X_R10, X_RCX, 0);
                x_mov32_rr(c, X_R11, X_R9);
                x_xor32_rr(c, X_R11, X_R10);
                x_and32_ri(c, X_R11, 0x7fffffff);
                x_jcc(c, X_CC_NE, eq_false_lbl);

                x_mov32_rm(c, X_RSI, X_RAX, 4);
                x_mov32_rm(c, X_RDI, X_RCX, 4);
                x_mov32_rr(c, X_R11, X_RSI);
                x_and32_ri(c, X_R11, (int32_t)at_m);
                x_cmp32_ri(c, X_R11, (int32_t)at_v);
                x_jcc(c, X_CC_NE, s_bytes);
                x_mov32_rr(c, X_R11, X_RDI);
                x_and32_ri(c, X_R11, (int32_t)at_m);
                x_cmp32_ri(c, X_R11, (int32_t)at_v);
                x_jcc(c, X_CC_E, eq_false_lbl);

                tb_bind(c, s_bytes);
                x_mov32_rr(c, X_R11, X_R9);
                x_or32_rr(c, X_R11, X_R10);
                x_test32_rr(c, X_R11, X_R11);
                x_jcc(c, X_CC_S, slow_lbl);
                x_and32_ri(c, X_RSI, (int32_t)km_m);
                x_cmp32_ri(c, X_RSI, (int32_t)kn_v);
                x_jcc(c, X_CC_NE, slow_lbl);
                x_and32_ri(c, X_RDI, (int32_t)km_m);
                x_cmp32_ri(c, X_RDI, (int32_t)kn_v);
                x_jcc(c, X_CC_NE, slow_lbl);

                x_test32_rr(c, X_R9, X_R9);
                x_jcc(c, X_CC_E, eq_true_lbl);
                x_lea(c, X_RSI, X_RAX, (int32_t)sizeof(JSString));
                x_lea(c, X_RDI, X_RCX, (int32_t)sizeof(JSString));
                tb_bind(c, s_lp8);
                x_cmp32_ri(c, X_R9, 8);
                x_jcc(c, X_CC_B, s_lp1_chk);
                x_mov_rm(c, X_R10, X_RSI, 0);
                x_cmp64_rm(c, X_R10, X_RDI, 0);
                x_jcc(c, X_CC_NE, eq_false_lbl);
                x_add64_ri(c, X_RSI, 8);
                x_add64_ri(c, X_RDI, 8);
                x_sub32_ri(c, X_R9, 8);
                x_jcc(c, X_CC_NE, s_lp8);
                x_jmp(c, eq_true_lbl);

                tb_bind(c, s_lp1_chk);
                x_test32_rr(c, X_R9, X_R9);
                x_jcc(c, X_CC_E, eq_true_lbl);
                tb_bind(c, s_lp1);
                x_movzx8_rm(c, X_R10, X_RSI, 0);
                x_movzx8_rm(c, X_R11, X_RDI, 0);
                x_cmp32_rr(c, X_R10, X_R11);
                x_jcc(c, X_CC_NE, eq_false_lbl);
                x_add64_ri(c, X_RSI, 1);
                x_add64_ri(c, X_RDI, 1);
                x_sub32_ri(c, X_R9, 1);
                x_jcc(c, X_CC_NE, s_lp1);
                x_jmp(c, eq_true_lbl);
            }
        }
        tb_bind(c, try_num_cmp);
    } else {
        int cc = tc_cmp_to_x86_cc(op);
        int32_t try_num_rel = tb_new_label(c);
        x_cmp32_ri(c, X_RDX, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, try_num_rel);
        x_cmp32_ri(c, X_R8, JS_TAG_SHORT_BIG_INT);
        x_jcc(c, X_CC_NE, try_num_rel);
        x_cmp32_rr(c, X_RAX, X_RCX);
        x_jcc(c, cc, ret_cond_true);
        x_jmp(c, ret_cond_false);
        tb_bind(c, try_num_rel);
    }
    {
        int32_t a_is_f64 = tb_new_label(c), a_done = tb_new_label(c);
        int32_t b_is_f64 = tb_new_label(c), b_done = tb_new_label(c);
        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_E, a_is_f64);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NE, slow_lbl);
        x_cvtsi2sd(c, 1, X_RAX);
        x_jmp(c, a_done);
        tb_bind(c, a_is_f64);
        x_movq_xr(c, 1, X_RAX);
        tb_bind(c, a_done);

        x_cmp32_ri(c, X_R8, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_E, b_is_f64);
        x_test32_rr(c, X_R8, X_R8);
        x_jcc(c, X_CC_NE, slow_lbl);
        x_cvtsi2sd(c, 2, X_RCX);
        x_jmp(c, b_done);
        tb_bind(c, b_is_f64);
        x_movq_xr(c, 2, X_RCX);
        tb_bind(c, b_done);

        x_ucomisd(c, 1, 2);
        x_jcc(c, TJIT_CC_FP_NAN, is_neq ? ret_cond_true : ret_cond_false);
        int fcc = (op == OP_lt)                         ? X_CC_B
                  : (op == OP_lte)                      ? X_CC_BE
                  : (op == OP_gt)                       ? X_CC_A
                  : (op == OP_gte)                      ? X_CC_AE
                  : (op == OP_eq || op == OP_strict_eq) ? X_CC_E
                                                        : X_CC_NE;
        x_jcc(c, fcc, ret_cond_true);
    }
    tb_bind(c, ret_cond_false);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, ret_cond_true);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    tb_bind(c, slow_lbl);
    x_mov_ri32(c, X_RAX, -1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "cmp_br_reg_stub");
    tb_free(&buf);
    jrt->cmp_br_reg_stub[idx] = rx;
    return rx;
}

/* 2. Shared Standalone Non-Int32 Compare-to-Boolean Stub (OP_lt .. OP_strict_neq):
 * Reuses tjit_ensure_cmp_br_stub: on EAX >= 0 (R13 already decremented by 32!), writes JS_TAG_BOOL at [R13]
 * and advances R13 += 16, returning EAX = 0; on EAX < 0 returns EAX = 1 (slow)! */
static uint8_t *tjit_ensure_cmp_val_stub(TJitRuntime *jrt, int op)
{
    int idx = op - OP_lt;
    if (!jrt || idx < 0 || idx >= 10 || idx == 4 || idx == 5)
        return NULL;
    if (jrt->cmp_val_stub[idx])
        return jrt->cmp_val_stub[idx];

    /* AG3: Direct single-frame cmp_val_stub (eliminates nested CALL/RET through cmp_br_stub!) */
    TJitBuf buf;
    tb_init(&buf);
    tjit_emit_cmp_core_shared(&buf, op, 1);
    if (!tb_link(&buf)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "cmp_val_stub");
    tb_free(&buf);
    jrt->cmp_val_stub[idx] = rx;
    return rx;
}

/* 3. Shared Non-Dense-Array Tail Stubs for OP_get_array_el (is_el2=0) and OP_get_array_el2 (is_el2=1):
 * Inputs: R12 = ctx, R13 = sp ([R13-32] = obj, [R13-16] = prop)
 * Outputs: EAX = 0 (hit: stack & refs updated), EAX = 1 (miss -> TJIT_SLOW_GET_EL[2]) */
static inline void tc_emit_x64_dict_int_slot_probe(TJitBuf *c, int for_write, int32_t miss_lbl)
{
    int32_t lp = tb_new_label(c), nxt = tb_new_label(c), hit_ok = tb_new_label(c);
    if (for_write) {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        x_test8_mi(c, X_R8, (int32_t)_bf->obj_proto_off, _bf->obj_proto_mask);
        x_jcc(c, X_CC_NE, miss_lbl);
    }
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_mov32_rm(c, X_R11, X_R10, offsetof(JSShape, prop_hash_mask));
    x_test32_rr(c, X_R11, X_R11);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov32_rr(c, X_R9, X_RCX);
    x_or32_ri(c, X_R9, (int32_t)0x80000000u);
    x_add32_ri(c, X_R11, 1);
    x_bsr64_rr(c, X_RDX, X_R11);
    x_mov_ri32(c, X_RCX, 64);
    x_sub32_rr(c, X_RCX, X_RDX);
    x_mov_ri64(c, X_RAX, 0x61c8864680b583ebULL);
    x_imul64_rr(c, X_RAX, X_R9);
    x_shr64_cl(c, X_RAX);
    x_shl64_ri(c, X_R11, 2);
    x_add64_ri(c, X_R11, (int32_t)offsetof(JSShape, hash_table));
    x_add64_rr(c, X_R11, X_R10);
    x_neg64(c, X_RAX);
    x_sub64_ri(c, X_RAX, 1);
    x_shl64_ri(c, X_RAX, 2);
    x_add64_rr(c, X_RAX, X_R11);
    x_mov32_rm(c, X_RAX, X_RAX, 0);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_E, miss_lbl);
    tb_bind(c, lp);
    x_sub32_ri(c, X_RAX, 1);
    x_mov_rr(c, X_R10, X_RAX);
    x_shl64_ri(c, X_R10, 3);
    x_add64_rr(c, X_R10, X_R11);
    x_cmp32_rm(c, X_R9, X_R10, 4);
    x_jcc(c, X_CC_NE, nxt);
    x_mov32_rm(c, X_RDX, X_R10, 0);
    if (for_write) {
        x_and32_ri(c, X_RDX, (int32_t)((uint32_t)(JS_PROP_TMASK | JS_PROP_WRITABLE) << 26));
        x_cmp32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_WRITABLE << 26));
        x_jcc(c, X_CC_NE, miss_lbl);
    } else {
        x_test32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, miss_lbl);
    }
    x_shl64_ri(c, X_RAX, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_add64_rr(c, X_R9, X_RAX);
    x_jmp(c, hit_ok);
    tb_bind(c, nxt);
    x_mov32_rm(c, X_RAX, X_R10, 0);
    x_and32_ri(c, X_RAX, 0x03ffffff);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, lp);
    x_jmp(c, miss_lbl);
    tb_bind(c, hit_ok);
}

static uint8_t *tjit_ensure_get_el_tail_stub(TJitRuntime *jrt, int is_el2)
{
    if (!jrt)
        return NULL;
    uint8_t **slot = is_el2 ? &jrt->get_el2_tail_stub : &jrt->get_el_tail_stub;
    if (*slot)
        return *slot;
    uint8_t *str_st = tjit_ensure_str_idx_stub(jrt);
    uint8_t *sk_st = is_el2 ? NULL : tjit_ensure_str_key_stub(jrt);
    uint8_t *mg_st = tjit_ensure_mega_get_stub(jrt);
    uint8_t *ta_get = tjit_ensure_ta_get_stub(jrt);
    if (!str_st || (!is_el2 && !sk_st) || !mg_st || !ta_get)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t try_str_key = tb_new_label(c);
    int32_t try_str_el = tb_new_label(c);
    int32_t try_i32 = tb_new_label(c);
    int32_t try_ta_ext = tb_new_label(c);
    int32_t try_dict_int = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
    x_jcc(c, X_CC_NE, try_str_key);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, try_str_el);
    x_mov_rm(c, X_R8, X_R13, -32);
    if (!is_el2) {
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
    }
    x_mov32_rm(c, X_RCX, X_R13, -16);
    x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
    x_cmp32_rr(c, X_RCX, X_R10);
    x_jcc(c, X_CC_AE, try_dict_int);
    x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
    x_jcc(c, X_CC_E, try_dict_int);
    x_cmp32_ri(c, X_R9, JS_CLASS_OBJECT);
    x_jcc(c, X_CC_E, try_dict_int);

    /* FLOAT64_ARRAY */
    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT64_ARRAY);
    x_jcc(c, X_CC_NE, try_i32);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_shl64_ri(c, X_RCX, 3);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.double_ptr));
    x_add64_rr(c, X_R9, X_RCX);
    x_mov_rm(c, X_RAX, X_R9, 0);
    if (is_el2) {
        x_mov_mr(c, X_R13, -16, X_RAX);
        x_mov_mi32(c, X_R13, -8, JS_TAG_FLOAT64);
    } else {
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_mov_mr(c, X_R13, -32, X_RAX);
        x_mov_mi32(c, X_R13, -24, JS_TAG_FLOAT64);
        x_sub64_ri(c, X_R13, 16);
    }
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    int32_t try_i32_only = tb_new_label(c);
    tb_bind(c, try_i32);
    x_cmp32_ri(c, X_R9, JS_CLASS_UINT32_ARRAY);
    x_jcc(c, X_CC_NE, try_i32_only);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_shl64_ri(c, X_RCX, 2);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int32_ptr));
    x_add64_rr(c, X_R9, X_RCX);
    x_mov32_rm(c, X_RAX, X_R9, 0);
    {
        int32_t u32_hi = tb_new_label(c), u32_st = tb_new_label(c);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_S, u32_hi);
        x_xor32_rr(c, X_RDX, X_RDX);
        x_jmp(c, u32_st);
        tb_bind(c, u32_hi);
        x_cvtsi2sd64(c, 1, X_RAX);
        x_movq_rx(c, X_RAX, 1);
        x_mov_ri32(c, X_RDX, JS_TAG_FLOAT64);
        tb_bind(c, u32_st);
        if (is_el2) {
            x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        } else {
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
            x_sub64_ri(c, X_R13, 16);
        }
    }
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, try_i32_only);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT32_ARRAY);
    x_jcc(c, X_CC_NE, try_ta_ext);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_shl64_ri(c, X_RCX, 2);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int32_ptr));
    x_add64_rr(c, X_R9, X_RCX);
    x_mov32_rm(c, X_RAX, X_R9, 0);
    if (is_el2) {
        x_mov32_mr(c, X_R13, -16, X_RAX);
        x_mov_mi32(c, X_R13, -8, JS_TAG_INT);
    } else {
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_mov32_mr(c, X_R13, -32, X_RAX);
        x_mov_mi32(c, X_R13, -24, JS_TAG_INT);
        x_sub64_ri(c, X_R13, 16);
    }
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    /* Other TypedArrays */
    tb_bind(c, try_ta_ext);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)ta_get);
    x_call_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_test32_rr(c, X_RDX, X_RDX);
    x_jcc(c, X_CC_S, miss_lbl);
    if (is_el2) {
        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
    } else {
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        x_sub64_ri(c, X_R13, 16);
    }
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    /* Dictionary (!fast_array) & OOB int32 lookup via direct JSShape hash probe (0 mcache churn!) */
    tb_bind(c, try_dict_int);
    {
        int32_t dict_probe = tb_new_label(c), dict_c = tb_new_label(c);
        size_t fa_o = tjit_bf_layout()->obj_fast_arr_off;
        uint8_t fa_m = tjit_bf_layout()->obj_fast_arr_mask;
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
        x_jcc(c, X_CC_NE, dict_c);
        x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, dict_probe);
        x_cmp32_ri(c, X_R9, JS_CLASS_OBJECT);
        x_jcc(c, X_CC_NE, miss_lbl);
        tb_bind(c, dict_probe);
        tc_emit_x64_dict_int_slot_probe(c, 0, dict_c);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        if (is_el2) {
            x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        } else {
            x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
            x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
            x_sub64_ri(c, X_R13, 16);
        }
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);

        tb_bind(c, dict_c);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_rr(c, X_RSI, X_R13);
        x_mov_ri32(c, X_RDX, is_el2);
        x_sub64_ri(c, X_RSP, 8);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_str_key_at0_ex);
        x_call_c_reg(c, X_RAX);
        x_add64_ri(c, X_RSP, 8);
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_NE, miss_lbl);
        if (!is_el2)
            x_sub64_ri(c, X_R13, 16);
        x_ret(c);
    }

    /* String / trivial Rope indexed access */
    tb_bind(c, try_str_el);
    if (!is_el2) {
        int32_t el_rope = tb_new_label(c), el_call_st = tb_new_label(c);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, el_rope);
        x_mov_rm(c, X_R8, X_R13, -32);
        x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_mov_rr(c, X_R10, X_R8);
        x_jmp(c, el_call_st);
        tb_bind(c, el_rope);
        x_cmp32_mi(c, X_R13, -24, JS_TAG_STRING_ROPE);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R10, X_R13, -32);
        x_cmp32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_cmp32_mi(c, X_R10, (int32_t)(offsetof(JSStringRope, right) + 8), JS_TAG_STRING);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R9, X_R10, (int32_t)offsetof(JSStringRope, right));
        x_mov32_rm(c, X_RAX, X_R9, 0);
        x_and32_ri(c, X_RAX, 0x7fffffff);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_cmp32_mi(c, X_R10, (int32_t)(offsetof(JSStringRope, left) + 8), JS_TAG_STRING);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R8, X_R10, (int32_t)offsetof(JSStringRope, left));
        tb_bind(c, el_call_st);
        x_push(c, X_R10);
        x_mov32_rm(c, X_RCX, X_R13, -16);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)str_st);
        x_call_reg(c, X_RAX);
        x_pop(c, X_R10);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, miss_lbl);
        x_sub32_mi(c, X_R10, TJIT_RC_OFF, 1);
        x_store_jsval(c, X_R13, -32, X_RAX, X_RDX);
        x_sub64_ri(c, X_R13, 16);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
    } else {
        x_cmp32_mi(c, X_R13, -24, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R8, X_R13, -32);
        x_mov32_rm(c, X_RCX, X_R13, -16);
        x_sub64_ri(c, X_RSP, 8);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)str_st);
        x_call_reg(c, X_RAX);
        x_add64_ri(c, X_RSP, 8);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, miss_lbl);
        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
    }

    /* Interned / cached String-Key & Symbol lookup */
    tb_bind(c, try_str_key);
    if (!is_el2) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)sk_st);
        x_jmp_reg(c, X_RAX); /* tail jump keeps RSP % 16 == 8! */
    } else {
        /* AC3: Pure-ASM OP_get_array_el2 fast path for bracket method calls `visitor[node.type](...)` & `x[Symbol.iterator]()`!
         * Note: OP_get_array_el2 keeps [R13-32] = obj intact on stack and replaces [R13-16] = prop with method! */
        JSString ds_mask, ds_str, ds_sym, ds_gsym;
        memset(&ds_mask, 0, sizeof(ds_mask));
        ds_mask.atom_type = 3;
        memset(&ds_str, 0, sizeof(ds_str));
        ds_str.atom_type = JS_ATOM_TYPE_STRING;
        memset(&ds_sym, 0, sizeof(ds_sym));
        ds_sym.atom_type = JS_ATOM_TYPE_SYMBOL;
        memset(&ds_gsym, 0, sizeof(ds_gsym));
        ds_gsym.atom_type = JS_ATOM_TYPE_GLOBAL_SYMBOL;
        uint32_t at_mask = 0, str_at_val = 0, sym_at_val = 0, gsym_at_val = 0;
        memcpy(&at_mask, (const uint8_t *)&ds_mask + 4, 4);
        memcpy(&str_at_val, (const uint8_t *)&ds_str + 4, 4);
        memcpy(&sym_at_val, (const uint8_t *)&ds_sym + 4, 4);
        memcpy(&gsym_at_val, (const uint8_t *)&ds_gsym + 4, 4);
        TJitIStrPropEntry *icache = tjit_ensure_istr_cache(jrt);
        size_t exo_o = tjit_bf_layout()->obj_exotic_off;
        uint8_t exo_m = tjit_bf_layout()->obj_exotic_mask;
        const int32_t ht_off4_p1 = (int32_t)(offsetof(JSShape, hash_table) >> 2) + 1;

        int32_t el2_try_sym = tb_new_label(c), el2_sym_res = tb_new_label(c);
        int32_t el2_probe_ic = tb_new_label(c), el2_ic_miss = tb_new_label(c);
        int32_t el2_chk_dig = tb_new_label(c);
        int32_t el2_hash_lk = tb_new_label(c), el2_atom_lp = tb_new_label(c);
        int32_t el2_atom_ok = tb_new_label(c), el2_commit = tb_new_label(c);

        x_cmp32_mi(c, X_R13, -24, JS_TAG_OBJECT);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_R8, X_R13, -32);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_STRING);
        x_jcc(c, X_CC_NE, el2_try_sym);

        x_mov_rm(c, X_RSI, X_R13, -16);
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_mov32_rr(c, X_RDX, X_RAX);
        x_and32_ri(c, X_RDX, (int32_t)at_mask);
        x_cmp32_ri(c, X_RDX, (int32_t)str_at_val);
        x_jcc(c, X_CC_NE, miss_lbl);

        tb_bind(c, el2_probe_ic);
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));

        if (icache) {
            int32_t el2_have_at = tb_new_label(c), el2_unset = tb_new_label(c);
            int32_t el2_have_ksh = tb_new_label(c);
            const int32_t el2_oproto_off = (int32_t)((size_t)JS_CLASS_OBJECT * sizeof(JSValue));
            x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
            x_jcc(c, X_CC_NE, el2_ic_miss);
            x_mov_rr(c, X_R11, X_R10);
            x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), 0);
            x_jcc(c, X_CC_NE, el2_have_ksh);
            x_mov_rm(c, X_RCX, X_R12, offsetof(JSContext, class_proto));
            x_test64_rr(c, X_RCX, X_RCX);
            x_jcc(c, X_CC_E, el2_have_ksh);
            x_cmp32_mi(c, X_RCX, el2_oproto_off + 8, JS_TAG_OBJECT);
            x_jcc(c, X_CC_NE, el2_have_ksh);
            x_mov_rm(c, X_RCX, X_RCX, el2_oproto_off);
            x_cmp64_mr(c, X_R10, offsetof(JSShape, proto), X_RCX);
            x_jcc(c, X_CC_NE, el2_have_ksh);
            x_mov_rr(c, X_R11, X_RCX);
            x_or64_ri(c, X_R11, 1);
            tb_bind(c, el2_have_ksh);
            x_mov_rr(c, X_RCX, X_R11);
            x_shr64_ri(c, X_RCX, 5);
            x_mov_rr(c, X_RDX, X_RSI);
            x_shr64_ri(c, X_RDX, 4);
            x_xor32_rr(c, X_RCX, X_RDX);
            x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
            x_shl64_ri(c, X_RCX, 5);
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)icache);
            x_add64_rr(c, X_RDI, X_RCX);
            x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, shape), X_R11);
            x_jcc(c, X_CC_NE, el2_ic_miss);
            x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, str), X_RSI);
            x_jcc(c, X_CC_NE, el2_ic_miss);
            x_mov32_rm(c, X_R9, X_RDI, offsetof(TJitIStrPropEntry, atom));
            if (jrt->owner_rt)
                x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)jrt->owner_rt);
            else
                x_mov_rm(c, X_RAX, X_R12, offsetof(JSContext, rt));
            x_cmp32_rm(c, X_R9, X_RAX, offsetof(JSRuntime, atom_size));
            x_jcc(c, X_CC_AE, el2_ic_miss);
            x_mov_rm(c, X_RCX, X_RAX, offsetof(JSRuntime, atom_array));
            x_mov_rm_idx(c, X_RCX, X_RCX, X_R9, 3, 0);
            x_cmp64_rr(c, X_RCX, X_RSI);
            x_jcc(c, X_CC_NE, el2_ic_miss);
            x_mov32_rm(c, X_RDX, X_RDI, offsetof(TJitIStrPropEntry, slot));
            x_cmp32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_count));
            x_jcc(c, X_CC_AE, el2_unset);
            x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
            x_cmp32_rm(c, X_RCX, X_RDI, offsetof(TJitIStrPropEntry, hash_mask));
            x_jcc(c, X_CC_NE, el2_have_at);
            x_add64_rr(c, X_RCX, X_RDX);
            x_add64_rr(c, X_RCX, X_RDX);
            x_add64_ri(c, X_RCX, ht_off4_p1);
            x_shl64_ri(c, X_RCX, 2);
            x_add64_rr(c, X_RCX, X_R10);
            x_cmp32_rm(c, X_R9, X_RCX, 4);
            x_jcc(c, X_CC_NE, el2_have_at);
            x_test32_mi(c, X_RCX, 0, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
            x_jcc(c, X_CC_NE, miss_lbl);
            x_shl64_ri(c, X_RDX, 4);
            x_mov_rm(c, X_RCX, X_R8, offsetof(JSObject, prop));
            x_add64_rr(c, X_RCX, X_RDX);
            x_load_jsval(c, X_RAX, X_RDX, X_RCX, 0);
            x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
            x_jcc(c, X_CC_E, miss_lbl);
            x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
            x_jmp(c, el2_commit);

            tb_bind(c, el2_unset);
            x_cmp32_ri(c, X_RDX, (int32_t)TJIT_ISTR_SLOT_UNSET);
            x_jcc(c, X_CC_NE, el2_have_at);
            x_mov_rm(c, X_RAX, X_RAX, offsetof(JSRuntime, property_ic_mega_epoch));
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, el2_have_at);
            x_cmp64_mr(c, X_RDI, offsetof(TJitIStrPropEntry, mega_epoch), X_RAX);
            x_jcc(c, X_CC_NE, el2_have_at);
            x_xor32_rr(c, X_RAX, X_RAX);
            x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
            x_jmp(c, el2_commit);

            tb_bind(c, el2_have_at);
            x_mov32_rr(c, X_RCX, X_R9);
            x_jmp(c, el2_atom_ok);
        }

        tb_bind(c, el2_ic_miss);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_SYMBOL);
        x_jcc(c, X_CC_E, el2_sym_res);

        tb_bind(c, el2_chk_dig);
        x_mov32_rm(c, X_RDX, X_RSI, 0);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_LE, el2_hash_lk);
        x_movzx8_rm(c, X_RDX, X_RSI, (int32_t)sizeof(JSString));
        x_sub32_ri(c, X_RDX, '0');
        x_cmp32_ri(c, X_RDX, 9);
        x_jcc(c, X_CC_BE, miss_lbl);
        x_jmp(c, el2_hash_lk);

        tb_bind(c, el2_try_sym);
        x_cmp32_mi(c, X_R13, -8, JS_TAG_SYMBOL);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_RSI, X_R13, -16);
        x_cmp32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_jmp(c, el2_probe_ic);

        tb_bind(c, el2_sym_res);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_mov32_rr(c, X_RDX, X_RAX);
        x_and32_ri(c, X_RDX, (int32_t)at_mask);
        x_cmp32_ri(c, X_RDX, (int32_t)gsym_at_val);
        x_jcc(c, X_CC_E, el2_hash_lk);
        x_cmp32_ri(c, X_RDX, (int32_t)sym_at_val);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov32_rm(c, X_RCX, X_RSI, offsetof(JSString, hash_next));
        x_jmp(c, el2_atom_ok);

        tb_bind(c, el2_hash_lk);
        x_mov32_rm(c, X_RAX, X_RSI, 4);
        x_and32_ri(c, X_RAX, JS_ATOM_HASH_MASK);
        if (jrt->owner_rt)
            x_mov_ri64(c, X_RDI, (uint64_t)(uintptr_t)jrt->owner_rt);
        else
            x_mov_rm(c, X_RDI, X_R12, offsetof(JSContext, rt));
        x_mov32_rm(c, X_RDX, X_RDI, offsetof(JSRuntime, atom_hash_size));
        x_sub32_ri(c, X_RDX, 1);
        x_and32_rr(c, X_RAX, X_RDX);
        x_mov_rm(c, X_RCX, X_RDI, offsetof(JSRuntime, atom_hash));
        x_shl64_ri(c, X_RAX, 2);
        x_add64_rr(c, X_RCX, X_RAX);
        x_mov32_rm(c, X_RCX, X_RCX, 0);
        x_mov_rm(c, X_RDI, X_RDI, offsetof(JSRuntime, atom_array));
        tb_bind(c, el2_atom_lp);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov_rm_idx(c, X_RAX, X_RDI, X_RCX, 3, 0);
        x_cmp64_rr(c, X_RAX, X_RSI);
        x_jcc(c, X_CC_E, el2_atom_ok);
        x_mov32_rm(c, X_RCX, X_RAX, offsetof(JSString, hash_next));
        x_jmp(c, el2_atom_lp);

        tb_bind(c, el2_atom_ok);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
        x_sub64_ri(c, X_RSP, 8);
        x_call_stub(c, jrt, mg_st);
        x_add64_ri(c, X_RSP, 8);
        x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
        x_jcc(c, X_CC_E, miss_lbl);
        x_mov_rm(c, X_RSI, X_R13, -16);
        if (icache) {
            int32_t sk_fill = tb_new_label(c), el2_Own = tb_new_label(c);
            x_cmp32_mi(c, X_R13, -8, JS_TAG_STRING);
            x_jcc(c, X_CC_NE, sk_fill);
            x_test8_mi(c, X_R8, (int32_t)exo_o, exo_m);
            x_jcc(c, X_CC_NE, sk_fill);
            x_cmp32_ri(c, X_R11, (int32_t)0xFFFE0000u);
            x_jcc(c, X_CC_B, el2_Own);
            x_jmp(c, sk_fill);
            tb_bind(c, el2_Own);
            x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
            x_mov_rr(c, X_RCX, X_R10);
            x_shr64_ri(c, X_RCX, 5);
            x_mov_rr(c, X_R11, X_RSI);
            x_shr64_ri(c, X_R11, 4);
            x_xor32_rr(c, X_RCX, X_R11);
            x_and32_ri(c, X_RCX, (int32_t)(TJIT_ISTR_CACHE_SIZE - 1u));
            x_shl64_ri(c, X_RCX, 5);
            x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)icache);
            x_add64_rr(c, X_R11, X_RCX);
            x_mov32_rm(c, X_RCX, X_R10, offsetof(JSShape, prop_hash_mask));
            x_mov_mr(c, X_R11, offsetof(TJitIStrPropEntry, shape), X_R10);
            x_mov_mr(c, X_R11, offsetof(TJitIStrPropEntry, str), X_RSI);
            x_mov32_mr(c, X_R11, offsetof(TJitIStrPropEntry, atom), X_R9);
            x_mov32_mr(c, X_R11, offsetof(TJitIStrPropEntry, slot), X_RDI);
            x_mov32_mr(c, X_R11, offsetof(TJitIStrPropEntry, hash_mask), X_RCX);
            tb_bind(c, sk_fill);
        }

        tb_bind(c, el2_commit);
        x_sub32_mi(c, X_RSI, TJIT_RC_OFF, 1);
        x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
    }

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx =
        tjit_arena_publish_stub(jrt, &buf, is_el2 ? "get_el2_tail_stub" : "get_el_tail_stub");
    tb_free(&buf);
    *slot = rx;
    return rx;
}

/* 4. Shared Non-Dense-Array Tail Stub for OP_put_array_el:
 * Inputs: R8 = JSObject *obj (rc > 1), ECX = idx, R12 = ctx, R13 = sp
 * Outputs: EAX = 0 (hit: stored, R8->rc--, R13 -= 48), EAX = 1 (miss -> slow) */
static uint8_t *tjit_ensure_put_el_tail_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->put_el_tail_stub)
        return jrt->put_el_tail_stub;
    uint8_t *ta_put = tjit_ensure_ta_put_stub(jrt);
    uint8_t *sk_put = tjit_ensure_str_key_put_stub(jrt);
    if (!ta_put || !sk_put)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t put_i32 = tb_new_label(c);
    int32_t try_ta_put = tb_new_label(c);
    int32_t miss_lbl = tb_new_label(c);

    int32_t try_append = tb_new_label(c);
    size_t fa_off = tjit_bf_layout()->obj_fast_arr_off;
    uint8_t fa_mask = tjit_bf_layout()->obj_fast_arr_mask;
    size_t ext_off = tjit_bf_layout()->obj_ext_off;
    uint8_t ext_mask = tjit_bf_layout()->obj_ext_mask;
    size_t sap_off = tjit_bf_layout()->ctx_sap_off;
    uint8_t sap_mask = tjit_bf_layout()->ctx_sap_mask;

    int32_t try_non_int_put = tb_new_label(c), grow_app_lbl = tb_new_label(c);
    int32_t chk_dict_put = tb_new_label(c);
    x_arch_entry(c);
    x_cmp32_mi(c, X_R13, -24, JS_TAG_INT);
    x_jcc(c, X_CC_NE, try_non_int_put);
    x_mov32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.count));
    x_cmp32_rr(c, X_RCX, X_R10);
    x_jcc(c, X_CC_E, try_append);
    x_jcc(c, X_CC_A, chk_dict_put);
    x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
    x_jcc(c, X_CC_E, chk_dict_put);
    x_cmp32_ri(c, X_R9, JS_CLASS_OBJECT);
    x_jcc(c, X_CC_E, chk_dict_put);

    x_cmp32_ri(c, X_R9, JS_CLASS_FLOAT64_ARRAY);
    x_jcc(c, X_CC_NE, put_i32);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R10, X_R10, offsetof(JSTypedArray, buffer));
    x_mov_rm(c, X_R10, X_R10, offsetof(JSObject, u.array_buffer));
    x_test8_mi(c, X_R10, (int32_t)offsetof(JSArrayBuffer, immutable), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    {
        int32_t f_from_int = tb_new_label(c), f_store = tb_new_label(c);
        x_mov32_rm(c, X_RDX, X_R13, -8);
        x_cmp32_ri(c, X_RDX, JS_TAG_FLOAT64);
        x_jcc(c, X_CC_NE, f_from_int);
        x_mov_rm(c, X_RAX, X_R13, -16);
        x_jmp(c, f_store);
        tb_bind(c, f_from_int);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov32_rm(c, X_RAX, X_R13, -16);
        x_cvtsi2sd(c, 1, X_RAX);
        x_movq_rx(c, X_RAX, 1);
        tb_bind(c, f_store);
        x_shl64_ri(c, X_RCX, 3);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.double_ptr));
        x_add64_rr(c, X_R9, X_RCX);
        x_mov_mr(c, X_R9, 0, X_RAX);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 48);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
    }

    tb_bind(c, put_i32);
    x_cmp32_ri(c, X_R9, JS_CLASS_INT32_ARRAY);
    x_jcc(c, X_CC_NE, try_ta_put);
    x_cmp32_mi(c, X_R13, -8, JS_TAG_INT);
    x_jcc(c, X_CC_NE, try_ta_put);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, u.typed_array));
    x_test64_rr(c, X_R10, X_R10);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_R10, (int32_t)offsetof(JSTypedArray, track_rab), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R10, X_R10, offsetof(JSTypedArray, buffer));
    x_mov_rm(c, X_R10, X_R10, offsetof(JSObject, u.array_buffer));
    x_test8_mi(c, X_R10, (int32_t)offsetof(JSArrayBuffer, immutable), 0xff);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R13, -16);
    x_shl64_ri(c, X_RCX, 2);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.int32_ptr));
    x_add64_rr(c, X_R9, X_RCX);
    x_mov32_mr(c, X_R9, 0, X_RAX);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_sub64_ri(c, X_R13, 48);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, try_ta_put);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)ta_put);
    x_jmp_reg(c, X_RAX);

    /* H3: Pure-ASM in-capacity `arr[arr.length] = val` append fastpath (0 fn_code bloat)! */
    tb_bind(c, try_append);
    x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
    x_jcc(c, X_CC_E, chk_dict_put);
    x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_cmp32_ri(c, X_R10, 0x7ffffff0);
    x_jcc(c, X_CC_AE, miss_lbl);
    x_cmp32_rm(c, X_R10, X_R8, offsetof(JSObject, u.array.u1.size));
    x_jcc(c, X_CC_AE, grow_app_lbl);
    x_test8_mi(c, X_R8, (int32_t)ext_off, ext_mask);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_R12, (int32_t)sap_off, sap_mask);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, shape));
    x_cmp64_mr(c, X_R12, offsetof(JSContext, array_shape), X_R9);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
    x_cmp32_mi(c, X_R9, 8, JS_TAG_INT);
    x_jcc(c, X_CC_NE, miss_lbl);
    {
        int32_t skip_len_upd = tb_new_label(c);
        x_cmp32_rm(c, X_R10, X_R9, 0);
        x_jcc(c, X_CC_A, miss_lbl);
        x_lea(c, X_RAX, X_R10, 1);
        x_jcc(c, X_CC_NE, skip_len_upd);
        x_mov32_mr(c, X_R9, 0, X_RAX);
        tb_bind(c, skip_len_upd);
        x_mov32_mr(c, X_R8, offsetof(JSObject, u.array.count), X_RAX);
    }
    x_shl64_ri(c, X_R10, 4);
    x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, u.array.u.values));
    x_add64_rr(c, X_R9, X_R10);
    x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
    x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_sub64_ri(c, X_R13, 48);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, chk_dict_put);
    {
        int32_t dp_probe = tb_new_label(c);
        x_test32_rr(c, X_RCX, X_RCX);
        x_jcc(c, X_CC_S, miss_lbl);
        x_test8_mi(c, X_R8, (int32_t)fa_off, fa_mask);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_movzx16_rm(c, X_R9, X_R8, offsetof(JSObject, class_id));
        x_cmp32_ri(c, X_R9, JS_CLASS_ARRAY);
        x_jcc(c, X_CC_E, dp_probe);
        x_cmp32_ri(c, X_R9, JS_CLASS_OBJECT);
        x_jcc(c, X_CC_NE, grow_app_lbl);
        tb_bind(c, dp_probe);
        tc_emit_x64_dict_int_slot_probe(c, 1, grow_app_lbl);
        x_cmp32_mi(c, X_R9, 8, 0);
        x_jcc(c, X_CC_L, grow_app_lbl);
        x_load_jsval(c, X_RAX, X_RDX, X_R13, -16);
        x_store_jsval(c, X_R9, 0, X_RAX, X_RDX);
        x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
        x_sub64_ri(c, X_R13, 48);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_ret(c);
    }

    tb_bind(c, grow_app_lbl);
    x_mov_rr(c, X_RDI, X_R12);
    x_mov_rr(c, X_RSI, X_R13);
    x_sub64_ri(c, X_RSP, 8);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_put_el_fast);
    x_call_c_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_sub64_ri(c, X_R13, 48);
    x_ret(c);

    tb_bind(c, try_non_int_put);
    x_jmp_stub(c, jrt, sk_put);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "put_el_tail_stub");
    tb_free(&buf);
    jrt->put_el_tail_stub = rx;
    return rx;
}

/* 5. Shared Non-Fast-Array Tail Stub for OP_get_length:
 * Inputs: EDX = sp[-1].tag, R12 = ctx, R13 = sp
 * Outputs: EAX = 0 (hit: sp[-1] replaced, old ref decremented), EAX = 1 (miss -> slow) */
static uint8_t *tjit_ensure_get_len_tail_stub(TJitRuntime *jrt)
{
    if (!jrt)
        return NULL;
    if (jrt->get_len_tail_stub)
        return jrt->get_len_tail_stub;
    uint8_t *mget = tjit_ensure_mega_get_stub(jrt);
    if (!mget)
        return NULL;

    TJitBuf buf;
    tb_init(&buf);
    TJitBuf *c = &buf;
    int32_t try_str = tb_new_label(c), try_gl_rope = tb_new_label(c), miss_lbl = tb_new_label(c);

    x_arch_entry(c);
    x_cmp32_ri(c, X_RDX, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, try_str);
    x_mov_rm(c, X_R8, X_R13, -16);
    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    /* Reload R8 from [R13 - 16] after mget (mget preserves R13 and does not touch stack)!
     * Keep RSP -= 8 before call so mget receives RSP % 16 == 8! */
    x_sub64_ri(c, X_RSP, 8);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_mov_ri32(c, X_RCX, JS_ATOM_length);
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)mget);
    x_call_reg(c, X_RAX);
    x_add64_ri(c, X_RSP, 8);
    x_mov_rm(c, X_R8, X_R13, -16);
    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_jcc(c, X_CC_E, miss_lbl);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_store_jsval(c, X_R13, -16, X_RAX, X_RDX);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, try_str);
    x_cmp32_ri(c, X_RDX, JS_TAG_STRING);
    x_jcc(c, X_CC_NE, try_gl_rope);
    x_mov_rm(c, X_R8, X_R13, -16);
    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R8, 0);
    x_and32_ri(c, X_RAX, 0x7FFFFFFF);
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_mov32_mr(c, X_R13, -16, X_RAX);
    x_mov_mi32(c, X_R13, -8, JS_TAG_INT);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, try_gl_rope);
    x_cmp32_ri(c, X_RDX, JS_TAG_STRING_ROPE);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_R8, X_R13, -16);
    x_cmp32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_jcc(c, X_CC_LE, miss_lbl);
    x_mov32_rm(c, X_RAX, X_R8, offsetof(JSStringRope, len));
    x_sub32_mi(c, X_R8, TJIT_RC_OFF, 1);
    x_mov32_mr(c, X_R13, -16, X_RAX);
    x_mov_mi32(c, X_R13, -8, JS_TAG_INT);
    x_xor32_rr(c, X_RAX, X_RAX);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RAX, 1);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&buf);
        return NULL;
    }
    uint8_t *rx = tjit_arena_publish_stub(jrt, &buf, "get_len_tail_stub");
    tb_free(&buf);
    jrt->get_len_tail_stub = rx;
    return rx;
}

static inline int tc_scan_objlit(const uint8_t *bc, uint32_t bc_len, const uint8_t *boundaries,
                                 uint32_t obj_pos, TJitObjLitPlan *out)
{
    return tjit_scan_objlit_ex(bc, bc_len, boundaries, obj_pos, out, NULL);
}

/* TJitStrProtoInfo & tc_classify_str_proto live in tjit_ic_stubs.inc (dual-ISA) */

/* Shared register-clean charCodeAt fast stub:
 * Inputs:  R8 = JSString *str (verified JS_TAG_STRING), ECX = int32_t idx (verified JS_TAG_INT), R12 = JSContext *
 * Clobbers: RAX, RCX, RDX, RSI, RDI, R11 (preserves RBX, R12, R13, R14, R15, R8)
 * Returns: (RAX, EDX) = Int32 char code or Float64 NaN on OOB; EDX = TJIT_MEGA_MISS_TAG on guard/rope miss.
 */
static uint8_t *tjit_ensure_cca_fast_stub(TJitRuntime *jrt)
{
    if (jrt->cca_fast_stub)
        return jrt->cca_fast_stub;
    TJitBuf sb;
    tb_init(&sb);
    x_arch_entry(&sb);
    TJitBuf *c = &sb;
    int32_t miss_lbl = tb_new_label(c);
    int32_t oob_lbl = tb_new_label(c);
    int32_t slice_lbl = tb_new_label(c);
    int32_t indir_lbl = tb_new_label(c);
    int32_t have_ptr_lbl = tb_new_label(c);
    int32_t wide_lbl = tb_new_label(c);
    JSValue qnan = JS_NAN;
    uint64_t nan_u64 = qnan.u.uint64;
    int32_t nan_tag = (int32_t)qnan.tag;

    /* Guard String.prototype.charCodeAt === js_string_charCodeAt via live jrt->cca_* */
    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)jrt);
    x_mov_rm(c, X_RSI, X_R12, offsetof(JSContext, class_proto));
    x_cmp32_mi(c, X_RSI, (int32_t)(JS_CLASS_STRING * sizeof(JSValue) + 8), JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RSI, X_RSI, (int32_t)(JS_CLASS_STRING * sizeof(JSValue)));
    x_mov_rm(c, X_RDX, X_RSI, offsetof(JSObject, shape));
    x_cmp64_mr(c, X_R11, offsetof(TJitRuntime, cca_sproto_sh), X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RDI, X_R11, offsetof(TJitRuntime, cca_prs_off));
    x_add64_rr(c, X_RDX, X_RDI);
    x_mov32_rm(c, X_RAX, X_R11, offsetof(TJitRuntime, cca_atom));
    x_cmp32_rm(c, X_RAX, X_RDX, 4);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RAX, X_RDX, 0);
    x_shr32_ri(c, X_RAX, 26);
    x_and32_ri(c, X_RAX, JS_PROP_TMASK);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RDI, X_R11, offsetof(TJitRuntime, cca_slot));
    x_shl64_ri(c, X_RDI, 4);
    x_mov_rm(c, X_RSI, X_RSI, offsetof(JSObject, prop));
    x_add64_rr(c, X_RSI, X_RDI);
    x_cmp32_mi(c, X_RSI, 8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RDX, X_RSI, 0);
    x_cmp64_mr(c, X_R11, offsetof(TJitRuntime, cca_fn_obj), X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* Bounds check: unsigned ECX < len */
    x_mov32_rm(c, X_RAX, X_R8, 0);
    x_mov32_rr(c, X_RDI, X_RAX);
    x_and32_ri(c, X_RDI, 0x7fffffff);
    x_cmp32_rr(c, X_RCX, X_RDI);
    x_jcc(c, X_CC_AE, oob_lbl);

    /* Resolve backing buffer across NORMAL(0), SLICE(1), INDIRECT(2) */
    x_mov32_rm(c, X_RDX, X_R8, 4);
    x_shr32_ri(c, X_RDX, 28);
    x_and32_ri(c, X_RDX, 3);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_NORMAL);
    x_jcc(c, X_CC_NE, slice_lbl);
    x_lea(c, X_RDI, X_R8, (int32_t)sizeof(JSString));
    x_jmp(c, have_ptr_lbl);

    tb_bind(c, slice_lbl);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_SLICE);
    x_jcc(c, X_CC_NE, indir_lbl);
    x_mov_rm(c, X_RSI, X_R8, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, parent)));
    x_mov32_rm(c, X_RDX, X_R8, (int32_t)(sizeof(JSString) + offsetof(JSStringSlice, start)));
    x_lea(c, X_RDI, X_RSI, (int32_t)sizeof(JSString));
    x_add64_rr(c, X_RDI, X_RDX);
    x_jmp(c, have_ptr_lbl);

    tb_bind(c, indir_lbl);
    x_cmp32_ri(c, X_RDX, JS_STRING_KIND_INDIRECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RDI, X_R8, (int32_t)sizeof(JSString));

    tb_bind(c, have_ptr_lbl);
    x_mov32_rr(c, X_RCX, X_RCX); /* zero-extend 32-bit non-negative idx to 64-bit RCX */
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_S, wide_lbl);
    x_add64_rr(c, X_RDI, X_RCX);
    x_movzx8_rm(c, X_RAX, X_RDI, 0);
    x_mov_ri32(c, X_RDX, JS_TAG_INT);
    x_ret(c);

    tb_bind(c, wide_lbl);
    x_shl64_ri(c, X_RCX, 1);
    x_add64_rr(c, X_RDI, X_RCX);
    x_movzx16_rm(c, X_RAX, X_RDI, 0);
    x_mov_ri32(c, X_RDX, JS_TAG_INT);
    x_ret(c);

    tb_bind(c, oob_lbl);
    x_mov_ri64(c, X_RAX, nan_u64);
    x_mov_ri32(c, X_RDX, nan_tag);
    x_ret(c);

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c) || c->oom) {
        tb_free(c);
        return NULL;
    }
    jrt->cca_fast_stub = tjit_arena_publish_stub(jrt, c, "cca_fast_stub");
    tb_free(c);
    return jrt->cca_fast_stub;
}

static uint8_t *tjit_ensure_arr_pop_push_fast_stub(TJitRuntime *jrt, int is_push)
{
    uint8_t *cached = is_push ? jrt->arr_push1_fast_stub : jrt->arr_pop_fast_stub;
    if (cached)
        return cached;
    TJitBuf sb;
    tb_init(&sb);
    TJitBuf *c = &sb;
    int32_t miss_lbl = tb_new_label(c);

    const TJitBitfieldLayout *_bf = tjit_bf_layout();
    size_t fa_o = _bf->obj_fast_arr_off, ex_o = _bf->obj_ext_off, sap_o = _bf->ctx_sap_off;
    uint8_t fa_m = _bf->obj_fast_arr_mask, ex_m = _bf->obj_ext_mask, sap_m = _bf->ctx_sap_mask;
    JSShapeProperty dp;
    memset(&dp, 0, sizeof(dp));
    dp.flags = JS_PROP_WRITABLE;
    uint32_t wr_mask = 0;
    memcpy(&wr_mask, &dp, 4);

    x_arch_entry(c);
    if (is_push) {
        x_mov_rr(c, X_R9, X_RAX);
        x_mov32_rr(c, X_RCX, X_RDX);
    }
    /* 1. Verify R8 is standard dense extensible JS_CLASS_ARRAY of current realm & std_array_prototype == 1 */
    x_test8_mi(c, X_R12, (int32_t)sap_o, sap_m);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rm(c, X_R10, X_R8, offsetof(JSObject, shape));
    x_cmp64_mr(c, X_R12, offsetof(JSContext, array_shape), X_R10);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
    x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_test8_mi(c, X_R8, (int32_t)fa_o, fa_m);
    x_jcc(c, X_CC_E, miss_lbl);
    x_test8_mi(c, X_R8, (int32_t)ex_o, ex_m);
    x_jcc(c, X_CC_E, miss_lbl);
    /* Verify prs[0] ("length") is still writable on hashed array_shape */
    x_mov32_rm(c, X_RSI, X_R10, offsetof(JSShape, prop_hash_mask));
    x_add32_ri(c, X_RSI, 1);
    x_shl64_ri(c, X_RSI, 2);
    x_add64_rr(c, X_RSI, X_R10);
    x_test32_mi(c, X_RSI, (int32_t)offsetof(JSShape, hash_table), (int32_t)wr_mask);
    x_jcc(c, X_CC_E, miss_lbl);

    /* 2. Verify Array.prototype (R10->proto) shape & live slot value == unmodified push/pop CFunc */
    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)jrt);
    x_mov_rm(c, X_RSI, X_R10, offsetof(JSShape, proto));
    x_test64_rr(c, X_RSI, X_RSI);
    x_jcc(c, X_CC_E, miss_lbl);
    x_mov_rm(c, X_RDX, X_RSI, offsetof(JSObject, shape));
    x_cmp64_mr(c, X_R11, offsetof(TJitRuntime, ap_fast_sh), X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RDI, X_R11,
               is_push ? (int32_t)offsetof(TJitRuntime, ap_push_prs_off)
                       : (int32_t)offsetof(TJitRuntime, ap_pop_prs_off));
    x_add64_rr(c, X_RDX, X_RDI);
    x_mov32_rm(c, X_RAX, X_R11,
               is_push ? (int32_t)offsetof(TJitRuntime, ap_push_atom)
                       : (int32_t)offsetof(TJitRuntime, ap_pop_atom));
    x_cmp32_rm(c, X_RAX, X_RDX, 4);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_test32_mi(c, X_RDX, 0, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov32_rm(c, X_RDI, X_R11,
               is_push ? (int32_t)offsetof(TJitRuntime, ap_push_slot)
                       : (int32_t)offsetof(TJitRuntime, ap_pop_slot));
    x_shl64_ri(c, X_RDI, 4);
    x_mov_rm(c, X_RSI, X_RSI, offsetof(JSObject, prop));
    x_add64_rr(c, X_RSI, X_RDI);
    x_cmp32_mi(c, X_RSI, 8, JS_TAG_OBJECT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_mov_rm(c, X_RDX, X_RSI, 0);
    x_cmp64_mr(c, X_R11,
               is_push ? (int32_t)offsetof(TJitRuntime, ap_push_fn)
                       : (int32_t)offsetof(TJitRuntime, ap_pop_fn),
               X_RDX);
    x_jcc(c, X_CC_NE, miss_lbl);

    /* 3. Verify prop[0] int32 length == u.array.count and execute in-place pop / push1 */
    x_mov32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.count));
    x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, prop));
    x_cmp32_mi(c, X_RDI, (int32_t)offsetof(JSProperty, u.value) + 8, JS_TAG_INT);
    x_jcc(c, X_CC_NE, miss_lbl);
    x_cmp32_rm(c, X_RAX, X_RDI, offsetof(JSProperty, u.value));
    x_jcc(c, X_CC_NE, miss_lbl);

    if (!is_push) {
        x_test32_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_LE, miss_lbl);
        x_sub32_ri(c, X_RAX, 1);
        x_mov32_mr(c, X_R8, offsetof(JSObject, u.array.count), X_RAX);
        x_mov32_mr(c, X_RDI, offsetof(JSProperty, u.value), X_RAX);
        x_shl64_ri(c, X_RAX, 4);
        x_mov_rm(c, X_RSI, X_R8, offsetof(JSObject, u.array.u.values));
        x_add64_rr(c, X_RSI, X_RAX);
        x_load_jsval(c, X_RAX, X_RDX, X_RSI, 0);
        x_ret(c);
    } else {
        int32_t push1_grow = tb_new_label(c), push1_store = tb_new_label(c);
        x_cmp32_ri(c, X_RAX, 0x7FFFFFF0);
        x_jcc(c, X_CC_AE, miss_lbl);
        x_cmp32_rm(c, X_RAX, X_R8, offsetof(JSObject, u.array.u1.size));
        x_jcc(c, X_CC_AE, push1_grow);
        tb_bind(c, push1_store);
        x_dup_if_ref(c, X_R9, X_RCX, TJIT_RC_OFF);
        x_mov32_rr(c, X_RSI, X_RAX);
        x_add32_ri(c, X_RAX, 1);
        x_mov32_mr(c, X_R8, offsetof(JSObject, u.array.count), X_RAX);
        x_mov32_mr(c, X_RDI, offsetof(JSProperty, u.value), X_RAX);
        x_shl64_ri(c, X_RSI, 4);
        x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, u.array.u.values));
        x_add64_rr(c, X_RDI, X_RSI);
        x_store_jsval(c, X_RDI, 0, X_R9, X_RCX);
        x_mov_ri32(c, X_RDX, JS_TAG_INT);
        x_ret(c);

        /* Cold zero-GC capacity expansion preserving pinned XMM4..15 (RSP % 16 == 8 -> sub 232 => 16B aligned) */
        tb_bind(c, push1_grow);
        x_sub64_ri(c, X_RSP, 232);
        x_mov_mr(c, X_RSP, 0, X_R8);
        x_mov_mr(c, X_RSP, 8, X_R9);
        x_mov_mr(c, X_RSP, 16, X_RCX);
        x_mov_mr(c, X_RSP, 24, X_RAX);
        for (int xr_s = 4; xr_s <= 15; xr_s++)
            x_movdqu_mr(c, X_RSP, 32 + (xr_s - 4) * 16, xr_s);
        x_mov_rr(c, X_RDI, X_R12);
        x_mov_rr(c, X_RSI, X_R8);
        x_lea(c, X_RDX, X_RAX, 1);
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_fast_grow_array_no_gc);
        x_call_c_reg(c, X_RAX);
        x_mov32_rr(c, X_RDX, X_RAX);
        for (int xr_s = 4; xr_s <= 15; xr_s++)
            x_movdqu_rm(c, xr_s, X_RSP, 32 + (xr_s - 4) * 16);
        x_mov_rm(c, X_R8, X_RSP, 0);
        x_mov_rm(c, X_R9, X_RSP, 8);
        x_mov_rm(c, X_RCX, X_RSP, 16);
        x_mov_rm(c, X_RAX, X_RSP, 24);
        x_add64_ri(c, X_RSP, 232);
        x_test32_rr(c, X_RDX, X_RDX);
        x_jcc(c, X_CC_NE, miss_lbl);
        x_mov_rm(c, X_RDI, X_R8, offsetof(JSObject, prop));
        x_jmp(c, push1_store);
    }

    tb_bind(c, miss_lbl);
    x_mov_ri32(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_ret(c);

    if (!tb_link(c)) {
        tb_free(&sb);
        return NULL;
    }
    uint8_t *rx =
        tjit_arena_publish_stub(jrt, &sb, is_push ? "arr_push1_fast_stub" : "arr_pop_fast_stub");
    tb_free(&sb);
    if (is_push)
        jrt->arr_push1_fast_stub = rx;
    else
        jrt->arr_pop_fast_stub = rx;
    return rx;
}

static uint8_t *tc_try_prepare_arr_pop_push_stub(JSContext *ctx, TJitRuntime *jrt, uint32_t atom,
                                                 int is_push)
{
    if (!tjit_prepare_arr_pop_push_meta(ctx, jrt, atom, is_push))
        return NULL;
    return tjit_ensure_arr_pop_push_fast_stub(jrt, is_push);
}

static uint8_t *tc_try_prepare_cca_stub(JSContext *ctx, TJitRuntime *jrt, uint32_t atom)
{
    if (!jrt)
        return NULL;
    TJitStrProtoInfo sp;
    tc_classify_str_proto(ctx, atom, &sp);
    if (sp.mode != 1 || !sp.sproto || sp.slot < 0)
        return NULL;
    JSValue fn_val = sp.sproto->prop[sp.slot].u.value;
    if (JS_VALUE_GET_TAG(fn_val) != JS_TAG_OBJECT)
        return NULL;
    JSObject *fn_obj = JS_VALUE_GET_OBJ(fn_val);
    if (!fn_obj || fn_obj->class_id != JS_CLASS_C_FUNCTION ||
        fn_obj->u.cfunc.cproto != JS_CFUNC_generic ||
        fn_obj->u.cfunc.c_function.generic != js_string_charCodeAt)
        return NULL;
    jrt->cca_sproto_sh = sp.sproto_sh;
    jrt->cca_prs_off = sp.prs_off;
    jrt->cca_atom = atom;
    jrt->cca_slot = sp.slot;
    jrt->cca_fn_obj = fn_obj;
    return tjit_ensure_cca_fast_stub(jrt);
}

static void tc_emit_str_proto_guard_load(TJitBuf *c, const TJitStrProtoInfo *sp_info, uint32_t atom,
                                         int32_t fail_lbl)
{
    x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)sp_info->sproto);
    x_mov_rm(c, X_R10, X_R9, offsetof(JSObject, shape));
    x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)sp_info->sproto_sh);
    x_cmp64_rr(c, X_R10, X_RAX);
    x_jcc(c, X_CC_NE, fail_lbl);
    x_cmp32_mi(c, X_R10, (int32_t)sp_info->prs_off + 4, (int32_t)atom);
    x_jcc(c, X_CC_NE, fail_lbl);
    x_mov32_rm(c, X_RAX, X_R10, (int32_t)sp_info->prs_off);
    x_shr32_ri(c, X_RAX, 26);
    x_and32_ri(c, X_RAX, JS_PROP_TMASK);
    x_test32_rr(c, X_RAX, X_RAX);
    x_jcc(c, X_CC_NE, fail_lbl);
    x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
    x_load_jsval(c, X_RAX, X_RDX, X_R9,
                 sp_info->slot * (int32_t)sizeof(JSProperty) +
                     (int32_t)offsetof(JSProperty, u.value));
    x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
}

#ifdef QJS_PROPERTY_IC
/* G4-3: Unified Inline Property-IC Get Fast Path:
 * Supports primary JS_IC_OWN, primary JS_IC_PROTO (incl. cold OP_get_field2 method calls),
 * and warmed 2..4-way secondary OWN/PROTO polymorphic dispatch before falling back to pm_stub!
 * Inputs: R8 = receiver (JSObject*), R10 = receiver->shape, R12 = ctx.
 * Outputs at finish_lbl: RAX:RDX = dup'd JSValue (R8 preserved!). */
static void tc_emit_pic_get_fast_ex(TJitBuf *c, const TJitCompiler *tc, JSContext *ctx,
                                    TJitRuntime *jrt, JSPropertyICSite *site, uint32_t atom,
                                    const uint8_t *after_pc, int is_f2, int32_t finish_lbl,
                                    int32_t miss_lbl, int32_t exc_lbl, uint8_t *pm_stub,
                                    uint8_t spill_xmm3_kind, int32_t miss_spilled_lbl)
{
    int compact_cold = (is_f2 & 2) != 0;
    int t1_hmega_ok = (is_f2 & 16) != 0;
    is_f2 &= 1;
    int32_t poly_lbl = tb_new_label(c);
    size_t exo_off = 0;
    uint8_t exo_mask = 0;
    {
        const TJitBitfieldLayout *_bf = tjit_bf_layout();
        exo_off = _bf->obj_exotic_off;
        exo_mask = _bf->obj_exotic_mask;
    }
    int warmed_own = (site->count >= 1 && !site->megamorphic && site->primary.shape &&
                      site->primary.kind == JS_IC_OWN && site->primary.slot <= 4096u);
    int warmed_proto = (site->count >= 1 && !site->megamorphic && site->primary.shape &&
                        site->primary.kind == JS_IC_PROTO && site->primary.slot <= 4096u);
    int warmed_unset = (site->count >= 1 && !site->megamorphic && site->primary.shape &&
                        site->primary.kind == JS_IC_UNSET);
    int prim_proto = warmed_proto || (!warmed_own && !warmed_unset &&
                                      ((site->primary.shape && site->primary.kind == JS_IC_PROTO) ||
                                       (is_f2 && site->count == 0)));
    int raw_nsec = (!site->megamorphic && site->count >= 2 && site->secondary != NULL)
                       ? (int)(site->count - 1)
                       : 0;
    int nsec = 0;
    int allow_arr_exo = 0;
    if (!__JS_AtomIsTaggedInt((JSAtom)atom)) {
        if (is_f2 || site->count == 0) {
            allow_arr_exo = 1;
        } else {
            JSObject *ap_obj = (ctx->class_proto &&
                                JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_ARRAY]) == JS_TAG_OBJECT)
                                   ? JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_ARRAY])
                                   : NULL;
            JSObject *op_obj =
                (ctx->class_proto &&
                 JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_OBJECT]) == JS_TAG_OBJECT)
                    ? JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT])
                    : NULL;
            if ((ap_obj || op_obj) && !site->megamorphic) {
                if (site->primary.shape && (site->primary.shape == ctx->array_shape ||
                                            (ap_obj && (site->primary.shape->proto == ap_obj ||
                                                        site->primary.holder == ap_obj)) ||
                                            (op_obj && site->primary.holder == op_obj)))
                    allow_arr_exo = 1;
                for (int k = 0; k < raw_nsec && !allow_arr_exo; k++) {
                    if (site->secondary[k].shape &&
                        (site->secondary[k].shape == ctx->array_shape ||
                         (ap_obj && (site->secondary[k].shape->proto == ap_obj ||
                                     site->secondary[k].holder == ap_obj)) ||
                         (op_obj && site->secondary[k].holder == op_obj)))
                        allow_arr_exo = 1;
                }
            }
        }
    }
    int same_slot_own_all = 0;
    int sec_mode = 0;
    int sec_has_unset = 0;
    int sec_has_proto = 0;
    if (raw_nsec > 0 && raw_nsec <= 15 && warmed_own) {
        same_slot_own_all = 1;
        for (int k = 0; k < raw_nsec; k++) {
            if (site->secondary[k].kind != JS_IC_OWN ||
                site->secondary[k].slot != site->primary.slot) {
                same_slot_own_all = 0;
                break;
            }
        }
        if (same_slot_own_all && raw_nsec <= 3) {
            sec_mode = 4;
            nsec = raw_nsec;
        }
    }
    if (sec_mode == 0 && compact_cold && raw_nsec >= 1 && raw_nsec <= 3 &&
        (warmed_own || warmed_unset || warmed_proto)) {
        int ok_h = 1;
        sec_has_unset = warmed_unset ? 1 : 0;
        sec_has_proto = warmed_proto ? 1 : 0;
        for (int k = 0; k < raw_nsec; k++) {
            uint32_t wk = site->secondary[k].kind;
            if (wk == JS_IC_UNSET) {
                sec_has_unset = 1;
            } else if (wk == JS_IC_PROTO && site->secondary[k].slot <= 4096u) {
                sec_has_proto = 1;
            } else if (wk != JS_IC_OWN || site->secondary[k].slot > 4096u) {
                ok_h = 0;
                break;
            }
        }
        if (ok_h) {
            sec_mode = 5;
            nsec = raw_nsec;
        }
    }
    /* P3 + U61-2: Compact ~56B shape-independent O(1) inline homomorphic own-slot load for Tier-2 5..16-way & megamorphic sites!
     * Replaces 180..450B linear 5..15-way secondary shape unrolls AND eliminates L3 mega_cache calls on AST .type/.kind! */
    int hmega_hint = (site->megamorphic && (compact_cold || t1_hmega_ok))
                         ? tjit_ic_has_homo_mega(site, JS_IC_OWN)
                         : 0;
    if ((hmega_hint > 0) ||
        (!site->megamorphic && same_slot_own_all && raw_nsec >= 4 && site->primary.slot < 254u)) {
        uint32_t hslot = (hmega_hint > 0) ? (uint32_t)(hmega_hint - 1) : site->primary.slot;
        int32_t homo_miss = tb_new_label(c);
        x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
        x_jcc(c, X_CC_NE, homo_miss);
        x_cmp32_mi(c, X_R10, offsetof(JSShape, prop_count), (int32_t)hslot);
        x_jcc(c, X_CC_BE, homo_miss);
        x_mov32_rm(c, X_RDX, X_R10, offsetof(JSShape, prop_hash_mask));
        x_shl64_ri(c, X_RDX, 2);
        x_add64_rr(c, X_RDX, X_R10);
        x_mov_rm(c, X_RDX, X_RDX,
                 (int32_t)offsetof(JSShape, hash_table) + 4 + (int32_t)(hslot * 8u));
        x_mov_rr(c, X_RAX, X_RDX);
        x_shr64_ri(c, X_RAX, 32);
        x_cmp32_ri(c, X_RAX, (int32_t)atom);
        x_jcc(c, X_CC_NE, homo_miss);
        x_test32_ri(c, X_RDX, (int32_t)((uint32_t)JS_PROP_TMASK << 26));
        x_jcc(c, X_CC_NE, homo_miss);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, (int32_t)(hslot * 16u));
        x_cmp32_ri(c, X_RDX, JS_TAG_UNINITIALIZED);
        x_jcc(c, X_CC_E, homo_miss);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, finish_lbl);

        tb_bind(c, homo_miss);
        if (spill_xmm3_kind)
            tc_emit_push_vslot_code(c, spill_xmm3_kind, 0, 0, 0, 0);
        x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
        x_mov_ri32(c, X_RCX, (int32_t)atom);
        if (!site->megamorphic)
            x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)after_pc);
        x_call_stub(c, jrt, pm_stub);
        x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
        x_jcc(c, X_CC_E, spill_xmm3_kind ? miss_spilled_lbl : miss_lbl);
        if (!site->megamorphic) {
            x_cmp32_ri(c, X_RDX, TJIT_MEGA_EXC_TAG);
            x_jcc(c, X_CC_E, exc_lbl);
        }
        if (spill_xmm3_kind) {
            x_sub64_ri(c, X_R13, 16);
            tc_emit_reload_xmm3_from_r13(c, spill_xmm3_kind);
        }
        if (tc)
            tc_sc_emit_reload_live_xmm(c, tc);
        x_jmp(c, finish_lbl);
        return;
    }
    if (site->megamorphic) {
        uint8_t *target_st = pm_stub ? pm_stub : tjit_ensure_mega_get_stub(jrt);
        if (target_st) {
            if (spill_xmm3_kind)
                tc_emit_push_vslot_code(c, spill_xmm3_kind, 0, 0, 0, 0);
            if (target_st == pm_stub)
                x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
            x_mov_ri32(c, X_RCX, (int32_t)atom);
            x_call_stub(c, jrt, target_st);
            x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
            x_jcc(c, X_CC_E, spill_xmm3_kind ? miss_spilled_lbl : miss_lbl);
            if (spill_xmm3_kind) {
                x_sub64_ri(c, X_R13, 16);
                tc_emit_reload_xmm3_from_r13(c, spill_xmm3_kind);
            }
            if (tc)
                tc_sc_emit_reload_live_xmm(c, tc);
            x_jmp(c, finish_lbl);
            return;
        }
    }
    int32_t try_sec_lbl = (sec_mode == 4 || sec_mode == 5) ? tb_new_label(c) : poly_lbl;
    int32_t prim_own_hit_lbl = (sec_mode == 4) ? tb_new_label(c) : -1;

    x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
    if (sec_mode == 4)
        x_mov_ri64(c, X_RCX, (uint64_t)site->primary.slot | ((uint64_t)JS_IC_OWN << 32));
    x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.shape), X_R10);
    x_jcc(c, X_CC_NE, try_sec_lbl);
    if (warmed_own) {
        int32_t pdisp = (int32_t)(site->primary.slot * 16u);
        if (sec_mode != 4)
            x_mov_ri64(c, X_RCX, (uint64_t)site->primary.slot | ((uint64_t)JS_IC_OWN << 32));
        x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.slot), X_RCX);
        x_jcc(c, X_CC_NE, poly_lbl);
        if (sec_mode == 4)
            tb_bind(c, prim_own_hit_lbl);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_load_jsval(c, X_RAX, X_RDX, X_R9, pdisp);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, finish_lbl);
    } else if (warmed_unset) {
        x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_UNSET);
        x_jcc(c, X_CC_NE, poly_lbl);
        if (allow_arr_exo) {
            int32_t ex_ok = tb_new_label(c);
            x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
            x_jcc(c, X_CC_E, ex_ok);
            x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_NE, poly_lbl);
            tb_bind(c, ex_ok);
        } else {
            x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
            x_jcc(c, X_CC_NE, poly_lbl);
        }
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
        x_mov_rm(c, X_RAX, X_R9, 0);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, poly_lbl);
        x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.epoch), X_RAX);
        x_jcc(c, X_CC_NE, poly_lbl);
        x_xor32_rr(c, X_RAX, X_RAX);
        x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
        x_jmp(c, finish_lbl);
    } else if (prim_proto) {
        if (warmed_proto) {
            uint64_t sk_imm = (uint64_t)site->primary.slot | ((uint64_t)JS_IC_PROTO << 32);
            x_mov_ri64(c, X_RCX, sk_imm);
            x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.slot), X_RCX);
        } else {
            x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_PROTO);
        }
        x_jcc(c, X_CC_NE, poly_lbl);
        if (allow_arr_exo) {
            int32_t ex_ok = tb_new_label(c);
            x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
            x_jcc(c, X_CC_E, ex_ok);
            x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
            x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
            x_jcc(c, X_CC_NE, poly_lbl);
            tb_bind(c, ex_ok);
        } else {
            x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
            x_jcc(c, X_CC_NE, poly_lbl);
        }
        x_mov_ri64(c, X_R9, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
        x_mov_rm(c, X_RAX, X_R9, 0);
        x_test64_rr(c, X_RAX, X_RAX);
        x_jcc(c, X_CC_E, poly_lbl);
        x_cmp64_mr(c, X_R11, offsetof(JSPropertyICSite, primary.epoch), X_RAX);
        x_jcc(c, X_CC_NE, poly_lbl);
        x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICSite, primary.holder));
        x_test64_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, poly_lbl);
        x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
        if (warmed_proto) {
            x_load_jsval(c, X_RAX, X_RDX, X_R9, (int32_t)(site->primary.slot * 16u));
        } else {
            x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, primary.slot));
            x_shl64_ri(c, X_RCX, 4);
            x_add64_rr(c, X_R9, X_RCX);
            x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        }
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, finish_lbl);
    } else {
        x_cmp32_mi(c, X_R11, offsetof(JSPropertyICSite, primary.kind), JS_IC_OWN);
        x_jcc(c, X_CC_NE, poly_lbl);
        x_mov32_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, primary.slot));
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, finish_lbl);
    }

    if (sec_mode == 4) {
        /* Wave-3 Minimorphic Same-Offset OWN: up to 15 secondary ways sharing prim_own_hit_lbl & R11! */
        int32_t sw4[15];
        for (int k = 0; k < nsec; k++)
            sw4[k] = tb_new_label(c);
        tb_bind(c, try_sec_lbl);
        x_cmp8_mi(c, X_R11, offsetof(JSPropertyICSite, count), (uint8_t)(nsec + 1));
        x_jcc(c, X_CC_B, poly_lbl);
        x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICSite, secondary));
        x_test64_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, poly_lbl);
        for (int k = 0; k < nsec; k++) {
            x_cmp64_mr(c, X_R9,
                       (int32_t)(k * sizeof(JSPropertyICWay) + offsetof(JSPropertyICWay, shape)),
                       X_R10);
            x_jcc(c, X_CC_E, sw4[k]);
        }
        x_jmp(c, poly_lbl);
        for (int k = 0; k < nsec; k++) {
            int32_t woff = (int32_t)(k * sizeof(JSPropertyICWay));
            tb_bind(c, sw4[k]);
            x_cmp64_mr(c, X_R9, woff + (int32_t)offsetof(JSPropertyICWay, slot), X_RCX);
            x_jcc(c, X_CC_E, prim_own_hit_lbl);
            if (k + 1 < nsec)
                x_jmp(c, poly_lbl);
        }
    } else if (sec_mode == 5) {
        /* X4 + U63: Tier-2 2..4-way heterogeneous JS_IC_OWN + JS_IC_UNSET + JS_IC_PROTO inline PIC!
         * Preserves R8, R10, R11 and XMM0..XMM15 across all miss branches to poly_lbl. */
        int32_t sec_way_hit = tb_new_label(c);
        int32_t sw1_lbl = (nsec >= 2) ? tb_new_label(c) : -1;
        int32_t sec_chk_unset = (sec_has_unset || sec_has_proto) ? tb_new_label(c) : poly_lbl;
        tb_bind(c, try_sec_lbl);
        x_movzx8_rm(c, X_RCX, X_R11, offsetof(JSPropertyICSite, count));
        x_cmp32_ri(c, X_RCX, 2);
        x_jcc(c, X_CC_B, poly_lbl);
        x_mov_rm(c, X_R9, X_R11, offsetof(JSPropertyICSite, secondary));
        x_test64_rr(c, X_R9, X_R9);
        x_jcc(c, X_CC_E, poly_lbl);
        x_cmp64_mr(c, X_R9, (int32_t)offsetof(JSPropertyICWay, shape), X_R10);
        x_jcc(c, X_CC_E, sec_way_hit);
        if (nsec >= 2) {
            x_cmp32_ri(c, X_RCX, 3);
            x_jcc(c, X_CC_B, poly_lbl);
            x_cmp64_mr(c, X_R9,
                       (int32_t)(sizeof(JSPropertyICWay) + offsetof(JSPropertyICWay, shape)),
                       X_R10);
            if (nsec == 2) {
                x_jcc(c, X_CC_NE, poly_lbl);
                x_add64_ri(c, X_R9, (int32_t)sizeof(JSPropertyICWay));
            } else {
                x_jcc(c, X_CC_E, sw1_lbl);
                x_cmp32_ri(c, X_RCX, 4);
                x_jcc(c, X_CC_B, poly_lbl);
                x_cmp64_mr(
                    c, X_R9,
                    (int32_t)(2 * sizeof(JSPropertyICWay) + offsetof(JSPropertyICWay, shape)),
                    X_R10);
                x_jcc(c, X_CC_NE, poly_lbl);
                x_add64_ri(c, X_R9, (int32_t)sizeof(JSPropertyICWay));
                tb_bind(c, sw1_lbl);
                x_add64_ri(c, X_R9, (int32_t)sizeof(JSPropertyICWay));
            }
        } else {
            x_jmp(c, poly_lbl);
        }

        tb_bind(c, sec_way_hit);
        x_mov32_rm(c, X_RCX, X_R9, offsetof(JSPropertyICWay, kind));
        x_cmp32_ri(c, X_RCX, JS_IC_OWN);
        x_jcc(c, X_CC_NE, sec_chk_unset);
        x_mov32_rm(c, X_RCX, X_R9, offsetof(JSPropertyICWay, slot));
        x_shl64_ri(c, X_RCX, 4);
        x_mov_rm(c, X_R9, X_R8, offsetof(JSObject, prop));
        x_add64_rr(c, X_R9, X_RCX);
        x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
        x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
        x_jmp(c, finish_lbl);

        if (sec_has_unset || sec_has_proto) {
            int32_t sec_chk_pr = sec_has_proto ? tb_new_label(c) : poly_lbl;
            tb_bind(c, sec_chk_unset);
            if (allow_arr_exo) {
                int32_t s_ex_ok = tb_new_label(c);
                x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
                x_jcc(c, X_CC_E, s_ex_ok);
                x_movzx16_rm(c, X_RAX, X_R8, offsetof(JSObject, class_id));
                x_cmp32_ri(c, X_RAX, JS_CLASS_ARRAY);
                x_jcc(c, X_CC_NE, poly_lbl);
                tb_bind(c, s_ex_ok);
            } else {
                x_test8_mi(c, X_R8, (int32_t)exo_off, exo_mask);
                x_jcc(c, X_CC_NE, poly_lbl);
            }
            x_mov_ri64(c, X_RDX, (uint64_t)(uintptr_t)&ctx->rt->property_ic_epoch);
            x_mov_rm(c, X_RAX, X_RDX, 0);
            x_test64_rr(c, X_RAX, X_RAX);
            x_jcc(c, X_CC_E, poly_lbl);
            x_cmp64_mr(c, X_R9, offsetof(JSPropertyICWay, epoch), X_RAX);
            x_jcc(c, X_CC_NE, poly_lbl);
            if (sec_has_unset) {
                x_cmp32_ri(c, X_RCX, JS_IC_UNSET);
                x_jcc(c, X_CC_NE, sec_chk_pr);
                x_xor32_rr(c, X_RAX, X_RAX);
                x_mov_ri32(c, X_RDX, JS_TAG_UNDEFINED);
                x_jmp(c, finish_lbl);
            }
            if (sec_has_proto) {
                tb_bind(c, sec_chk_pr);
                x_cmp32_ri(c, X_RCX, JS_IC_PROTO);
                x_jcc(c, X_CC_NE, poly_lbl);
                x_mov32_rm(c, X_RCX, X_R9, offsetof(JSPropertyICWay, slot));
                x_shl64_ri(c, X_RCX, 4);
                x_mov_rm(c, X_R9, X_R9, offsetof(JSPropertyICWay, holder));
                x_test64_rr(c, X_R9, X_R9);
                x_jcc(c, X_CC_E, poly_lbl);
                x_mov_rm(c, X_R9, X_R9, offsetof(JSObject, prop));
                x_add64_rr(c, X_R9, X_RCX);
                x_load_jsval(c, X_RAX, X_RDX, X_R9, 0);
                x_dup_if_ref(c, X_RAX, X_RDX, TJIT_RC_OFF);
                x_jmp(c, finish_lbl);
            }
        }
    }

    tb_bind(c, poly_lbl);
    if (spill_xmm3_kind) {
        /* Spill live XMM3 onto [R13] BEFORE pm_stub, then reload R11 (clobbered by TJIT_VS_INT_XMM3)! */
        tc_emit_push_vslot_code(c, spill_xmm3_kind, 0, 0, 0, 0);
        x_mov_ri64(c, X_R11, (uint64_t)(uintptr_t)site);
    }
    x_mov_ri32(c, X_RCX, (int32_t)atom);
    x_mov_ri64(c, X_RSI, (uint64_t)(uintptr_t)after_pc);
    x_call_stub(c, jrt, pm_stub);
    x_cmp32_ri(c, X_RDX, TJIT_MEGA_MISS_TAG);
    x_jcc(c, X_CC_E, spill_xmm3_kind ? miss_spilled_lbl : miss_lbl);
    x_cmp32_ri(c, X_RDX, TJIT_MEGA_EXC_TAG);
    x_jcc(c, X_CC_E, exc_lbl);
    if (spill_xmm3_kind) {
        x_sub64_ri(c, X_R13, 16);
        tc_emit_reload_xmm3_from_r13(c, spill_xmm3_kind);
    }
    if (tc)
        tc_sc_emit_reload_live_xmm(c, tc);
}

static void tc_emit_pic_get_fast(TJitBuf *c, const TJitCompiler *tc, JSContext *ctx,
                                 TJitRuntime *jrt, JSPropertyICSite *site, uint32_t atom,
                                 const uint8_t *after_pc, int is_f2, int32_t finish_lbl,
                                 int32_t miss_lbl, int32_t exc_lbl, uint8_t *pm_stub)
{
    tc_emit_pic_get_fast_ex(c, tc, ctx, jrt, site, atom, after_pc, is_f2, finish_lbl, miss_lbl,
                            exc_lbl, pm_stub, 0, miss_lbl);
}
#endif

typedef struct TJitInlineWay {
    JSFunctionBytecode *cb;
    JSVarRef **cb_vrefs;
    uint8_t cb_uses_this;
    uint8_t nslots; /* <= 12 */
    uint8_t keep_fn_slot;
    uint8_t this_slot;
    uint8_t sro_cnt; /* 0 = scalar return, 1..4 = scalar-replaced object-literal return */
    uint16_t sro_obj_pos;
    uint16_t sro_def_pos[4];
    uint32_t sro_atoms[4];
} TJitInlineWay;

typedef struct TJitInlineSitePlan {
    uint32_t call_pos;
    uint16_t argc;
    uint8_t is_method;
    uint8_t way_cnt; /* 1..4 */
    uint8_t from_vref;
    uint8_t is_iife_elided;
    uint32_t fclosure_pos;
    uint8_t destr_cnt; /* 0 = normal call, 1..4 = caller destructures returned object into locals */
    uint8_t destr_tdz[4];
    uint16_t destr_locs[4];
    uint32_t destr_atoms[4];
    uint32_t destr_resume_pc;
    const void *ctor_cc;
    TJitInlineWay ways[4];
} TJitInlineSitePlan;

static int tjit_slow_inline_get_field2(TJitState *st, JSFunctionBytecode *cb, uint32_t ip,
                                       uint32_t call_sz)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    JSAtom atom = (JSAtom)get_u32(cb->byte_code_buf + ip + 1);
    JSValue pval;
    if (JS_VALUE_GET_TAG(sp[-1]) != JS_TAG_OBJECT &&
        tjit_try_fast_get_prim_proto_prop(ctx, sp[-1], atom, &pval)) {
        *st->sp++ = pval;
        return 0;
    }
    tjit_ensure_leaf_sf_pc(st, call_sz);
#ifdef QJS_PROPERTY_IC
    JSValue val = js_property_ic_get(ctx, cb, cb->byte_code_buf + ip, sp[-1], atom);
#else
    JSValue val = JS_GetProperty(ctx, sp[-1], atom);
#endif
    if (unlikely(JS_IsException(val))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    *st->sp++ = val;
    return 0;
}

static int tjit_slow_inline_call_m1(TJitState *st, uint32_t call_sz)
{
    JSContext *ctx = st->ctx;
    JSValue *sp = st->sp;
    st->sf->cur_pc = st->pc + call_sz;
    JSValue ret = JS_CallFree(ctx, sp[-2], sp[-3], 1, &sp[-1]);
    JS_FreeValue(ctx, sp[-3]);
    JS_FreeValue(ctx, sp[-1]);
    st->sp = sp - 3;
    if (unlikely(JS_IsException(ret))) {
        tjit_capture_backtrace_if_needed(ctx);
        return 1;
    }
    *st->sp++ = ret;
    return 0;
}

/* Emit zero-frame inline pooled boilerplate constructor!
 * Stack at entry: [R13 - (argc+2)*16] = func_obj, [R13 - (argc+1)*16] = new_target, [R13 - argc*16 .. R13) = args.
 * On hit: pops (argc+2) slots, pushes new JSObject onto [R13 - (argc+1)*16] (so R13 -= (argc+1)*16) and jumps to done_lbl!
 * On miss: leaves stack & refcounts 100% untouched and jumps to miss_lbl! */
static int tjit_has_inlineable_ctor_ic(const TJitRuntime *jrt, const TJitCode *old_jc)
{
    if (!jrt || !old_jc || old_jc->ctor_ic_cnt == 0 || !jrt->ctor_pool)
        return 0;
    const TJitCtorCache *cpool = (const TJitCtorCache *)jrt->ctor_pool;
    for (uint32_t ci = 0; ci < old_jc->ctor_ic_cnt; ci++) {
        const TJitCtorCache *cc = &cpool[old_jc->ctor_ic_base + ci];
        if (cc->bp_state == 1 && !cc->bp_has_ext && cc->final_cnt >= 1 &&
            cc->final_shapes[0] != NULL &&
            (cc->bp_complete ||
             (((old_jc->flags & TJIT_FLAG_HAS_LOOP) || old_jc->bytecode_len <= 160u) && cc->bp_cb &&
              cc->bp_cb->byte_code_len <= 112 && !cc->bp_cb->is_derived_class_constructor)))
            return 1;
    }
    return 0;
}

static inline JSObject *tc_get_str_locale_compare_fn(JSContext *ctx, uint32_t atom)
{
    if (!ctx || __JS_AtomIsTaggedInt((JSAtom)atom) ||
        JS_VALUE_GET_TAG(ctx->class_proto[JS_CLASS_STRING]) != JS_TAG_OBJECT)
        return NULL;
    JSObject *sproto = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_STRING]);
    if (!sproto || sproto->class_id != JS_CLASS_STRING)
        return NULL;
    JSProperty *spr = NULL;
    JSShapeProperty *sprs = find_own_property(&spr, sproto, (JSAtom)atom);
    if (!sprs || (sprs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL ||
        JS_VALUE_GET_TAG(spr->u.value) != JS_TAG_OBJECT)
        return NULL;
    JSObject *fn = JS_VALUE_GET_OBJ(spr->u.value);
    if (fn->class_id == JS_CLASS_C_FUNCTION &&
        fn->u.cfunc.c_function.generic == TJIT_CFUNC_LOCALE_COMPARE && fn->u.cfunc.realm == ctx)
        return fn;
    return NULL;
}

/* Non-atom JS_TAG_STRING / JS_TAG_STRING_ROPE fallback for G6-2c O(1) string switch jump table!
 * Uses unaligned-safe memcpy loads on 16-byte buckets [u64 str_ptr, i32 rel_disp, u32 pad] so
 * post-branch-relaxation table offsets never trigger UBSan misaligned struct pointer errors. */
static uintptr_t tjit_switch_str_slow(JSContext *ctx, const JSValue *sp_top,
                                      const uint8_t *htab_raw, uint32_t mask)
{
    JSValue val = sp_top[-1];
    int tag = JS_VALUE_GET_TAG(val);
    if (tag == JS_TAG_STRING) {
        JSString *str = JS_VALUE_GET_STRING(val);
        if (str->kind == JS_STRING_KIND_NORMAL) {
            uint32_t h =
                str->hash
                    ? str->hash
                    : (str->hash = (hash_string(str, JS_ATOM_TYPE_STRING) & JS_ATOM_HASH_MASK));
            uint32_t idx = h & mask;
            for (;;) {
                const uint8_t *bp = htab_raw + ((size_t)idx << 4);
                uint64_t sptr;
                memcpy(&sptr, bp, sizeof(sptr));
                if (!sptr)
                    return 0;
                JSString *cand = (JSString *)(uintptr_t)sptr;
                if (cand->hash == h && cand->len == str->len &&
                    js_string_memcmp(cand, str, str->len) == 0) {
                    int32_t rdisp;
                    memcpy(&rdisp, bp + 8, sizeof(rdisp));
                    return (uintptr_t)(bp + 12 + (intptr_t)rdisp);
                }
                idx = (idx + 1u) & mask;
            }
        }
    } else if (tag != JS_TAG_STRING_ROPE) {
        return 0;
    }
    for (uint32_t i = 0; i <= mask; i++) {
        const uint8_t *bp = htab_raw + ((size_t)i << 4);
        uint64_t sptr;
        memcpy(&sptr, bp, sizeof(sptr));
        if (sptr) {
            JSValue cv = JS_MKPTR(JS_TAG_STRING, (void *)(uintptr_t)sptr);
            if (js_strict_eq(ctx, val, cv)) {
                int32_t rdisp;
                memcpy(&rdisp, bp + 8, sizeof(rdisp));
                return (uintptr_t)(bp + 12 + (intptr_t)rdisp);
            }
        }
    }
    return 0;
}

typedef struct TJitPureArgOp {
    uint8_t kind; /* 0=imm, 1=f64, 2=str_const, 3=this, 4=slot */
    uint8_t base_reg;
    int32_t tag;
    int32_t imm;
    uint64_t u64;
} TJitPureArgOp;
