/* QuickJS-Turbo WASM-JIT Submodule: IR Types, TLS State & Runtime Lifecycle */
/* QuickJS-Turbo WASM32_TURBO Adaptive Dual-Layer WASM-JIT:
 *   - Pass-0 Bytecode Verifier, CFG/Loop-Interval Analyzer, Symbolic Stack
 *     Folder & Borrowed-Local RC Optimizer (`qjs_wjit_compile_ir`)
 *   - Shared C Runtime Slow-Path Helpers (`qjs_wjit_h_*`)
 *   - Layer 1 Zero-Call, Zero-Shadow-Stack 64-bit Register-IR Executor
 *     (`qjs_wjit_exec_l1` + outer helper trampoline `qjs_wjit_run_l1`)
 */

#include "src/wasm/wasi-jit-bridge.h"

enum {
    QJS_WJIT_COLD = 0u,
    QJS_WJIT_DECLINED = 1u,
    QJS_WJIT_L1 = 2u,
    QJS_WJIT_L2 = 3u,
};

enum {
    QJS_WJIT_RET_DONE = 0,
    QJS_WJIT_RET_DEOPT = 1,
    QJS_WJIT_RET_EXC = 2,
    QJS_WJIT_RET_HELPER = 3,
    QJS_WJIT_RET_DEBUG_DEOPT = 4,
};

/* High-bit flags encoded directly in 8-bit register operands (max 120 regs). */
#define QJS_WJIT_REG_MASK 0x7fu
#define QJS_WJIT_REG_BORROW 0x80u /* on s1/s2: borrowed from live local/arg (skip free) */
#define QJS_WJIT_REG_OVERWR 0x80u /* on dst: overwrites live local/arg (free old if RC) */

/* Auxiliary flags stored in top 8 bits of pc_map[ir_idx]. */
#define QJS_WJIT_F_BORROW_S1 0x01u
#define QJS_WJIT_F_BORROW_S2 0x02u
#define QJS_WJIT_F_DST_OLD 0x04u
#define QJS_WJIT_F_METHOD 0x08u
#define QJS_WJIT_F_KEEP_OBJ 0x10u /* OP_get_field2 / OP_get_array_el2 / OP_define_* */
#define QJS_WJIT_F_BACKEDGE 0x20u
#define QJS_WJIT_F_INVERT 0x40u

#define QJS_WJIT_PCMAP_PACK(pc_off_, depth_, flags_)                                               \
    (((uint32_t)(pc_off_) & 0xffffu) | (((uint32_t)(depth_) & 0xffu) << 16) |                      \
     (((uint32_t)(flags_) & 0xffu) << 24))
#define QJS_WJIT_PCMAP_PC(m_) ((m_) & 0xffffu)
#define QJS_WJIT_PCMAP_DEPTH(m_) (((m_) >> 16) & 0xffu)
#define QJS_WJIT_PCMAP_FLAGS(m_) (((m_) >> 24) & 0xffu)

#define QJS_WJIT_MAX_BC_LEN 6144u
#define QJS_WJIT_MAX_REGS 120u
#define QJS_WJIT_MAX_BLOCKS 256u
#define QJS_WJIT_MAX_IR 4096u
#define QJS_WJIT_DEFAULT_HOT 24u

/* Fixed-width 64-bit 3-address Register-IR instruction. */
typedef enum QJSWjitOp {
    WJIT_OP_NOP = 0,
    WJIT_OP_MOV,         /* dst = s1 (move ownership; free old dst if OVERWR) */
    WJIT_OP_MOV_DUP,     /* dst = dup(s1) (free old dst if OVERWR) */
    WJIT_OP_FREE_REG,    /* free(s1) */
    WJIT_OP_CONST_I32,   /* dst = box_int((int32_t)imm) */
    WJIT_OP_CONST_TAG,   /* dst = JS_MKVAL((int32_t)imm, s2_val) */
    WJIT_OP_CONST_CPOOL, /* dst = dup(b->cpool[imm]) */
    WJIT_OP_PUSH_THIS,   /* dst = dup(wf->this_obj) (deopt if sloppy non-obj) */
    WJIT_OP_GET_LOC_CHK, /* dst = dup(s1), TDZ throw if JS_UNINITIALIZED */
    WJIT_OP_PUT_LOC_CHK, /* dst = s1, TDZ throw if old dst == JS_UNINITIALIZED */
    WJIT_OP_GET_VAR_REF, /* dst = dup(*var_refs[imm]->pvalue) (+ TDZ if s2!=0) */
    WJIT_OP_PUT_VAR_REF, /* *var_refs[imm]->pvalue = s1 (or dup if s2&2; + TDZ if s2&1) */
    WJIT_OP_CLOSE_LOC,   /* close_lexical_var(loc=imm) when sf->var_ref_count != 0 */

    /* Arithmetic & bitwise */
    WJIT_OP_ADD,
    WJIT_OP_SUB,
    WJIT_OP_MUL,
    WJIT_OP_DIV,
    WJIT_OP_MOD,
    WJIT_OP_POW,
    WJIT_OP_ADD_I32_WRAP, /* (a + b) | 0 */
    WJIT_OP_SUB_I32_WRAP, /* (a - b) | 0 */
    WJIT_OP_MUL_I32_WRAP, /* (a * b) | 0 (exact <= 2^53) */
    WJIT_OP_SHL,
    WJIT_OP_SAR,
    WJIT_OP_SHR,
    WJIT_OP_AND,
    WJIT_OP_OR,
    WJIT_OP_XOR,
    WJIT_OP_NOT,
    WJIT_OP_NEG,
    WJIT_OP_PLUS,
    WJIT_OP_INC,
    WJIT_OP_DEC,
    WJIT_OP_INC_LOC, /* r[dst] = r[dst] + 1 (fast int32) */
    WJIT_OP_DEC_LOC, /* r[dst] = r[dst] - 1 (fast int32) */

    /* Comparisons & predicates */
    WJIT_OP_LT,
    WJIT_OP_LTE,
    WJIT_OP_GT,
    WJIT_OP_GTE,
    WJIT_OP_EQ,
    WJIT_OP_NEQ,
    WJIT_OP_STRICT_EQ,
    WJIT_OP_STRICT_NEQ,
    WJIT_OP_LNOT,
    WJIT_OP_IS_UNDEF,
    WJIT_OP_IS_NULL,
    WJIT_OP_IS_UNDEF_OR_NULL,
    WJIT_OP_TYPEOF,
    WJIT_OP_TYPEOF_IS_UNDEF,
    WJIT_OP_TYPEOF_IS_FUNC,
    WJIT_OP_IN,
    WJIT_OP_INSTANCEOF,

    /* Object / IC / Global / Array / TypedArray */
    WJIT_OP_GET_GLOBAL,    /* dst = global[atom=imm] (s2: 1=undef_ok) */
    WJIT_OP_PUT_GLOBAL,    /* global[atom=imm] = s1 (s2: 1=init) */
    WJIT_OP_GET_FIELD,     /* dst = s1.<atom=imm> */
    WJIT_OP_GET_FIELD2,    /* dst = s1.<atom=imm> (keeps s1 alive!) */
    WJIT_OP_PUT_FIELD,     /* s1.<atom=imm> = s2 */
    WJIT_OP_DEFINE_FIELD,  /* define s1.<atom=imm> = s2 (keeps s1 alive!) */
    WJIT_OP_GET_ARRAY_EL,  /* dst = s1[s2] */
    WJIT_OP_GET_ARRAY_EL2, /* dst = s1[s2] (keeps s1 alive!) */
    WJIT_OP_PUT_ARRAY_EL,  /* r[dst][s1] = s2 (note: obj reg in dst&0x7f, idx in s1, val in s2!) */
    WJIT_OP_DEF_ARRAY_EL,  /* define r[dst][s1] = s2 (keeps obj alive!) */
    WJIT_OP_GET_LENGTH,    /* dst = s1.length */
    WJIT_OP_NEW_OBJECT,    /* dst = {} */
    WJIT_OP_ARRAY_FROM,    /* dst = [regs[s1 .. s1+imm-1]] */
    WJIT_OP_FCLOSURE,      /* dst = js_closure(cpool[imm]) */
    WJIT_OP_SPECIAL_OBJ,   /* dst = special_object(kind=imm) */
    WJIT_OP_ARGS_LENGTH,   /* dst = elided arguments.length (s1=aloc_reg, imm=packed_aloc) */
    WJIT_OP_ARGS_GET,      /* dst = elided arguments[s1] (s2=aloc_reg, imm=packed_aloc) */
    WJIT_OP_TO_OBJECT,     /* dst = ToObject(s1) */
    WJIT_OP_CHECK_OBJ,     /* check_object(s1) */
    WJIT_OP_TO_PROPKEY,    /* dst = ToPropertyKey(s1) */

    /* Calls */
    WJIT_OP_CALL,      /* dst = call(stack_base=s1, argc=imm&0xffff, is_method=s2) */
    WJIT_OP_CALL_CTOR, /* dst = new(stack_base=s1, argc=imm&0xffff) */
    WJIT_OP_APPLY,     /* dst = apply(stack_base=s1, magic=imm) */

    /* Control flow */
    WJIT_OP_JUMP,      /* ir_pc = imm (poll backedge if F_BACKEDGE) */
    WJIT_OP_BR_FALSE,  /* if (!ToBool(s1)) ir_pc = imm */
    WJIT_OP_BR_TRUE,   /* if (ToBool(s1)) ir_pc = imm */
    WJIT_OP_BR_CMP,    /* cmp_kind = dst (0:< 1:<= 2:> 3:>= 4:=== 5:!== 6:== 7:!=), target=imm */
    WJIT_OP_RET,       /* return s1 */
    WJIT_OP_RET_UNDEF, /* return undefined */
    WJIT_OP_DEOPT,     /* materialize & resume qjs_wasm_hot_loop at bc_pc_off=imm */
    WJIT_OP_DEBUGGER,  /* debugger; statement safepoint (QJS_DEBUGGER) */
} QJSWjitOp;

enum {
    WJIT_CMP_LT = 0,
    WJIT_CMP_LTE = 1,
    WJIT_CMP_GT = 2,
    WJIT_CMP_GTE = 3,
    WJIT_CMP_SEQ = 4,
    WJIT_CMP_SNEQ = 5,
    WJIT_CMP_EQ = 6,
    WJIT_CMP_NEQ = 7,
};

typedef struct QJSWjitInst {
    uint8_t op;
    uint8_t dst;
    uint8_t s1;
    uint8_t s2;
    uint32_t imm;
} QJSWjitInst;
_Static_assert(sizeof(QJSWjitInst) == 8, "64-bit fixed-width QJSWjitInst");

typedef int32_t (*QJSWjitL2Fn)(QJSWasmFrame *wf, uint32_t entry_pc_off);

typedef struct QJSWjitBB {
    uint16_t bc_start;
    uint16_t bc_end;
    uint16_t ir_start;
    uint16_t ir_end;
    int16_t loop_end_bb; /* >= 0 if this BB is a loop header [bb .. loop_end_bb] */
    uint8_t entry_depth;
    uint8_t is_fwd_target;
} QJSWjitBB;

typedef struct QJSWjitFunc {
    JSFunctionBytecode *b;
    QJSWjitInst *ir;
    uint32_t *pc_map;
    QJSWjitBB *bbs;
    uint64_t *imm64_pool;
    uint16_t ir_count;
    uint16_t bb_count;
    uint16_t imm64_count;
    uint8_t arg_count;
    uint8_t var_count;
    uint8_t stack_base;
    uint8_t total_regs;
    uint8_t structured_ok;
    uint8_t has_var_refs;
    uint8_t backedges;
    uint8_t l2_state;          /* 0=eligible, 1=deferred_large_loop, 2=declined_oversize */
    int16_t elide_args_loc;    /* >= 0 if local var `elide_args_loc` is scalar-replaced arguments */
    uint16_t elide_args_end;   /* bc offset right after skipped OP_special_object+OP_put_loc */
    uint8_t elide_args_mapped; /* 1 = mapped arguments, 0 = unmapped/strict arguments */
    uint16_t deopt_count;
    uint32_t l1_work;
    uint32_t l2_promote_work;
    int32_t l2_table_idx; /* > 0 when compiled to Layer 2 funcref */
    uint32_t uid;
} QJSWjitFunc;

typedef struct QJSWasmJitRuntime {
    JSRuntime *rt;
    struct QJSWasmJitRuntime *next;
    QJSWjitFunc **funcs;
    uint16_t *free_slots;
    uint32_t funcs_cap;
    uint32_t funcs_used;
    uint32_t free_count;
    uint8_t *emit_buf;
    uint32_t emit_cap;
    uint8_t has_elided_args_code;
    uint8_t has_deferred_retire;
#ifdef QJS_DEBUGGER
#define QJS_WJIT_DBG_ELIDED_ARGC_CAP 64u
    struct {
        void *sf;
        void *b;
        void *var_buf;
        void *arg_buf;
        int32_t argc;
    } dbg_elided_argc[QJS_WJIT_DBG_ELIDED_ARGC_CAP];
    uint32_t dbg_elided_argc_next;
#endif
} QJSWasmJitRuntime;

static QJS_WASM_TLS QJSWasmJitRuntime *qjs_wjit_rt_head = NULL;
static QJS_WASM_TLS QJSWasmJitRuntime *qjs_wjit_rt_mru = NULL;
static QJS_WASM_TLS uint32_t qjs_wjit_call_depth = 0;
static QJS_WASM_TLS int32_t qjs_wjit_host_compile_cb = 0;
static QJS_WASM_TLS int8_t qjs_wjit_env_mode = -1; /* -1=uninit, 0=off, 1=auto, 2=force_l1 */
static QJS_WASM_TLS uint8_t qjs_wjit_env_layer1 = 0;
static QJS_WASM_TLS uint8_t qjs_wjit_env_explicit_on = 0;
static QJS_WASM_TLS uint8_t qjs_wjit_proc_can_tier = 1u;
static QJS_WASM_TLS uint8_t qjs_wjit_env_need_refresh = 0;
static QJS_WASM_TLS uint16_t qjs_wjit_hot_thresh = QJS_WJIT_DEFAULT_HOT;
static QJS_WASM_TLS uint32_t qjs_wjit_next_uid = 1u;

static QJS_WASM_TLS uint32_t qjs_wjit_stat_l1_compiled = 0;
static QJS_WASM_TLS uint32_t qjs_wjit_stat_l2_compiled = 0;
static QJS_WASM_TLS uint32_t qjs_wjit_stat_declined = 0;
static QJS_WASM_TLS uint32_t qjs_wjit_stat_l1_entries = 0;
static QJS_WASM_TLS uint32_t qjs_wjit_stat_l2_entries = 0;
static QJS_WASM_TLS uint32_t qjs_wjit_stat_osr_entries = 0;
static QJS_WASM_TLS uint32_t qjs_wjit_stat_deopts = 0;

static void qjs_wjit_init_env_slow(void)
{
    qjs_wjit_hot_thresh = QJS_WJIT_DEFAULT_HOT;
    const char *el = getenv("QJS_WASM_JIT_LAYER");
    qjs_wjit_env_layer1 = (el && el[0] == '1') ? 1u : 0u;
    const char *eh = getenv("QJS_WASM_JIT_HOT");
    if (eh && eh[0] >= '0' && eh[0] <= '9') {
        int v = atoi(eh);
        if (v >= 1 && v <= 30000)
            qjs_wjit_hot_thresh = (uint16_t)v;
    }
    const char *e = getenv("QJS_WASM_JIT");
    if (e && (e[0] == '0' || e[0] == 'n' || e[0] == 'N')) {
        qjs_wjit_env_explicit_on = 0u;
        qjs_wjit_env_mode = 0;
        return;
    }
    qjs_wjit_env_explicit_on =
        (qjs_wjit_env_layer1 || (e && (e[0] == '1' || e[0] == 'y' || e[0] == 'Y'))) ? 1u : 0u;
    qjs_wjit_env_mode = qjs_wjit_env_layer1 ? 2 : 1;
}

extern int qjs_turbo_default_jit_disabled(void);

static inline int qjs_wjit_raw_env_mode(void)
{
    if (unlikely(qjs_wjit_env_mode < 0 || qjs_wjit_env_need_refresh)) {
        qjs_wjit_env_need_refresh = 0;
        qjs_wjit_init_env_slow();
    }
    return qjs_wjit_env_mode;
}

static inline int qjs_wjit_mode(void)
{
    int def = qjs_turbo_default_jit_disabled();
    if (def == 1)
        return 0;
    int raw = qjs_wjit_raw_env_mode();
    if (def == 0)
        return qjs_wjit_env_layer1 ? 2 : 1;
    return raw;
}

static inline bool qjs_wjit_is_force_all(void)
{
    const char *e = getenv("QJS_WASM_JIT_ALL");
    return (e != NULL && e[0] == '1');
}

/* Under WASM32_TURBO, `qjs_wasm_hot_loop` outperforms the Layer-1 C register-IR loop when no
 * Layer-2 host compiler is bound (`QJS_WasmJitBindHost`). Stay on Tier-0 in default AUTO mode
 * until a Layer-2 host bridge is bound, unless explicitly forced via QJS_WASM_JIT=1 / LAYER=1 /
 * QJS_TURBO_OPT_JIT_ON (PORTABLE always benefits from Layer-1). */
static inline bool qjs_wjit_allow_standalone_l1(JSRuntime *rt)
{
#ifdef QJS_WASM_PORTABLE_WJIT
    (void)rt;
    return true;
#else
    if (qjs_wjit_host_compile_cb > 0)
        return true;
    if (qjs_wjit_env_explicit_on)
        return true;
    if (rt && rt->jit_policy == 1u)
        return true;
    if (qjs_turbo_default_jit_disabled() == 0)
        return true;
    return false;
#endif
}

static inline QJSWasmJitRuntime *qjs_wjit_find_rt(JSRuntime *rt)
{
    QJSWasmJitRuntime *m = qjs_wjit_rt_mru;
    if (likely(m != NULL && m->rt == rt))
        return m;
    for (m = qjs_wjit_rt_head; m != NULL; m = m->next) {
        if (m->rt == rt) {
            qjs_wjit_rt_mru = m;
            return m;
        }
    }
    return NULL;
}

static QJSWasmJitRuntime *qjs_wjit_ensure_rt(JSRuntime *rt)
{
    QJSWasmJitRuntime *jrt = qjs_wjit_find_rt(rt);
    if (likely(jrt != NULL))
        return jrt;
    jrt = (QJSWasmJitRuntime *)calloc(1, sizeof(*jrt));
    if (!jrt)
        return NULL;
    jrt->rt = rt;
    jrt->next = qjs_wjit_rt_head;
    qjs_wjit_rt_head = jrt;
    qjs_wjit_rt_mru = jrt;
    {
        const char *gcs = getenv("QJS_JIT_GC_STRESS");
        if (gcs && gcs[0] == '1')
            JS_SetGCThreshold(rt, 0);
    }
    return jrt;
}

static inline int qjs_wjit_mode_rt(JSRuntime *rt)
{
    if (unlikely(rt && rt->jit_policy != 0u)) {
        if (rt->jit_policy == 2u)
            return 0;
        (void)qjs_wjit_raw_env_mode();
        return qjs_wjit_env_layer1 ? 2 : 1;
    }
    return qjs_wjit_mode();
}

static inline void qjs_wjit_sync_proc_gate(void)
{
    qjs_wjit_proc_can_tier = (qjs_wjit_mode() != 0 && qjs_wjit_allow_standalone_l1(NULL)) ? 1u : 0u;
}

static inline bool qjs_wjit_fast_gate(JSRuntime *rt)
{
    if (unlikely(rt->jit_policy != 0u))
        return rt->jit_policy == 1u;
    return qjs_wjit_proc_can_tier != 0u;
}

static bool qjs_wjit_sync_entry_gate(JSRuntime *rt)
{
    qjs_wjit_sync_proc_gate();
    return qjs_wjit_fast_gate(rt);
}

int qjs_wjit_is_rt_enabled(JSRuntime *rt)
{
    return ((rt ? qjs_wjit_mode_rt(rt) : qjs_wjit_mode()) != 0 && qjs_wjit_allow_standalone_l1(rt))
               ? 1
               : 0;
}

static inline void qjs_wjit_release_l2_slot(int32_t slot)
{
    if (slot > 0 && qjs_wjit_host_compile_cb > 0) {
        QJSWasmJitHostCompileFn hfn = (QJSWasmJitHostCompileFn)(uintptr_t)qjs_wjit_host_compile_cb;
        hfn(NULL, 0u, (uint32_t)slot);
    }
}

static void qjs_wjit_free_func(JSRuntime *rt, JSFunctionBytecode *b)
{
    if (b->wjit_state < QJS_WJIT_L1) {
        b->wjit_state = QJS_WJIT_COLD;
        b->wjit_slot = 0;
        return;
    }
    QJSWasmJitRuntime *jrt = qjs_wjit_find_rt(rt);
    uint16_t slot = b->wjit_slot;
    b->wjit_state = QJS_WJIT_COLD;
    b->wjit_slot = 0;
    if (!jrt || slot >= jrt->funcs_used)
        return;
    QJSWjitFunc *fn = jrt->funcs[slot];
    if (!fn)
        return;
    jrt->funcs[slot] = NULL;
    if (fn->l2_table_idx > 0)
        qjs_wjit_release_l2_slot(fn->l2_table_idx);
    free(fn);
    if (jrt->free_slots && jrt->free_count < jrt->funcs_cap)
        jrt->free_slots[jrt->free_count++] = slot;
}

static void qjs_wjit_reset_func(JSRuntime *rt, JSFunctionBytecode *b)
{
    if (qjs_wjit_call_depth > 0u && b->wjit_state >= QJS_WJIT_L1) {
        QJSWasmJitRuntime *jrt = qjs_wjit_find_rt(rt);
        uint16_t slot = b->wjit_slot;
        b->wjit_state = QJS_WJIT_COLD;
        b->wjit_slot = 0;
        if (jrt && slot < jrt->funcs_used && jrt->funcs[slot]) {
            jrt->funcs[slot]->b = NULL;
            jrt->has_deferred_retire = 1u;
        }
        return;
    }
    qjs_wjit_free_func(rt, b);
}

static void qjs_wjit_retire_func(JSRuntime *rt, JSFunctionBytecode *b)
{
    if (qjs_wjit_call_depth > 0u && b->wjit_state >= QJS_WJIT_L1) {
        QJSWasmJitRuntime *jrt = qjs_wjit_find_rt(rt);
        uint16_t slot = b->wjit_slot;
        b->wjit_state = QJS_WJIT_DECLINED;
        b->wjit_slot = 0;
        if (jrt && slot < jrt->funcs_used && jrt->funcs[slot]) {
            jrt->funcs[slot]->b = NULL;
            jrt->has_deferred_retire = 1u;
        }
        return;
    }
    qjs_wjit_free_func(rt, b);
    b->wjit_state = QJS_WJIT_DECLINED;
}

static void qjs_wjit_sweep_deferred_retires(QJSWasmJitRuntime *jrt)
{
    if (!jrt || !jrt->has_deferred_retire || qjs_wjit_call_depth > 0u)
        return;
    jrt->has_deferred_retire = 0u;
    for (uint32_t i = 0; i < jrt->funcs_used; i++) {
        QJSWjitFunc *fn = jrt->funcs[i];
        if (fn && fn->b == NULL) {
            jrt->funcs[i] = NULL;
            if (fn->l2_table_idx > 0)
                qjs_wjit_release_l2_slot(fn->l2_table_idx);
            free(fn);
            if (jrt->free_slots && jrt->free_count < jrt->funcs_cap)
                jrt->free_slots[jrt->free_count++] = (uint16_t)i;
        }
    }
}

#include "src/common/jit/tjit_bc_analysis.inc"

static inline bool qjs_wjit_object_proto_has_no_user_accessors(JSContext *ctx)
{
    return tjit_object_proto_has_no_user_accessors(ctx) != 0;
}

void qjs_wjit_invalidate_elided_args(JSContext *ctx, JSObject *p)
{
    if (!ctx || !p)
        return;
    QJSWasmJitRuntime *jrt = qjs_wjit_find_rt(ctx->rt);
    if (!jrt || !jrt->has_elided_args_code)
        return;
    if (p->class_id != JS_CLASS_OBJECT)
        return;
    if (p->shape && p->shape->proto != NULL)
        return;
    bool any_left = false;
    for (uint32_t i = 0; i < jrt->funcs_used; i++) {
        QJSWjitFunc *fn = jrt->funcs[i];
        if (!fn || fn->elide_args_loc < 0 || !fn->b)
            continue;
        JSContext *fctx = fn->b->realm;
        if (fctx && JS_IsObject(fctx->class_proto[JS_CLASS_OBJECT]) &&
            JS_VALUE_GET_OBJ(fctx->class_proto[JS_CLASS_OBJECT]) != p) {
            any_left = true;
            continue;
        }
        qjs_wjit_reset_func(ctx->rt, fn->b);
    }
    if (!any_left)
        jrt->has_elided_args_code = 0u;
}

#ifdef QJS_DEBUGGER
static inline void qjs_wjit_dbg_record_elided_argc(QJSWasmJitRuntime *jrt, JSStackFrame *sf,
                                                   JSFunctionBytecode *b, JSValue *var_buf,
                                                   JSValue *arg_buf, int argc)
{
    if (!jrt || !sf || !b)
        return;
    for (uint32_t i = 0; i < QJS_WJIT_DBG_ELIDED_ARGC_CAP; i++) {
        if (jrt->dbg_elided_argc[i].sf == (void *)sf) {
            jrt->dbg_elided_argc[i].b = (void *)b;
            jrt->dbg_elided_argc[i].var_buf = (void *)var_buf;
            jrt->dbg_elided_argc[i].arg_buf = (void *)arg_buf;
            jrt->dbg_elided_argc[i].argc = (int32_t)argc;
            return;
        }
    }
    uint32_t slot = jrt->dbg_elided_argc_next++ & (QJS_WJIT_DBG_ELIDED_ARGC_CAP - 1u);
    jrt->dbg_elided_argc[slot].sf = (void *)sf;
    jrt->dbg_elided_argc[slot].b = (void *)b;
    jrt->dbg_elided_argc[slot].var_buf = (void *)var_buf;
    jrt->dbg_elided_argc[slot].arg_buf = (void *)arg_buf;
    jrt->dbg_elided_argc[slot].argc = (int32_t)argc;
}

int qjs_wjit_dbg_lookup_elided_argc(JSRuntime *rt, JSStackFrame *sf, JSFunctionBytecode *b,
                                    int *out_argc)
{
    QJSWasmJitRuntime *jrt = qjs_wjit_find_rt(rt);
    if (!jrt || !sf || !b)
        return 0;
    for (uint32_t i = 0; i < QJS_WJIT_DBG_ELIDED_ARGC_CAP; i++) {
        if (jrt->dbg_elided_argc[i].sf == (void *)sf && jrt->dbg_elided_argc[i].b == (void *)b &&
            jrt->dbg_elided_argc[i].var_buf == (void *)sf->var_buf &&
            jrt->dbg_elided_argc[i].arg_buf == (void *)sf->arg_buf) {
            if (out_argc)
                *out_argc = (int)jrt->dbg_elided_argc[i].argc;
            return 1;
        }
    }
    return 0;
}
#endif

static bool qjs_wjit_materialize_elided_args(QJSWasmFrame *wf, const QJSWjitFunc *fn,
                                             uint32_t pc_off)
{
    if (!fn || fn->elide_args_loc < 0 || pc_off < fn->elide_args_end)
        return true;
    int32_t aloc = fn->elide_args_loc;
    JSFunctionBytecode *b = wf->b;
    if (aloc >= b->var_count || !wf->var_buf)
        return true;
    if (JS_VALUE_GET_TAG(wf->var_buf[aloc]) == JS_TAG_OBJECT)
        return true;
    JSValue aobj = fn->elide_args_mapped
                       ? js_build_mapped_arguments(wf->ctx, wf->argc, wf->argv, wf->sf,
                                                   min_int(wf->argc, b->arg_count))
                       : js_build_arguments(wf->ctx, wf->argc, wf->argv);
    if (unlikely(JS_IsException(aobj)))
        return false;
    qjs_wasm_free_fast(wf->ctx, wf->var_buf[aloc]);
    wf->var_buf[aloc] = aobj;
    return true;
}

void qjs_wjit_purge_idle_runtime(JSRuntime *rt);

static void qjs_wjit_free_runtime(JSRuntime *rt)
{
    QJSWasmJitRuntime **pp = &qjs_wjit_rt_head;
    while (*pp) {
        QJSWasmJitRuntime *jrt = *pp;
        if (jrt->rt == rt) {
            *pp = jrt->next;
            if (qjs_wjit_rt_mru == jrt)
                qjs_wjit_rt_mru = qjs_wjit_rt_head;
            for (uint32_t i = 0; i < jrt->funcs_used; i++) {
                QJSWjitFunc *fn = jrt->funcs[i];
                if (fn) {
                    if (fn->l2_table_idx > 0)
                        qjs_wjit_release_l2_slot(fn->l2_table_idx);
                    free(fn);
                }
            }
            free(jrt->funcs);
            free(jrt->free_slots);
            free(jrt->emit_buf);
            free(jrt);
            if (qjs_wjit_rt_head == NULL)
                qjs_wjit_env_need_refresh = 1;
            return;
        }
        pp = &jrt->next;
    }
    if (qjs_wjit_rt_head == NULL)
        qjs_wjit_env_need_refresh = 1;
}

void qjs_wjit_purge_idle_runtime(JSRuntime *rt)
{
    if (!rt || rt->current_stack_frame != NULL)
        return;
    QJSWasmJitRuntime *jrt = qjs_wjit_find_rt(rt);
    if (!jrt)
        return;
    for (uint32_t i = 0; i < jrt->funcs_used; i++) {
        QJSWjitFunc *fn = jrt->funcs[i];
        if (fn && fn->b) {
            fn->b->wjit_state = QJS_WJIT_COLD;
            fn->b->wjit_slot = 0;
        }
    }
    qjs_wjit_free_runtime(rt);
}

/* Opcode tables derived directly from quickjs-opcode.h */
enum {
    WJIT_FMT_OTHER = 0,
    WJIT_FMT_NPOP = 1,
    WJIT_FMT_NPOPX = 2,
    WJIT_FMT_NPOP_U16 = 3,
};

#define WJIT_MAP_FMT_npop WJIT_FMT_NPOP
#define WJIT_MAP_FMT_npopx WJIT_FMT_NPOPX
#define WJIT_MAP_FMT_npop_u16 WJIT_FMT_NPOP_U16
#define WJIT_MAP_FMT_none 0
#define WJIT_MAP_FMT_none_int 0
#define WJIT_MAP_FMT_none_loc 0
#define WJIT_MAP_FMT_none_arg 0
#define WJIT_MAP_FMT_none_var_ref 0
#define WJIT_MAP_FMT_u8 0
#define WJIT_MAP_FMT_i8 0
#define WJIT_MAP_FMT_loc8 0
#define WJIT_MAP_FMT_const8 0
#define WJIT_MAP_FMT_label8 0
#define WJIT_MAP_FMT_u16 0
#define WJIT_MAP_FMT_i16 0
#define WJIT_MAP_FMT_label16 0
#define WJIT_MAP_FMT_loc 0
#define WJIT_MAP_FMT_arg 0
#define WJIT_MAP_FMT_var_ref 0
#define WJIT_MAP_FMT_u32 0
#define WJIT_MAP_FMT_u32x2 0
#define WJIT_MAP_FMT_i32 0
#define WJIT_MAP_FMT_const 0
#define WJIT_MAP_FMT_label 0
#define WJIT_MAP_FMT_atom 0
#define WJIT_MAP_FMT_atom_u8 0
#define WJIT_MAP_FMT_atom_u16 0
#define WJIT_MAP_FMT_atom_label_u8 0
#define WJIT_MAP_FMT_atom_label_u16 0
#define WJIT_MAP_FMT_label_u16 0

#define qjs_wjit_bc_size tjit_op_size
#define qjs_wjit_bc_npop tc_op_npop
#define qjs_wjit_bc_npush tc_op_npush

static const uint8_t qjs_wjit_bc_fmt[256] = {
#define DEF(id, size, n_pop, n_push, f) WJIT_MAP_FMT_##f,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

/* ============================================================================
 * Shared C Runtime Helpers (called by Layer 1 outer driver & Layer 2 Wasm)
 * ============================================================================ */

static int32_t qjs_wjit_compile_l2(QJSWasmJitRuntime *jrt, QJSWjitFunc *fn, bool allow_large);
static int qjs_wjit_run_l1(QJSWasmFrame *wf, QJSWjitFunc *fn, uint32_t entry_pc_off);
