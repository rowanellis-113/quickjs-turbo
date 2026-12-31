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
        qjs_wjit_env_mode = 0;
        return;
    }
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

int qjs_wjit_is_rt_enabled(JSRuntime *rt)
{
    return (rt ? qjs_wjit_mode_rt(rt) : qjs_wjit_mode()) != 0 ? 1 : 0;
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

static inline bool qjs_wjit_object_proto_has_no_user_accessors(JSContext *ctx)
{
    if (unlikely(!ctx || !JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT])))
        return false;
    JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
    if (unlikely(op->is_exotic || !op->shape || op->shape->proto != NULL))
        return false;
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
        return false;
    }
    return true;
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

static __attribute__((unused)) int qjs_wjit_dbg_lookup_elided_argc(JSRuntime *rt, JSStackFrame *sf,
                                                                   JSFunctionBytecode *b,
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

static const uint8_t qjs_wjit_bc_size[256] = {
#define DEF(id, size, n_pop, n_push, f) size,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

static const uint8_t qjs_wjit_bc_npop[256] = {
#define DEF(id, size, n_pop, n_push, f) n_pop,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

static const uint8_t qjs_wjit_bc_npush[256] = {
#define DEF(id, size, n_pop, n_push, f) n_push,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
#undef DEF
#undef def
};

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

static __attribute__((noinline)) int32_t qjs_wjit_h_poll(QJSWasmFrame *wf, uint32_t pc_off)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    int32_t rc = 0;
#ifdef QJS_DEBUGGER
    QJSDebugFrame tmp_df;
    bool pushed_df = false;
    if (unlikely(qjs_debug_session_active(wf->rt))) {
        QJSWasmJitRuntime *djrt = qjs_wjit_find_rt(wf->rt);
        if (djrt && b->wjit_state >= QJS_WJIT_L1 && b->wjit_slot < djrt->funcs_used) {
            const QJSWjitFunc *dfn = djrt->funcs[b->wjit_slot];
            if (dfn && dfn->elide_args_loc >= 0) {
                if (!qjs_wjit_materialize_elided_args(wf, dfn, pc_off & 0x7fffffffu)) {
                    wf->cur_pc = b->byte_code_buf + (pc_off & 0x7fffffffu);
                    return QJS_WJIT_RET_EXC;
                }
            }
        }
    }
    if (unlikely(qjs_debug_session_active(wf->rt)) &&
        qjs_dbg_find_debug_frame(wf->rt, wf->sf) == NULL) {
        uint8_t ro =
            (wf->caller_wf == NULL && wf->arg_allocated_size == 0 && b->arg_count > 0) ? 1u : 0u;
        qjs_debug_push_frame(wf->rt, &tmp_df, wf->sf, b, wf->stack_buf, &wf->cur_sp, &wf->cur_pc,
                             wf->this_obj, ro);
        pushed_df = true;
    }
    if (unlikely((pc_off & 0x80000000u) != 0u)) {
        uint32_t nop_off = pc_off & 0x7fffffffu;
        uint8_t *next_pc = b->byte_code_buf + nop_off + 1u;
        wf->sf->cur_pc = next_pc;
        if (unlikely(qjs_debug_on_fast_debugger_stmt(ctx, wf->sf, b, nop_off) != 0)) {
            wf->cur_pc = next_pc;
            rc = QJS_WJIT_RET_EXC;
        } else if (unlikely(!qjs_wasm_debug_inactive(wf->rt))) {
            rc = QJS_WJIT_RET_DEBUG_DEOPT;
        }
        if (pushed_df)
            qjs_debug_pop_frame(wf->rt, &tmp_df, rc == QJS_WJIT_RET_EXC, false);
        return rc;
    }
#endif
    uint8_t *poll_pc = b->byte_code_buf + pc_off;
    if (poll_pc < b->byte_code_buf + b->byte_code_len)
        poll_pc++;
    wf->sf->cur_pc = poll_pc;
    if (unlikely(js_poll_interrupts(ctx) != 0)) {
        wf->cur_pc = poll_pc;
        rc = QJS_WJIT_RET_EXC;
    } else if (unlikely(!qjs_wasm_debug_inactive(wf->rt))) {
        rc = QJS_WJIT_RET_DEBUG_DEOPT;
    }
#ifdef QJS_DEBUGGER
    if (pushed_df)
        qjs_debug_pop_frame(wf->rt, &tmp_df, rc == QJS_WJIT_RET_EXC, false);
#endif
    return rc;
}

static __attribute__((noinline)) int32_t qjs_wjit_h_close_loc(QJSWasmFrame *wf, uint32_t loc_idx)
{
    if (wf->sf->var_ref_count != 0 && wf->sf->var_refs && wf->b->vardefs)
        close_lexical_var(wf->ctx, wf->b, wf->sf, (int)loc_idx);
    return 0;
}

static __attribute__((noinline)) void qjs_wjit_h_free_slow(QJSWasmFrame *wf, JSValue val)
{
    js_free_value_rt(wf->rt, val);
}

static __attribute__((noinline)) JSValue qjs_wjit_h_binop(QJSWasmFrame *wf, uint32_t pc_off,
                                                          uint32_t op_and_flags, JSValue a,
                                                          JSValue b_val)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    uint32_t js_op = op_and_flags & 0xffu;
    uint32_t flags = (op_and_flags >> 8) & 0xffu;
    wf->sf->cur_pc =
        b->byte_code_buf + (pc_off < (uint32_t)b->byte_code_len ? pc_off + 1u : pc_off);

    if (js_op == OP_add && JS_VALUE_GET_TAG(a) == JS_TAG_STRING &&
        JS_VALUE_GET_TAG(b_val) == JS_TAG_STRING) {
        JSValue lhs = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        JSValue rhs = (flags & QJS_WJIT_F_BORROW_S2) ? qjs_wasm_dup_fast(b_val) : b_val;
        JSValue res = JS_ConcatString(ctx, lhs, rhs);
        return res;
    }

    JSValue tmp[2];
    tmp[0] = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
    tmp[1] = (flags & QJS_WJIT_F_BORROW_S2) ? qjs_wasm_dup_fast(b_val) : b_val;

    switch (js_op) {
    case 0xf1u:
    case 0xf2u:
    case 0xf3u: {
        OPCodeEnum base_op = (js_op == 0xf1u) ? OP_add : (js_op == 0xf2u) ? OP_sub : OP_mul;
        if (base_op == OP_add) {
            if (unlikely(js_add_slow(ctx, tmp + 2) != 0))
                return JS_EXCEPTION;
        } else {
            if (unlikely(js_binary_arith_slow(ctx, tmp + 2, base_op) != 0))
                return JS_EXCEPTION;
        }
        int32_t r32 = 0;
        if (unlikely(JS_ToInt32Free(ctx, &r32, tmp[0]) != 0))
            return JS_EXCEPTION;
        return (JSValue)(uint32_t)r32;
    }
    case OP_add:
        if (unlikely(js_add_slow(ctx, tmp + 2) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_sub:
    case OP_mul:
    case OP_div:
    case OP_mod:
    case OP_pow:
        if (unlikely(js_binary_arith_slow(ctx, tmp + 2, (OPCodeEnum)js_op) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_shl:
    case OP_sar:
    case OP_and:
    case OP_or:
    case OP_xor:
        if (unlikely(js_binary_logic_slow(ctx, tmp + 2, (OPCodeEnum)js_op) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_shr:
        if (unlikely(js_shr_slow(ctx, tmp + 2) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_lt:
    case OP_lte:
    case OP_gt:
    case OP_gte:
        if (unlikely(js_relational_slow(ctx, tmp + 2, (OPCodeEnum)js_op) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_eq:
    case OP_neq:
        if (unlikely(js_eq_slow(ctx, tmp + 2, js_op == OP_neq) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_strict_eq:
    case OP_strict_neq:
        js_strict_eq_slow(ctx, tmp + 2, js_op == OP_strict_neq);
        return tmp[0];
    case OP_in:
        if (unlikely(js_operator_in(ctx, tmp + 2) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    case OP_instanceof:
        if (unlikely(js_operator_instanceof(ctx, tmp + 2) != 0))
            return JS_EXCEPTION;
        return tmp[0];
    default:
        qjs_wasm_free_fast(ctx, tmp[0]);
        qjs_wasm_free_fast(ctx, tmp[1]);
        return JS_ThrowInternalError(ctx, "wjit binop %u", js_op);
    }
}

static __attribute__((noinline)) JSValue qjs_wjit_h_unop(QJSWasmFrame *wf, uint32_t pc_off,
                                                         uint32_t op_and_flags, JSValue a,
                                                         JSValue imm_val)
{
    JSContext *ctx = wf->ctx;
    JSRuntime *rt = wf->rt;
    JSFunctionBytecode *b = wf->b;
    uint32_t wop = op_and_flags & 0xffu;
    uint32_t flags = (op_and_flags >> 8) & 0xffu;
    uint32_t imm = (uint32_t)imm_val;
    wf->sf->cur_pc =
        b->byte_code_buf + (pc_off < (uint32_t)b->byte_code_len ? pc_off + 1u : pc_off);

    switch (wop) {
    case WJIT_OP_NEW_OBJECT:
        return JS_NewObject(ctx);
    case WJIT_OP_FCLOSURE: {
        if (imm >= (uint32_t)b->cpool_count)
            return JS_EXCEPTION;
        return js_closure(ctx, qjs_wasm_dup_fast(b->cpool[imm]), wf->var_refs, wf->sf);
    }
    case WJIT_OP_SPECIAL_OBJ: {
        if (imm == OP_SPECIAL_OBJECT_THIS_FUNC)
            return qjs_wasm_dup_fast(wf->sf->cur_func);
        if (imm == OP_SPECIAL_OBJECT_NEW_TARGET)
            return qjs_wasm_dup_fast(wf->new_target);
        if (imm == OP_SPECIAL_OBJECT_ARGUMENTS)
            return js_build_arguments(ctx, wf->argc, wf->argv);
        if (imm == OP_SPECIAL_OBJECT_HOME_OBJECT) {
            JSObject *ho = JS_VALUE_GET_OBJ(wf->func_obj)->u.func.home_object;
            return ho ? qjs_wasm_dup_fast(JS_MKPTR(JS_TAG_OBJECT, ho)) : JS_UNDEFINED;
        }
        return JS_ThrowInternalError(ctx, "unsupported special_object %u", imm);
    }
    case WJIT_OP_ARGS_LENGTH: {
        if (likely(JS_VALUE_GET_TAG(a) == JS_TAG_OBJECT))
            return JS_GetProperty(ctx, a, JS_ATOM_length);
        return qjs_wasm_box_int(wf->argc);
    }
    case WJIT_OP_ARGS_GET: {
        uint32_t aloc = imm & 0xffffu;
        bool is_mapped = ((imm >> 16) & 1u) != 0;
        bool borrowed = (flags & QJS_WJIT_F_BORROW_S1) != 0;
        bool has_cached = (aloc < (uint32_t)b->var_count && wf->var_buf &&
                           JS_VALUE_GET_TAG(wf->var_buf[aloc]) == JS_TAG_OBJECT);
        if (!has_cached) {
            if (JS_VALUE_GET_TAG(a) == JS_TAG_INT) {
                int32_t k = JS_VALUE_GET_INT(a);
                if ((uint32_t)k < (uint32_t)wf->argc)
                    return qjs_wasm_dup_fast(wf->argv[k]);
            }
            JSAtom atom = JS_ValueToAtom(ctx, a);
            if (!borrowed)
                qjs_wasm_free_fast(ctx, a);
            if (unlikely(atom == JS_ATOM_NULL))
                return JS_EXCEPTION;
            if (likely(qjs_wjit_object_proto_has_no_user_accessors(ctx))) {
                JSValue res = JS_UNDEFINED;
                if (__JS_AtomIsTaggedInt(atom)) {
                    uint32_t k = __JS_AtomToUInt32(atom);
                    if (k < (uint32_t)wf->argc) {
                        res = qjs_wasm_dup_fast(wf->argv[k]);
                        JS_FreeAtom(ctx, atom);
                        return res;
                    }
                } else if (atom == JS_ATOM_length) {
                    JS_FreeAtom(ctx, atom);
                    return qjs_wasm_box_int(wf->argc);
                } else if (atom == JS_ATOM_callee) {
                    JS_FreeAtom(ctx, atom);
                    if (is_mapped)
                        return qjs_wasm_dup_fast(wf->func_obj);
                    return JS_ThrowTypeError(ctx, "invalid property access");
                } else if (atom == JS_ATOM_Symbol_iterator) {
                    JS_FreeAtom(ctx, atom);
                    return qjs_wasm_dup_fast(ctx->array_proto_values);
                }
                JSObject *op = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]);
                JSProperty *pr = NULL;
                JSShapeProperty *prs = find_own_property(&pr, op, atom);
                if (prs) {
                    uint8_t tm = prs->flags & JS_PROP_TMASK;
                    if (tm == JS_PROP_GETSET) {
                        res = pr->u.getset.getter
                                  ? qjs_wasm_dup_fast(ctx->class_proto[JS_CLASS_OBJECT])
                                  : JS_UNDEFINED;
                    } else if (tm == JS_PROP_AUTOINIT) {
                        res = JS_GetProperty(ctx, ctx->class_proto[JS_CLASS_OBJECT], atom);
                        JS_FreeAtom(ctx, atom);
                        return res;
                    } else {
                        res = qjs_wasm_dup_fast(pr->u.value);
                    }
                }
                JS_FreeAtom(ctx, atom);
                return res;
            }
            if (JS_IsObject(ctx->class_proto[JS_CLASS_OBJECT]))
                qjs_wjit_invalidate_elided_args(
                    ctx, JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_OBJECT]));
            JSValue aobj = is_mapped ? js_build_mapped_arguments(ctx, wf->argc, wf->argv, wf->sf,
                                                                 min_int(wf->argc, b->arg_count))
                                     : js_build_arguments(ctx, wf->argc, wf->argv);
            if (unlikely(JS_IsException(aobj))) {
                JS_FreeAtom(ctx, atom);
                return JS_EXCEPTION;
            }
            bool cached = false;
            if (aloc < (uint32_t)b->var_count && wf->var_buf) {
                qjs_wasm_free_fast(ctx, wf->var_buf[aloc]);
                wf->var_buf[aloc] = aobj;
                cached = true;
            }
            JSValue res = JS_GetProperty(ctx, aobj, atom);
            JS_FreeAtom(ctx, atom);
            if (!cached)
                qjs_wasm_free_fast(ctx, aobj);
            return res;
        }
        JSValue aobj = wf->var_buf[aloc];
        JSAtom atom = JS_ValueToAtom(ctx, a);
        if (!borrowed)
            qjs_wasm_free_fast(ctx, a);
        if (unlikely(atom == JS_ATOM_NULL))
            return JS_EXCEPTION;
        JSValue res = JS_GetProperty(ctx, aobj, atom);
        JS_FreeAtom(ctx, atom);
        return res;
    }
    case WJIT_OP_PUT_LOC_CHK:
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        /* fall through */
    case WJIT_OP_GET_LOC_CHK:
        return JS_ThrowReferenceErrorUninitialized(
            ctx, b->vardefs ? b->vardefs[b->arg_count + imm].var_name : JS_ATOM_empty_string);
    case WJIT_OP_PUT_VAR_REF:
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        /* fall through */
    case WJIT_OP_GET_VAR_REF:
        return JS_ThrowReferenceErrorUninitialized(
            ctx, b->closure_var ? b->closure_var[imm].var_name : JS_ATOM_empty_string);
    case WJIT_OP_TYPEOF: {
        JSAtom atom = js_operator_typeof(ctx, a);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        JSAtomStruct *ap = rt->atom_array[atom];
        JS_REF_COUNT(ap)++;
        return JS_MKPTR(JS_TAG_STRING, ap);
    }
    case WJIT_OP_TYPEOF_IS_UNDEF: {
        int res = (js_operator_typeof(ctx, a) == JS_ATOM_undefined);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        return JS_MKVAL(JS_TAG_BOOL, res);
    }
    case WJIT_OP_TYPEOF_IS_FUNC: {
        int res = (js_operator_typeof(ctx, a) == JS_ATOM_function);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        return JS_MKVAL(JS_TAG_BOOL, res);
    }
    case WJIT_OP_LNOT: {
        JSValue v = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        int res = qjs_wasm_to_bool_free(ctx, v);
        return JS_MKVAL(JS_TAG_BOOL, res ? 0 : 1);
    }
    case WJIT_OP_BR_TRUE: {
        JSValue v = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        int res = qjs_wasm_to_bool_free(ctx, v);
        return JS_MKVAL(JS_TAG_BOOL, res ? 1 : 0);
    }
    case WJIT_OP_TO_OBJECT: {
        JSValue v = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        return JS_ToObjectFree(ctx, v);
    }
    case WJIT_OP_CHECK_OBJ: {
        if (unlikely(JS_IsUndefined(a) || JS_IsNull(a))) {
            if (!(flags & QJS_WJIT_F_BORROW_S1))
                qjs_wasm_free_fast(ctx, a);
            return JS_ThrowTypeError(ctx, "cannot convert null or undefined to object");
        }
        return (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
    }
    case WJIT_OP_TO_PROPKEY: {
        uint32_t kt = (uint32_t)JS_VALUE_GET_TAG(a);
        if (kt == JS_TAG_INT || kt == JS_TAG_STRING || kt == JS_TAG_SYMBOL)
            return (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        JSValue res = JS_ToPropertyKey(ctx, a);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        return res;
    }
    case WJIT_OP_NOT: {
        JSValue tmp = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        if (unlikely(js_not_slow(ctx, &tmp + 1) != 0))
            return JS_EXCEPTION;
        return tmp;
    }
    case WJIT_OP_PLUS: {
        JSValue tmp = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        if (imm == OP_post_inc || imm == OP_post_dec)
            return JS_ToNumericFree(ctx, tmp);
        if (unlikely(js_unary_arith_slow(ctx, &tmp + 1, OP_plus) != 0))
            return JS_EXCEPTION;
        return tmp;
    }
    case WJIT_OP_NEG:
    case WJIT_OP_INC:
    case WJIT_OP_DEC: {
        OPCodeEnum jop = (wop == WJIT_OP_NEG) ? OP_neg : (wop == WJIT_OP_INC) ? OP_inc : OP_dec;
        JSValue tmp = (flags & QJS_WJIT_F_BORROW_S1) ? qjs_wasm_dup_fast(a) : a;
        if (unlikely(js_unary_arith_slow(ctx, &tmp + 1, jop) != 0))
            return JS_EXCEPTION;
        return tmp;
    }
    default:
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, a);
        return JS_EXCEPTION;
    }
}

static __attribute__((noinline)) JSValue qjs_wjit_h_get_field(QJSWasmFrame *wf, uint32_t pc_off,
                                                              uint32_t atom, JSValue obj,
                                                              JSValue flags_u64)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    uint32_t flags = (uint32_t)flags_u64;
    if (atom == JS_ATOM_length && !(flags & QJS_WJIT_F_KEEP_OBJ) &&
        b->byte_code_buf[pc_off] == OP_get_length) {
        wf->sf->cur_pc = b->byte_code_buf + pc_off + 1;
        JSValue val = JS_GetProperty(ctx, obj, JS_ATOM_length);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, obj);
        return val;
    }
    JSValue val = qjs_wasm_get_field_miss(ctx, b, wf->sf, b->byte_code_buf + pc_off, obj, atom);
    if (!(flags & (QJS_WJIT_F_BORROW_S1 | QJS_WJIT_F_KEEP_OBJ)))
        qjs_wasm_free_fast(ctx, obj);
    return val;
}

static __attribute__((noinline)) JSValue qjs_wjit_h_put_field(QJSWasmFrame *wf,
                                                              uint32_t pc_and_flags, uint32_t atom,
                                                              JSValue obj, JSValue val)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    uint32_t pc_off = pc_and_flags & 0xffffu;
    uint32_t flags = (pc_and_flags >> 16) & 0xffu;
    int ret;
    if (flags & QJS_WJIT_F_KEEP_OBJ) {
        ret = qjs_wasm_define_field_miss(ctx, b, wf->sf, b->byte_code_buf + pc_off, obj, atom, val);
    } else {
        ret = qjs_wasm_put_field_miss(ctx, b, wf->sf, b->byte_code_buf + pc_off, obj, atom, val);
        if (!(flags & QJS_WJIT_F_BORROW_S1))
            qjs_wasm_free_fast(ctx, obj);
    }
    return (ret < 0) ? JS_EXCEPTION : JS_UNDEFINED;
}

static __attribute__((noinline)) JSValue qjs_wjit_h_array_get(QJSWasmFrame *wf, uint32_t pc_off,
                                                              uint32_t flags, JSValue obj,
                                                              JSValue idx_val)
{
    JSContext *ctx = wf->ctx;
    wf->sf->cur_pc = wf->b->byte_code_buf + pc_off + 1;
    JSValue iv = (flags & QJS_WJIT_F_BORROW_S2) ? qjs_wasm_dup_fast(idx_val) : idx_val;
    JSValue val = JS_GetPropertyValue(ctx, obj, iv);
    if (!(flags & (QJS_WJIT_F_BORROW_S1 | QJS_WJIT_F_KEEP_OBJ)))
        qjs_wasm_free_fast(ctx, obj);
    return val;
}

static __attribute__((noinline)) int32_t qjs_wjit_h_array_put(QJSWasmFrame *wf, uint32_t pc_off,
                                                              uint32_t flags, JSValue obj,
                                                              JSValue idx_val, JSValue val)
{
    JSContext *ctx = wf->ctx;
    wf->sf->cur_pc = wf->b->byte_code_buf + pc_off + 1;
    if (flags & QJS_WJIT_F_KEEP_OBJ) {
        JSValue iv = qjs_wasm_dup_fast(idx_val);
        int ret = JS_DefinePropertyValueValue(ctx, obj, iv, val, JS_PROP_C_W_E | JS_PROP_THROW);
        if (!(flags & QJS_WJIT_F_BORROW_S2))
            qjs_wasm_free_fast(ctx, idx_val);
#ifdef QJS_HAS_DYN_TRANS_SHAPE_CACHE
        if (ret >= 0 && JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT &&
            JS_VALUE_GET_OBJ(obj)->class_id == JS_CLASS_OBJECT)
            qjs_retain_dyn_trans_shape(ctx, JS_VALUE_GET_OBJ(obj)->shape);
#endif
        return (ret < 0) ? -1 : 0;
    }
    JSValue iv = (flags & QJS_WJIT_F_BORROW_S2) ? qjs_wasm_dup_fast(idx_val) : idx_val;
    int ret = JS_SetPropertyValue(ctx, obj, iv, val, JS_PROP_THROW_STRICT);
    if (!(flags & QJS_WJIT_F_BORROW_S1))
        qjs_wasm_free_fast(ctx, obj);
    return (ret < 0) ? -1 : 0;
}

static __attribute__((noinline)) JSValue qjs_wjit_h_global_op(QJSWasmFrame *wf, uint32_t pc_off,
                                                              uint32_t op_and_flags,
                                                              JSValue atom_u64, JSValue val)
{
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    JSAtom atom = (JSAtom)atom_u64;
    uint32_t wop = op_and_flags & 0xffu;
    uint32_t sub = (op_and_flags >> 8) & 0xffu;
    const uint8_t *op_pc = b->byte_code_buf + pc_off;
    wf->sf->cur_pc = (uint8_t *)(op_pc + 5);

    if (wop == WJIT_OP_GET_GLOBAL) {
#ifdef QJS_PROPERTY_IC
        return js_global_binding_cell_get(ctx, b, op_pc + 1, atom, sub == 0);
#else
        return JS_GetGlobalVar(ctx, atom, sub == 0);
#endif
    }
    /* WJIT_OP_PUT_GLOBAL: consumes `val` (or dups if borrowed) */
    JSValue v_owned = (op_and_flags & (QJS_WJIT_F_BORROW_S1 << 16)) ? qjs_wasm_dup_fast(val) : val;
    int r = JS_SetGlobalVar(ctx, atom, v_owned, (int)sub);
    return (r < 0) ? JS_EXCEPTION : JS_UNDEFINED;
}

/* Execute a single JS/C function call, constructor call, apply, or array_from.
 * `base_ptr` points to contiguous owned JSValues `[ (this_obj,) fn, arg0..arg_{argc-1} ]`
 * in either Layer 1's `regs[]` or Layer 2's `wf->stack_buf[]`.
 * On success: frees all `total_slots` in `base_ptr` and returns owned `ret_val`.
 * On exception: leaves `base_ptr[0..total_slots-1]` intact so exception unwinding frees them
 * once (except `OP_array_from` where `JS_NewArrayFrom` already freed `base_ptr[0..argc-1]`,
 * in which case `base_ptr` slots are cleared to `JS_UNDEFINED`!).
 */
static __attribute__((noinline)) int qjs_wjit_enter(QJSWasmFrame *wf, uint32_t entry_pc_off);

static __attribute__((noinline)) JSValue qjs_wjit_h_call(QJSWasmFrame *wf, uint32_t pc_off,
                                                         uint32_t desc, JSValue base_ptr_u64,
                                                         JSValue extra_u64)
{
    (void)extra_u64;
    JSRuntime *rt = wf->rt;
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    JSValue *slots = (JSValue *)(uintptr_t)(uint32_t)base_ptr_u64;
    uint32_t kind = desc & 0xffu;
    uint32_t call_argc = (desc >> 8) & 0xffffu;
    uint32_t resume_len = (desc >> 24) & 0xffu;
    wf->sf->cur_pc = b->byte_code_buf + pc_off + resume_len;

    if (kind == WJIT_OP_ARRAY_FROM) {
        JSValue arr = JS_NewArrayFrom(ctx, (int)call_argc, slots);
        /* JS_NewArrayFrom always takes ownership of slots[0..call_argc-1]. */
        for (uint32_t i = 0; i < call_argc; i++)
            slots[i] = JS_UNDEFINED;
        return arr;
    }

    if (kind == WJIT_OP_CALL_CTOR) {
        JSValue *cargv = slots + 2;
        JSValue rv = JS_CallConstructorInternal(ctx, slots[0], slots[1], (int)call_argc,
                                                call_argc ? vc(cargv) : NULL, 0);
        if (unlikely(JS_IsException(rv)))
            return JS_EXCEPTION;
        uint32_t tot = call_argc + 2u;
        for (uint32_t i = 0; i < tot; i++)
            qjs_wasm_free_fast(ctx, slots[i]);
        return rv;
    }

    if (kind == WJIT_OP_APPLY) {
        /* slots[0] = func, slots[1] = this_arg, slots[2] = array_arg, call_argc = magic */
        JSValue rv = js_function_apply(ctx, slots[0], 2, vc(slots + 1), (int)call_argc);
        if (unlikely(JS_IsException(rv)))
            return JS_EXCEPTION;
        qjs_wasm_free_fast(ctx, slots[0]);
        qjs_wasm_free_fast(ctx, slots[1]);
        qjs_wasm_free_fast(ctx, slots[2]);
        return rv;
    }

    /* WJIT_OP_CALL (normal or method) */
    bool is_method = (desc & 0x80u) != 0;
    JSValue call_this = is_method ? slots[0] : JS_UNDEFINED;
    JSValue fn = is_method ? slots[1] : slots[0];
    JSValue *cargv = slots + (is_method ? 2u : 1u);
    uint32_t free_count = call_argc + (is_method ? 2u : 1u);
    JSValue rv;

    if (likely(JS_VALUE_GET_TAG(fn) == JS_TAG_OBJECT)) {
        JSObject *p = JS_VALUE_GET_OBJ(fn);
        uint32_t cid = p->class_id;
        if (cid == JS_CLASS_C_FUNCTION && likely(ctx->interrupt_counter > 1)) {
            if (p->u.cfunc.cproto == JS_CFUNC_generic &&
                p->u.cfunc.c_function.generic == js_function_call &&
                JS_VALUE_GET_TAG(call_this) == JS_TAG_OBJECT && qjs_wasm_debug_inactive(rt)) {
                JSObject *tp = JS_VALUE_GET_OBJ(call_this);
                if (likely(tp->class_id == JS_CLASS_BYTECODE_FUNCTION)) {
                    JSFunctionBytecode *tcb = tp->u.func.function_bytecode;
                    if (likely(tcb->func_kind == JS_FUNC_NORMAL)) {
                        fn = call_this;
                        p = tp;
                        cid = JS_CLASS_BYTECODE_FUNCTION;
                        if (call_argc > 0) {
                            call_this = cargv[0];
                            cargv++;
                            call_argc--;
                        } else {
                            call_this = JS_UNDEFINED;
                        }
                        goto wjit_call_bc_fn;
                    }
                }
            }
            ctx->interrupt_counter--;
            rv = js_call_c_function(ctx, fn, call_this, (int)call_argc,
                                    call_argc ? vc(cargv) : NULL, 0);
            goto finish_call;
        }
        if (likely(cid == JS_CLASS_BYTECODE_FUNCTION)) {
        wjit_call_bc_fn:;
            JSFunctionBytecode *cb = p->u.func.function_bytecode;
            if (unlikely(!cb->byte_code_buf && cb->lazy_state)) {
                if (unlikely(qjs_lazy_materialize_func(ctx, cb) < 0))
                    return JS_EXCEPTION;
            }
            if (likely(cb->func_kind == JS_FUNC_NORMAL && cb->byte_code_buf != NULL &&
                       ctx->interrupt_counter > 1 && qjs_wasm_debug_inactive(rt)
#ifdef QJS_DEBUGGER
                       && !qjs_debug_session_active(rt)
#endif
                           )) {
                if (unlikely(qjs_wasm_arena_ptr == NULL))
                    qjs_wasm_arena_ptr = qjs_wasm_arena_buf;
#ifdef QJS_DEBUGGER
                int arg_alloc =
                    ((int)call_argc < cb->arg_count || unlikely(qjs_debug_session_active(rt)))
                        ? max_int((int)call_argc, cb->arg_count)
                        : 0;
#else
                int arg_alloc = ((int)call_argc < cb->arg_count) ? cb->arg_count : 0;
#endif
                size_t wf_b = (sizeof(QJSWasmFrame) + 7u) & ~7u;
                size_t sf_b = (sizeof(JSStackFrame) + 7u) & ~7u;
                size_t vl_b =
                    sizeof(JSValue) * (size_t)(arg_alloc + cb->var_count + cb->stack_size);
                size_t rf_b = ((sizeof(JSVarRef *) * (size_t)cb->var_ref_count) + 7u) & ~7u;
                size_t tot = wf_b + sf_b + vl_b + rf_b;
                uint8_t *mark = qjs_wasm_arena_ptr;
                size_t arena_used = (size_t)(mark - qjs_wasm_arena_buf) + tot;
                if (unlikely(js_check_stack_overflow(rt, 4096) ||
                             (rt->stack_size != 0 && arena_used > rt->stack_size))) {
                    return JS_ThrowStackOverflow(ctx);
                }
                if (likely(tot <= (size_t)((qjs_wasm_arena_buf + QJS_WASM_ARENA_BYTES) - mark))) {
                    ctx->interrupt_counter--;
                    qjs_wasm_arena_ptr = mark + tot;
                    QJSWasmFrame *cwf = (QJSWasmFrame *)mark;
                    JSStackFrame *csf = (JSStackFrame *)(mark + wf_b);
                    JSValue *lbuf = (JSValue *)(mark + wf_b + sf_b);
                    JSValue *abuf = cargv;
                    if (unlikely(arg_alloc != 0)) {
                        int k;
                        abuf = lbuf;
                        for (k = 0; k < (int)call_argc; k++)
                            abuf[k] = qjs_wasm_dup_fast(cargv[k]);
                        for (; k < arg_alloc; k++)
                            abuf[k] = JS_UNDEFINED;
                    }
                    JSValue *vbuf = lbuf + arg_alloc;
                    for (int k = 0; k < cb->var_count; k++)
                        vbuf[k] = JS_UNDEFINED;
                    JSValue *sbuf = vbuf + cb->var_count;
                    JSVarRef **vrefs = (JSVarRef **)(sbuf + cb->stack_size);
                    for (int k = 0; k < cb->var_ref_count; k++)
                        vrefs[k] = NULL;

                    csf->prev_frame = rt->current_stack_frame;
                    csf->cur_func = unsafe_unconst(fn);
                    csf->arg_buf = abuf;
                    csf->var_buf = vbuf;
                    csf->var_refs = vrefs;
                    csf->cur_pc = NULL;
                    csf->cur_sp = NULL;
                    csf->cur_gc_obj = NULL;
                    csf->arg_count = arg_alloc ? arg_alloc : (int)call_argc;
                    csf->var_ref_count = cb->var_ref_count;
                    csf->is_strict_mode = cb->is_strict_mode;
                    csf->is_constructor = 0;
                    rt->current_stack_frame = csf;

                    cwf->rt = rt;
                    cwf->ctx = cb->realm;
                    cwf->caller_ctx = ctx;
                    cwf->b = cb;
                    cwf->sf = csf;
                    cwf->local_buf = lbuf;
                    cwf->stack_buf = sbuf;
                    cwf->var_buf = vbuf;
                    cwf->arg_buf = abuf;
                    cwf->var_refs = p->u.func.var_refs;
                    cwf->argv = call_argc ? vc(cargv) : NULL;
                    cwf->func_obj = fn;
                    cwf->this_obj = call_this;
                    cwf->new_target = JS_UNDEFINED;
                    cwf->ret_val = JS_UNDEFINED;
                    cwf->argc = (int)call_argc;
                    cwf->flags = 0;
                    cwf->arg_allocated_size = arg_alloc;
                    cwf->cur_pc = cb->byte_code_buf;
                    cwf->cur_sp = sbuf;
                    cwf->caller_wf = NULL;
                    cwf->caller_pc = NULL;
                    cwf->caller_sp = NULL;
                    cwf->arena_mark = NULL;
                    cwf->caller_free_count = 0;
                    cwf->caller_is_tail = 0;

                    if (cb->wjit_state >= QJS_WJIT_L1) {
                        int wrc = qjs_wjit_enter(cwf, 0);
                        if (likely(wrc == QJS_WJIT_RET_DONE)) {
                            rv = cwf->ret_val;
                            if (unlikely(csf->var_ref_count != 0))
                                close_var_refs(rt, csf);
                            for (JSValue *pval = cwf->local_buf; pval < cwf->cur_sp; pval++)
                                qjs_wasm_free_fast(cwf->ctx, *pval);
                            rt->current_stack_frame = csf->prev_frame;
                            qjs_wasm_arena_ptr = mark;
                            goto finish_call;
                        }
                        if (wrc >= 0) {
                            if (unlikely(wrc == QJS_WJIT_RET_EXC)) {
                                int erc = qjs_wasm_cold_exception(cwf);
                                if (erc == QJS_WASM_STEP_RETURN) {
                                    rv = qjs_wasm_next_wf->ret_val;
                                    qjs_wasm_arena_ptr = mark;
                                    goto finish_call;
                                }
                                cwf = qjs_wasm_next_wf;
                            }
                            for (;;) {
                                JSValue hret = qjs_wasm_hot_loop(cwf);
                                if (likely(hret != JS_UNINITIALIZED)) {
                                    rv = hret;
                                    break;
                                }
                                cwf = qjs_wasm_next_wf;
                            }
                            qjs_wasm_arena_ptr = mark;
                            goto finish_call;
                        }
                    }
                    rv = qjs_wasm_run_loop(cwf);
                    qjs_wasm_arena_ptr = mark;
                    goto finish_call;
                }
            }
        }
    }

#ifdef QJS_DEBUGGER
    if (unlikely(qjs_debug_session_active(rt)) && qjs_dbg_find_debug_frame(rt, wf->sf) == NULL) {
        QJSDebugFrame _cdf;
        uint8_t _ro =
            (wf->caller_wf == NULL && wf->arg_allocated_size == 0 && b->arg_count > 0) ? 1u : 0u;
        qjs_debug_push_frame(rt, &_cdf, wf->sf, b, wf->stack_buf, &wf->cur_sp, &wf->cur_pc,
                             wf->this_obj, _ro);
        rv = JS_CallInternal(ctx, fn, call_this, JS_UNDEFINED, (int)call_argc,
                             call_argc ? vc(cargv) : NULL, 0);
        qjs_debug_pop_frame(rt, &_cdf, JS_IsException(rv), false);
    } else
#endif
    {
        rv = JS_CallInternal(ctx, fn, call_this, JS_UNDEFINED, (int)call_argc,
                             call_argc ? vc(cargv) : NULL, 0);
    }

finish_call:
    if (unlikely(JS_IsException(rv)))
        return JS_EXCEPTION;
    for (uint32_t i = 0; i < free_count; i++)
        qjs_wasm_free_fast(ctx, slots[i]);
    return rv;
}

/* ============================================================================
 * Pass-0: Bytecode Verifier, CFG / Loop-Tree Builder & Symbolic Stack Folder
 * ============================================================================ */

typedef struct QJSWjitSymSlot {
    uint8_t reg;
    uint8_t is_borrowed;
} QJSWjitSymSlot;

typedef struct QJSWjitBuildCtx {
    JSFunctionBytecode *b;
    const uint8_t *bc;
    uint32_t bc_len;
    uint8_t arg_count;
    uint8_t var_count;
    uint8_t stack_base;
    uint8_t total_regs;
    uint8_t has_var_refs;
    int16_t elide_args_loc;
    uint16_t elide_args_start;
    uint16_t elide_args_end;
    uint8_t elide_args_mapped;

    int16_t pc_to_bb[QJS_WJIT_MAX_BC_LEN + 1];
    int16_t pc_depth[QJS_WJIT_MAX_BC_LEN + 1];
    QJSWjitBB bbs[QJS_WJIT_MAX_BLOCKS];
    uint16_t bb_count;

    QJSWjitInst ir[QJS_WJIT_MAX_IR];
    uint32_t pc_map[QJS_WJIT_MAX_IR];
    uint16_t
        bb_jump_fix[QJS_WJIT_MAX_IR]; /* 1-based target BB index + 1 if imm needs BB->ir_start */
    uint16_t ir_count;

    uint64_t imm64_pool[256];
    uint16_t imm64_count;

    uint8_t is_leader[QJS_WJIT_MAX_BC_LEN + 1];
    uint8_t is_insn_start[QJS_WJIT_MAX_BC_LEN + 1];
    QJSWjitSymSlot vstack[QJS_WJIT_MAX_REGS];
    uint8_t cur_sp;
    bool overflow;
} QJSWjitBuildCtx;

static void qjs_wjit_flush_vstack_prefix(QJSWjitBuildCtx *cc, uint8_t limit, uint32_t pc_off);

static inline bool qjs_wjit_emit_inst(QJSWjitBuildCtx *cc, uint8_t op, uint8_t dst, uint8_t s1,
                                      uint8_t s2, uint32_t imm, uint32_t pc_off, uint8_t depth,
                                      uint8_t flags, uint16_t target_bb_plus1)
{
    if (depth > 0 && op != WJIT_OP_NOP && op != WJIT_OP_MOV && op != WJIT_OP_MOV_DUP &&
        op != WJIT_OP_FREE_REG && op != WJIT_OP_CONST_I32 && op != WJIT_OP_CONST_TAG &&
        op != WJIT_OP_CONST_CPOOL) {
        uint8_t lim = depth < cc->cur_sp ? depth : cc->cur_sp;
        qjs_wjit_flush_vstack_prefix(cc, lim, pc_off);
    }
    if (unlikely(cc->ir_count >= QJS_WJIT_MAX_IR)) {
        cc->overflow = true;
        return false;
    }
    uint16_t idx = cc->ir_count++;
    cc->ir[idx].op = op;
    cc->ir[idx].dst = dst;
    cc->ir[idx].s1 = s1;
    cc->ir[idx].s2 = s2;
    cc->ir[idx].imm = imm;
    cc->pc_map[idx] = QJS_WJIT_PCMAP_PACK(pc_off, depth, flags);
    cc->bb_jump_fix[idx] = target_bb_plus1;
    return true;
}

static uint16_t qjs_wjit_intern_imm64(QJSWjitBuildCtx *cc, uint64_t val)
{
    for (uint16_t i = 0; i < cc->imm64_count; i++) {
        if (cc->imm64_pool[i] == val)
            return i;
    }
    if (cc->imm64_count >= 256u) {
        cc->overflow = true;
        return 0;
    }
    uint16_t idx = cc->imm64_count++;
    cc->imm64_pool[idx] = val;
    return idx;
}

/* Materialize any deferred borrowed reference to `target_reg` currently sitting
 * on the symbolic stack BEFORE `target_reg` is mutated. */
static void qjs_wjit_spill_aliases(QJSWjitBuildCtx *cc, uint8_t target_reg, uint32_t pc_off)
{
    for (uint8_t k = 0; k < cc->cur_sp; k++) {
        if (cc->vstack[k].reg == target_reg) {
            uint8_t sreg = cc->stack_base + k;
            if (cc->vstack[k].is_borrowed) {
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, sreg, target_reg, 0, 0, pc_off, k, 0, 0);
            } else if (sreg != target_reg) {
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, target_reg, 0, 0, pc_off, k, 0, 0);
            }
            cc->vstack[k].reg = sreg;
            cc->vstack[k].is_borrowed = 0;
        }
    }
}

/* Canonicalize all live symbolic stack slots `0 .. cur_sp-1` into owned stack
 * registers `REG_STACK(0) .. REG_STACK(cur_sp-1)` (used before basic-block
 * exits, calls, and deopts). */
static void qjs_wjit_flush_vstack_prefix(QJSWjitBuildCtx *cc, uint8_t limit, uint32_t pc_off)
{
    for (uint8_t k = 0; k < limit; k++) {
        uint8_t sreg = cc->stack_base + k;
        uint8_t cur = cc->vstack[k].reg;
        if (cc->vstack[k].is_borrowed == 2u) {
            if (cur != sreg) {
                qjs_wjit_emit_inst(cc, WJIT_OP_CONST_TAG, sreg, 0, 0, JS_TAG_UNDEFINED, pc_off, 0,
                                   0, 0);
                cc->vstack[k].reg = sreg;
            }
        } else if (cc->vstack[k].is_borrowed) {
            qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, sreg, cur, 0, 0, pc_off, 0, 0, 0);
            cc->vstack[k].reg = sreg;
            cc->vstack[k].is_borrowed = 0;
        } else if (cur != sreg) {
            qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, cur, 0, 0, pc_off, 0, 0, 0);
            cc->vstack[k].reg = sreg;
        }
    }
}

static void qjs_wjit_flush_vstack(QJSWjitBuildCtx *cc, uint32_t pc_off)
{
    qjs_wjit_flush_vstack_prefix(cc, cc->cur_sp, pc_off);
}
#if 0
static void qjs_wjit_flush_vstack_dead(QJSWjitBuildCtx *cc, uint32_t pc_off)
{
    for (uint8_t k = 0; k < cc->cur_sp; k++) {
        uint8_t sreg = cc->stack_base + k;
        uint8_t cur = cc->vstack[k].reg;
        if (cc->vstack[k].is_borrowed) {
            qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, sreg, cur, 0, 0, pc_off, k, 0, 0);
            cc->vstack[k].reg = sreg;
            cc->vstack[k].is_borrowed = 0;
        } else if (cur != sreg) {
            qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, cur, 0, 0, pc_off, k, 0, 0);
            cc->vstack[k].reg = sreg;
        }
    }
}
#endif

static inline uint8_t qjs_wjit_pop_owned(QJSWjitBuildCtx *cc, uint32_t pc_off)
{
    uint8_t k = --cc->cur_sp;
    uint8_t r = cc->vstack[k].reg;
    if (cc->vstack[k].is_borrowed) {
        uint8_t sreg = cc->stack_base + k;
        qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, sreg, r, 0, 0, pc_off, k, 0, 0);
        return sreg;
    }
    return r;
}

static inline uint8_t qjs_wjit_pop_borrow_ok(QJSWjitBuildCtx *cc, uint8_t *out_flag)
{
    uint8_t k = --cc->cur_sp;
    uint8_t r = cc->vstack[k].reg;
    if (cc->vstack[k].is_borrowed) {
        *out_flag = 1u;
        return (uint8_t)(r | QJS_WJIT_REG_BORROW);
    }
    *out_flag = 0u;
    return r;
}

static inline void qjs_wjit_push_owned(QJSWjitBuildCtx *cc, uint8_t reg)
{
    uint8_t k = cc->cur_sp++;
    cc->vstack[k].reg = reg;
    cc->vstack[k].is_borrowed = 0;
}

static inline void qjs_wjit_push_borrowed(QJSWjitBuildCtx *cc, uint8_t loc_or_arg_reg)
{
    uint8_t k = cc->cur_sp++;
    cc->vstack[k].reg = loc_or_arg_reg;
    cc->vstack[k].is_borrowed = 1;
}

/* Decode branch target byte offset if `op` at `pos` is a jump/conditional branch. */
static inline bool qjs_wjit_branch_target(const uint8_t *bc, uint32_t pos, uint32_t len,
                                          int32_t *out_tgt, bool *out_uncond)
{
    uint8_t op = bc[pos];
    *out_uncond = false;
    switch (op) {
    case OP_goto8:
        *out_uncond = true;
        /* fall through */
    case OP_if_false8:
    case OP_if_true8:
        *out_tgt = (int32_t)(pos + 1) + (int32_t)(int8_t)bc[pos + 1];
        return (*out_tgt >= 0 && (uint32_t)*out_tgt < len);
    case OP_goto16:
        *out_uncond = true;
        *out_tgt = (int32_t)(pos + 1) + (int32_t)(int16_t)get_u16(bc + pos + 1);
        return (*out_tgt >= 0 && (uint32_t)*out_tgt < len);
    case OP_goto:
        *out_uncond = true;
        /* fall through */
    case OP_if_false:
    case OP_if_true:
        *out_tgt = (int32_t)(pos + 1) + (int32_t)get_u32(bc + pos + 1);
        return (*out_tgt >= 0 && (uint32_t)*out_tgt < len);
    default:
        return false;
    }
}

static bool qjs_wjit_is_declined_op(const uint8_t *bc, uint32_t pos)
{
    switch (bc[pos]) {
    case OP_invalid:
    case OP_eval:
    case OP_apply_eval:
    case OP_catch:
    case OP_gosub:
    case OP_ret:
    case OP_nip_catch:
    case OP_with_get_var:
    case OP_with_put_var:
    case OP_with_delete_var:
    case OP_with_make_ref:
    case OP_with_get_ref:
    case OP_with_get_ref_undef:
    case OP_make_loc_ref:
    case OP_make_arg_ref:
    case OP_make_var_ref_ref:
    case OP_make_var_ref:
    case OP_for_await_of_start:
    case OP_initial_yield:
    case OP_yield:
    case OP_yield_star:
    case OP_async_yield_star:
    case OP_await:
    case OP_return_async:
    case OP_using_dispose_init:
    case OP_using_dispose:
    case OP_using_dispose_async:
    case OP_using_dispose_merge:
    case OP_using_dispose_end:
    case OP_using_check:
        return true;
    default:
        return false;
    }
}

static bool qjs_wjit_is_pure_ea_index_op(uint8_t op)
{
    if (op >= OP_push_minus1 && op <= OP_push_7)
        return true;
    if ((op >= OP_get_loc0 && op <= OP_get_loc3) || op == OP_get_loc8 || op == OP_get_loc ||
        (op >= OP_put_loc0 && op <= OP_put_loc3) || op == OP_put_loc8 || op == OP_put_loc ||
        (op >= OP_set_loc0 && op <= OP_set_loc3) || op == OP_set_loc8 || op == OP_set_loc ||
        (op >= OP_get_arg0 && op <= OP_get_arg3) || op == OP_get_arg || op == OP_get_loc_check ||
        op == OP_inc_loc || op == OP_dec_loc || op == OP_add_loc)
        return true;
    switch (op) {
    case OP_undefined:
    case OP_null:
    case OP_push_false:
    case OP_push_true:
    case OP_push_i8:
    case OP_push_i16:
    case OP_push_i32:
    case OP_push_const8:
    case OP_push_const:
    case OP_plus:
    case OP_neg:
    case OP_inc:
    case OP_dec:
    case OP_post_inc:
    case OP_post_dec:
    case OP_not:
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
    case OP_get_length:
    case OP_get_field:
    case OP_get_array_el:
    case OP_dup:
    case OP_drop:
    case OP_swap:
        return true;
    default:
        return false;
    }
}

/* Detect non-escaping read-only `arguments` (both strict and mapped) that only flows into
 * `arguments.length` and `arguments[idx]` within the same basic block. */
static void qjs_wjit_check_elide_args(QJSWjitBuildCtx *cc)
{
#ifndef QJS_PROPERTY_IC
    (void)cc;
    return;
#else
    JSFunctionBytecode *b = cc->b;
    const uint8_t *bc = cc->bc;
    uint32_t bc_len = cc->bc_len;
    if (!qjs_wjit_object_proto_has_no_user_accessors(b->realm))
        return;
    if (cc->bb_count == 0)
        return;

    /* Scan BB 0 prologue for optional leading OP_set_loc_uninitialized followed by
     * OP_special_object(ARGUMENTS | MAPPED_ARGUMENTS) + OP_put_loc*. */
    uint32_t bb0_end = cc->bbs[0].bc_end;
    uint32_t rstart = 0;
    uint32_t uninit_mask = 0;
    bool uninit_hi = false;
    while (rstart < bb0_end) {
        if (rstart > 0 && cc->is_leader[rstart])
            return;
        uint8_t op0 = bc[rstart];
        if (op0 == OP_set_loc_uninitialized && rstart + 3u <= bb0_end) {
            uint16_t uloc = get_u16(bc + rstart + 1);
            if (uloc < 32u)
                uninit_mask |= (1u << uloc);
            else
                uninit_hi = true;
            rstart += 3u;
            continue;
        }
        if (op0 == OP_push_this && rstart + 2u <= bb0_end && !cc->is_leader[rstart + 1u]) {
            uint8_t pl_op = bc[rstart + 1u];
            if (pl_op >= OP_put_loc0 && pl_op <= OP_put_loc3) {
                uninit_mask |= (1u << (uint32_t)(pl_op - OP_put_loc0));
                rstart += 2u;
                continue;
            }
            if (pl_op == OP_put_loc8 && rstart + 3u <= bb0_end) {
                uint32_t uloc = bc[rstart + 2u];
                if (uloc < 32u)
                    uninit_mask |= (1u << uloc);
                else
                    uninit_hi = true;
                rstart += 3u;
                continue;
            }
            if (pl_op == OP_put_loc && rstart + 4u <= bb0_end) {
                uint32_t uloc = get_u16(bc + rstart + 2u);
                if (uloc < 32u)
                    uninit_mask |= (1u << uloc);
                else
                    uninit_hi = true;
                rstart += 4u;
                continue;
            }
        }
        break;
    }
    if (rstart + 3u > bb0_end || bc[rstart] != OP_special_object || cc->is_leader[rstart + 2u])
        return;
    uint8_t sarg = bc[rstart + 1u];
    if (sarg != OP_SPECIAL_OBJECT_ARGUMENTS && sarg != OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
        return;
    bool is_mapped = (sarg == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS);
    uint8_t pop0 = bc[rstart + 2u];
    int32_t aloc = -1;
    uint32_t put_end = 0;
    if (pop0 >= OP_put_loc0 && pop0 <= OP_put_loc3) {
        aloc = (int32_t)(pop0 - OP_put_loc0);
        put_end = rstart + 3u;
    } else if (pop0 == OP_put_loc8 && rstart + 4u <= bb0_end) {
        aloc = (int32_t)bc[rstart + 3u];
        put_end = rstart + 4u;
    } else if (pop0 == OP_put_loc && rstart + 5u <= bb0_end) {
        aloc = (int32_t)get_u16(bc + rstart + 3u);
        put_end = rstart + 5u;
    }
    if (aloc < 0 || aloc >= (int32_t)cc->var_count)
        return;
    if (uninit_hi || (aloc < 32 && (uninit_mask & (1u << (uint32_t)aloc))))
        return;
    if (b->vardefs && b->vardefs[b->arg_count + aloc].is_captured)
        return;
    for (uint32_t kb = rstart + 1u; kb < put_end; kb++) {
        if (cc->is_leader[kb])
            return;
    }

    /* Global disqualifier scan across all bytecode. */
    uint32_t args_special_cnt = 0;
    for (uint32_t pos = 0; pos < bc_len;) {
        uint8_t op = bc[pos];
        uint8_t sz = qjs_wjit_bc_size[op];
        if (op == OP_fclosure || op == OP_fclosure8 || op == OP_eval || op == OP_apply_eval ||
            op == OP_rest || op == OP_catch || op == OP_gosub || op == OP_define_class ||
            op == OP_define_class_computed)
            return;
        if (op == OP_special_object) {
            uint8_t sk = bc[pos + 1u];
            if (sk == OP_SPECIAL_OBJECT_ARGUMENTS || sk == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS) {
                args_special_cnt++;
                if (args_special_cnt > 1u || pos != rstart)
                    return;
            }
        }
        if (is_mapped && ((op >= OP_put_arg0 && op <= OP_put_arg3) || op == OP_put_arg ||
                          (op >= OP_set_arg0 && op <= OP_set_arg3) || op == OP_set_arg))
            return;
        if (op == OP_get_loc0_loc1 && aloc <= 1)
            return;
        if (pos != rstart + 2u) {
            int32_t wloc = -1;
            if (op >= OP_put_loc0 && op <= OP_put_loc3)
                wloc = op - OP_put_loc0;
            else if (op == OP_put_loc8 || op == OP_set_loc8 || op == OP_inc_loc ||
                     op == OP_dec_loc || op == OP_add_loc)
                wloc = bc[pos + 1u];
            else if (op >= OP_set_loc0 && op <= OP_set_loc3)
                wloc = op - OP_set_loc0;
            else if (op == OP_put_loc || op == OP_set_loc || op == OP_set_loc_uninitialized ||
                     op == OP_close_loc || op == OP_get_loc_check || op == OP_put_loc_check ||
                     op == OP_put_loc_check_init)
                wloc = get_u16(bc + pos + 1u);
            if (wloc == aloc)
                return;
        }
        pos += sz;
    }

    /* Per-BB abstract stack verification: `arguments` local may ONLY flow into
     * `OP_get_length`, `OP_get_field(length)`, or receiver of `OP_get_array_el`
     * within the same basic block, without crossing any deopt/call/debugger op. */
    uint8_t is_ea[QJS_WJIT_MAX_REGS];
    for (uint16_t bi = 0; bi < cc->bb_count; bi++) {
        uint32_t start = cc->bbs[bi].bc_start;
        uint32_t end = cc->bbs[bi].bc_end;
        if (cc->pc_depth[start] < 0)
            continue;
        int32_t sp = cc->bbs[bi].entry_depth;
        if (sp < 0 || sp >= QJS_WJIT_MAX_REGS)
            return;
        memset(is_ea, 0, (size_t)sp);
        uint32_t ea_live = 0;
        for (uint32_t pos = start; pos < end;) {
            if (pos == rstart) {
                pos = put_end;
                continue;
            }
            uint8_t op = bc[pos];
            uint8_t sz = qjs_wjit_bc_size[op];
            int32_t rloc = -1;
            if (op >= OP_get_loc0 && op <= OP_get_loc3)
                rloc = op - OP_get_loc0;
            else if (op == OP_get_loc8)
                rloc = bc[pos + 1u];
            else if (op == OP_get_loc)
                rloc = get_u16(bc + pos + 1u);
            if (rloc == aloc) {
                if (pos < put_end || sp >= QJS_WJIT_MAX_REGS)
                    return;
                is_ea[sp++] = 1u;
                ea_live++;
                pos += sz;
                continue;
            }
            if (op == OP_get_length ||
                (op == OP_get_field && get_u32(bc + pos + 1u) == JS_ATOM_length)) {
                if (sp < 1)
                    return;
                if (is_ea[sp - 1]) {
                    is_ea[sp - 1] = 0u;
                    ea_live--;
                }
                pos += sz;
                continue;
            }
            if (op == OP_get_array_el) {
                if (sp < 2 || is_ea[sp - 1])
                    return;
                if (is_ea[sp - 2]) {
                    is_ea[sp - 2] = 0u;
                    ea_live--;
                }
                sp--;
                pos += sz;
                continue;
            }
            if (ea_live > 0u && !qjs_wjit_is_pure_ea_index_op(op))
                return;
            int32_t np = qjs_wjit_bc_npop[op];
            int32_t nps = qjs_wjit_bc_npush[op];
            uint8_t fmt = qjs_wjit_bc_fmt[op];
            if (fmt == WJIT_FMT_NPOP)
                np += (int32_t)get_u16(bc + pos + 1u);
            else if (fmt == WJIT_FMT_NPOP_U16)
                np += (int32_t)get_u16(bc + pos + 1u);
            else if (fmt == WJIT_FMT_NPOPX)
                np += (int32_t)(op - OP_call0);
            if (sp < np)
                return;
            for (int32_t k = sp - np; k < sp; k++) {
                if (is_ea[k])
                    return;
            }
            sp = sp - np + nps;
            if (sp < 0 || sp > QJS_WJIT_MAX_REGS)
                return;
            for (int32_t k = sp - nps; k < sp; k++)
                is_ea[k] = 0u;
            pos += sz;
        }
        if (ea_live != 0u)
            return;
    }

    cc->elide_args_loc = (int16_t)aloc;
    cc->elide_args_start = (uint16_t)rstart;
    cc->elide_args_end = (uint16_t)put_end;
    cc->elide_args_mapped = is_mapped ? 1u : 0u;
#endif
}

/* Peek if bytecode at `next_pos` (within the same basic block `[pos..bb_end)`)
 * is a simple `put_loc*` (or `put_arg*`) so we can write directly to the local
 * register instead of writing to a stack temp and immediately moving! */
static bool qjs_wjit_try_fuse_put_loc(const QJSWjitBuildCtx *cc, uint32_t next_pos, uint32_t bb_end,
                                      uint8_t *out_reg, uint32_t *out_len)
{
    if (next_pos >= bb_end || cc->has_var_refs)
        return false;
    /* Only fuse when target local is not aliased on active vstack below current op! */
    uint8_t op = cc->bc[next_pos];
    uint8_t reg = 0xffu;
    uint32_t nlen = 0;
    if (op >= OP_put_loc0 && op <= OP_put_loc3) {
        uint16_t idx = (uint16_t)(op - OP_put_loc0);
        if (idx >= cc->var_count)
            return false;
        reg = cc->arg_count + (uint8_t)idx;
        nlen = 1;
    } else if (op == OP_put_loc8) {
        if (next_pos + 2u > bb_end)
            return false;
        uint16_t idx = cc->bc[next_pos + 1];
        if (idx >= cc->var_count)
            return false;
        reg = cc->arg_count + (uint8_t)idx;
        nlen = 2;
    } else if (op == OP_put_loc) {
        if (next_pos + 3u > bb_end)
            return false;
        uint16_t idx = get_u16(cc->bc + next_pos + 1);
        if (idx >= cc->var_count)
            return false;
        reg = cc->arg_count + (uint8_t)idx;
        nlen = 3;
    } else if (op >= OP_put_arg0 && op <= OP_put_arg3) {
        uint16_t idx = (uint16_t)(op - OP_put_arg0);
        if (idx >= cc->arg_count)
            return false;
        reg = (uint8_t)idx;
        nlen = 1;
    } else if (op == OP_put_arg) {
        if (next_pos + 3u > bb_end)
            return false;
        uint16_t idx = get_u16(cc->bc + next_pos + 1);
        if (idx >= cc->arg_count)
            return false;
        reg = (uint8_t)idx;
        nlen = 3;
    } else {
        return false;
    }
    for (uint8_t k = 0; k < cc->cur_sp; k++) {
        if (cc->vstack[k].reg == reg)
            return false;
    }
    *out_reg = reg;
    *out_len = nlen;
    return true;
}

static QJSWjitFunc *qjs_wjit_compile_ir(JSRuntime *rt, JSFunctionBytecode *b)
{
    if (b->func_kind != JS_FUNC_NORMAL || !b->byte_code_buf || b->byte_code_len <= 0 ||
        (uint32_t)b->byte_code_len > QJS_WJIT_MAX_BC_LEN)
        return NULL;
    uint32_t total_regs =
        (uint32_t)b->arg_count + (uint32_t)b->var_count + (uint32_t)b->stack_size + 1u;
    if (total_regs > QJS_WJIT_MAX_REGS)
        return NULL;

    /* Allocate temporary build context on heap (never bloats Wasm linear stack). */
    QJSWjitBuildCtx *cc = (QJSWjitBuildCtx *)calloc(1, sizeof(*cc));
    if (!cc)
        return NULL;
    cc->b = b;
    cc->bc = b->byte_code_buf;
    cc->bc_len = (uint32_t)b->byte_code_len;
    cc->arg_count = (uint8_t)b->arg_count;
    cc->var_count = (uint8_t)b->var_count;
    cc->stack_base = (uint8_t)(b->arg_count + b->var_count);
    cc->total_regs = (uint8_t)total_regs;
    cc->has_var_refs = (b->var_ref_count != 0) ? 1u : 0u;
    cc->elide_args_loc = -1;
    cc->elide_args_start = 0;
    cc->elide_args_end = 0;
    cc->elide_args_mapped = 0;

    for (uint32_t i = 0; i <= cc->bc_len; i++) {
        cc->pc_to_bb[i] = -1;
        cc->pc_depth[i] = -1;
    }

    /* Step 1: Linear scan to validate opcodes & mark basic block leaders. */
    uint8_t *is_leader = cc->is_leader;
    uint8_t *is_insn_start = cc->is_insn_start;
    is_leader[0] = 1;

    uint32_t backedges = 0;
    uint32_t heavy_ops = 0;
    uint32_t insn_count = 0;
    bool has_mapped_args = false;
    for (uint32_t pos = 0; pos < cc->bc_len;) {
        is_insn_start[pos] = 1;
        insn_count++;
        uint8_t op = cc->bc[pos];
        uint8_t sz = qjs_wjit_bc_size[op];
        if (sz == 0 || pos + sz > cc->bc_len || qjs_wjit_is_declined_op(cc->bc, pos)) {
            free(cc);
            return NULL;
        }
        if (op == OP_special_object && cc->bc[pos + 1] == OP_SPECIAL_OBJECT_MAPPED_ARGUMENTS)
            has_mapped_args = true;
        if ((op >= OP_call0 && op <= OP_call3) || op == OP_call || op == OP_call_method ||
            op == OP_call_constructor || op == OP_apply || op == OP_object || op == OP_array_from ||
            op == OP_fclosure8 || op == OP_fclosure) {
            heavy_ops++;
        }
        int32_t tgt = 0;
        bool uncond = false;
        if (qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &tgt, &uncond)) {
            if (tgt <= (int32_t)pos)
                backedges++;
            is_leader[tgt] = 1;
            if (pos + sz < cc->bc_len)
                is_leader[pos + sz] = 1;
        } else if (op == OP_return || op == OP_return_undef || op == OP_throw ||
                   op == OP_throw_error || op == OP_tail_call || op == OP_tail_call_method) {
            if (pos + sz < cc->bc_len)
                is_leader[pos + sz] = 1;
        }
        pos += sz;
    }

    /* Build sorted basic block table and verify all leaders land on valid instructions. */
    uint16_t bb_n = 0;
    for (uint32_t pos = 0; pos < cc->bc_len; pos++) {
        if (!is_leader[pos])
            continue;
        if (!is_insn_start[pos] || bb_n >= QJS_WJIT_MAX_BLOCKS) {
            free(cc);
            return NULL;
        }
        cc->pc_to_bb[pos] = (int16_t)bb_n;
        if (bb_n > 0)
            cc->bbs[bb_n - 1].bc_end = (uint16_t)pos;
        cc->bbs[bb_n].bc_start = (uint16_t)pos;
        cc->bbs[bb_n].loop_end_bb = -1;
        cc->bbs[bb_n].is_fwd_target = 0;
        bb_n++;
    }
    if (bb_n == 0) {
        free(cc);
        return NULL;
    }
    cc->bbs[bb_n - 1].bc_end = (uint16_t)cc->bc_len;
    cc->bb_count = bb_n;

    /* Step 2: Worklist abstract stack-depth verifier & CFG edge analysis. */
    uint16_t work[QJS_WJIT_MAX_BLOCKS];
    uint16_t whead = 0, wtail = 0;
    cc->pc_depth[0] = 0;
    cc->bbs[0].entry_depth = 0;
    work[wtail++] = 0;

    while (whead < wtail) {
        uint16_t bi = work[whead++];
        uint32_t pos = cc->bbs[bi].bc_start;
        uint32_t end = cc->bbs[bi].bc_end;
        int32_t depth = cc->bbs[bi].entry_depth;
        bool term = false;

        while (pos < end) {
            cc->pc_depth[pos] = (int16_t)depth;
            uint8_t op = cc->bc[pos];
            uint8_t sz = qjs_wjit_bc_size[op];
            int32_t npop = qjs_wjit_bc_npop[op];
            int32_t npush = qjs_wjit_bc_npush[op];
            uint8_t fmt = qjs_wjit_bc_fmt[op];
            if (fmt == WJIT_FMT_NPOP)
                npop += get_u16(cc->bc + pos + 1);
            else if (fmt == WJIT_FMT_NPOPX)
                npop += (int32_t)(op - OP_call0);

            if (depth < npop || depth - npop + npush > (int32_t)b->stack_size) {
                free(cc);
                return NULL;
            }
            depth = depth - npop + npush;

            int32_t tgt = 0;
            bool uncond = false;
            if (qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &tgt, &uncond)) {
                int16_t tbb = cc->pc_to_bb[tgt];
                if (tbb < 0) {
                    free(cc);
                    return NULL;
                }
                if ((uint16_t)tbb <= bi) {
                    if (cc->bbs[tbb].loop_end_bb < (int16_t)bi)
                        cc->bbs[tbb].loop_end_bb = (int16_t)bi;
                } else {
                    cc->bbs[tbb].is_fwd_target = 1;
                }
                if (cc->pc_depth[tgt] < 0) {
                    cc->pc_depth[tgt] = (int16_t)depth;
                    cc->bbs[tbb].entry_depth = (uint8_t)depth;
                    work[wtail++] = (uint16_t)tbb;
                } else if (cc->pc_depth[tgt] != depth) {
                    free(cc);
                    return NULL;
                }
                if (uncond)
                    term = true;
            } else if (op == OP_return || op == OP_return_undef || op == OP_throw ||
                       op == OP_throw_error || op == OP_tail_call || op == OP_tail_call_method) {
                term = true;
            }
            pos += sz;
        }
        if (!term) {
            if (bi + 1 >= bb_n) {
                free(cc);
                return NULL;
            }
            uint32_t nstart = cc->bbs[bi + 1].bc_start;
            if (cc->pc_depth[nstart] < 0) {
                cc->pc_depth[nstart] = (int16_t)depth;
                cc->bbs[bi + 1].entry_depth = (uint8_t)depth;
                work[wtail++] = bi + 1;
            } else if (cc->pc_depth[nstart] != depth) {
                free(cc);
                return NULL;
            }
        }
    }

    /* Step 2.5: Detect zero-allocation read-only `arguments` scalar replacement & profitability. */
    qjs_wjit_check_elide_args(cc);
    if (has_mapped_args && cc->elide_args_loc < 0) {
        free(cc);
        return NULL;
    }

    /* Layer-aware profitability gate:
     * `qjs_wasm_hot_loop` runs call- and allocation-heavy OOP graphs stacklessly with zero Wasm
     * `call`/`call_indirect` transitions. Promote compute/IC/array loop kernels (`backedges > 0`
     * with zero helper-yielding `heavy_ops`, or in Layer 2 high compute-to-call ratio >= 32:1),
     * OR functions where `elide_args` eliminates per-call `arguments` object allocation,
     * while `QJS_WASM_JIT_ALL=1` forces 100% compilation for differential stress verification. */
    bool force_all = qjs_wjit_is_force_all();
    if (!force_all) {
        bool has_l2 = (qjs_wjit_host_compile_cb > 0 && qjs_wjit_mode() == 1);
        bool profitable = false;
        if (cc->elide_args_loc >= 0 && insn_count <= 512u) {
            profitable = true;
        } else if (backedges > 0u) {
            profitable =
                (heavy_ops == 0u) || (has_l2 && backedges >= 2u && insn_count >= heavy_ops * 32u);
        } else if (has_l2 && heavy_ops == 0u && insn_count >= 96u && insn_count <= 220u) {
            profitable = true;
        }
        if (!profitable) {
            free(cc);
            return NULL;
        }
    }

    /* Step 3: Verify structured loop-tree nesting property for Layer 2 zero-br_table codegen.
     * Note: expand outer loop ranges iteratively if an inner branch jumps past outer latch
     * and loops back, then verify single-entry & proper nesting. */
    bool structured_ok = true;
    for (uint16_t h1 = 0; h1 < bb_n && structured_ok; h1++) {
        int16_t l1 = cc->bbs[h1].loop_end_bb;
        if (l1 < 0)
            continue;
        for (uint16_t h2 = h1 + 1; h2 < bb_n; h2++) {
            int16_t l2 = cc->bbs[h2].loop_end_bb;
            if (l2 < 0)
                continue;
            if ((int16_t)h2 <= l1 && l2 > l1) {
                structured_ok = false;
                break;
            }
        }
    }
    if (structured_ok) {
        for (uint16_t bi = 0; bi < bb_n && structured_ok; bi++) {
            if (cc->pc_depth[cc->bbs[bi].bc_start] < 0)
                continue;
            uint32_t pos = cc->bbs[bi].bc_start;
            uint32_t end = cc->bbs[bi].bc_end;
            while (pos < end) {
                uint8_t op = cc->bc[pos];
                uint8_t sz = qjs_wjit_bc_size[op];
                int32_t tgt = 0;
                bool uncond = false;
                if (qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &tgt, &uncond)) {
                    uint16_t tbb = (uint16_t)cc->pc_to_bb[tgt];
                    for (uint16_t h = 0; h < bb_n; h++) {
                        int16_t l = cc->bbs[h].loop_end_bb;
                        if (l >= 0 && tbb > h && (int16_t)tbb <= l && (bi < h || (int16_t)bi > l)) {
                            structured_ok = false;
                            break;
                        }
                    }
                }
                pos += sz;
            }
            /* Also check fallthrough into interior of a loop (impossible unless dead header, check anyway) */
            if (bi + 1 < bb_n) {
                for (uint16_t h = 0; h < bb_n; h++) {
                    int16_t l = cc->bbs[h].loop_end_bb;
                    if (l >= 0 && (bi + 1) > h && (int16_t)(bi + 1) <= l &&
                        (bi < h || (int16_t)bi > l)) {
                        structured_ok = false;
                        break;
                    }
                }
            }
        }
    }

    /* Step 4: Translate each Basic Block into 64-bit 3-address Register-IR. */
    for (uint16_t bi = 0; bi < bb_n && !cc->overflow; bi++) {
        uint32_t start = cc->bbs[bi].bc_start;
        uint32_t end = cc->bbs[bi].bc_end;
        cc->bbs[bi].ir_start = cc->ir_count;
        if (cc->pc_depth[start] < 0) {
            /* Unreachable bytecode block -> emit single DEOPT guard */
            qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, start, start, 0, 0, 0);
            cc->bbs[bi].ir_end = cc->ir_count;
            continue;
        }
        uint8_t ed = cc->bbs[bi].entry_depth;
        cc->cur_sp = ed;
        for (uint8_t k = 0; k < ed; k++) {
            cc->vstack[k].reg = cc->stack_base + k;
            cc->vstack[k].is_borrowed = 0;
        }
        if (cc->bbs[bi].loop_end_bb >= 0 || !structured_ok)
            qjs_wjit_emit_inst(cc, WJIT_OP_NOP, 0, 0, 0, 0, start, ed, 0, 0);

        uint32_t pos = start;
        bool bb_terminated = false;
        while (pos < end && !cc->overflow) {
            if (cc->elide_args_loc >= 0 && pos == cc->elide_args_start) {
                pos = cc->elide_args_end;
                continue;
            }
            uint8_t op = cc->bc[pos];
            uint32_t sz = qjs_wjit_bc_size[op];

            switch (op) {
            case OP_nop:
#ifdef QJS_DEBUGGER
                qjs_wjit_flush_vstack(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_DEBUGGER, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
#endif
                pos += sz;
                break;

            /* Constants */
            case OP_undefined:
            case OP_null:
            case OP_push_false:
            case OP_push_true: {
                int32_t tag = (op == OP_undefined) ? JS_TAG_UNDEFINED
                              : (op == OP_null)    ? JS_TAG_NULL
                                                   : JS_TAG_BOOL;
                uint8_t bval = (op == OP_push_true) ? 1u : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint8_t ov = 0;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                    ov = QJS_WJIT_REG_OVERWR;
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_TAG, (uint8_t)(dreg | ov), 0, bval,
                                       (uint32_t)tag, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                    pos += sz + flen;
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_TAG, dreg, 0, bval, (uint32_t)tag, pos,
                                       cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += sz;
                }
                break;
            }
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
                int32_t iv = (op <= OP_push_7 && op >= OP_push_minus1)
                                 ? ((int32_t)op - (int32_t)OP_push_0)
                             : (op == OP_push_i8)  ? (int32_t)(int8_t)cc->bc[pos + 1]
                             : (op == OP_push_i16) ? (int32_t)(int16_t)get_u16(cc->bc + pos + 1)
                                                   : (int32_t)get_u32(cc->bc + pos + 1);
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_I32, (uint8_t)(dreg | QJS_WJIT_REG_OVERWR),
                                       0, 0, (uint32_t)iv, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                    pos += sz + flen;
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_I32, dreg, 0, 0, (uint32_t)iv, pos,
                                       cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += sz;
                }
                break;
            }
            case OP_push_const8:
            case OP_push_const: {
                uint32_t cidx =
                    (op == OP_push_const8) ? cc->bc[pos + 1] : get_u32(cc->bc + pos + 1);
                if (cidx >= (uint32_t)b->cpool_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                JSValue cv = b->cpool[cidx];
                if (!qjs_wasm_has_rc(cv) && qjs_wasm_is_int(cv)) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_I32, dreg, 0, 0, (uint32_t)(int32_t)cv,
                                       pos, cc->cur_sp, 0, 0);
                } else if (!qjs_wasm_has_rc(cv)) {
                    /* Fold non-RC float64/primitive cpool constant into imm64_pool! */
                    uint16_t pidx = qjs_wjit_intern_imm64(cc, (uint64_t)cv);
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_CPOOL, dreg, 1u /* is_imm64 */, 0, pidx,
                                       pos, cc->cur_sp, 0, 0);
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CONST_CPOOL, dreg, 0, 0, cidx, pos, cc->cur_sp,
                                       0, 0);
                }
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_push_this: {
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_PUSH_THIS, dreg, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }

            /* Locals & Arguments */
            case OP_get_loc0_loc1: {
                if (cc->var_count < 2) {
                    free(cc);
                    return NULL;
                }
                uint8_t r0 = cc->arg_count + 0;
                uint8_t r1 = cc->arg_count + 1;
                if (!cc->has_var_refs) {
                    qjs_wjit_push_borrowed(cc, r0);
                    qjs_wjit_push_borrowed(cc, r1);
                } else {
                    uint8_t d0 = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, d0, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, d0);
                    uint8_t d1 = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, d1, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, d1);
                }
                pos += sz;
                break;
            }
            case OP_get_loc0:
            case OP_get_loc1:
            case OP_get_loc2:
            case OP_get_loc3:
            case OP_get_loc8:
            case OP_get_loc: {
                uint16_t idx = (op >= OP_get_loc0 && op <= OP_get_loc3) ? (op - OP_get_loc0)
                               : (op == OP_get_loc8)                    ? cc->bc[pos + 1]
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                if (cc->elide_args_loc >= 0 && (int32_t)idx == cc->elide_args_loc) {
                    uint8_t k = cc->cur_sp++;
                    cc->vstack[k].reg = lreg;
                    cc->vstack[k].is_borrowed = 2u;
                } else if (!cc->has_var_refs) {
                    qjs_wjit_push_borrowed(cc, lreg);
                } else {
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, dreg, lreg, 0, 0, pos, cc->cur_sp, 0,
                                       0);
                    qjs_wjit_push_owned(cc, dreg);
                }
                pos += sz;
                break;
            }
            case OP_put_loc0:
            case OP_put_loc1:
            case OP_put_loc2:
            case OP_put_loc3:
            case OP_put_loc8:
            case OP_put_loc: {
                uint16_t idx = (op >= OP_put_loc0 && op <= OP_put_loc3) ? (op - OP_put_loc0)
                               : (op == OP_put_loc8)                    ? cc->bc[pos + 1]
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                /* If top of stack is a borrowed ref to the exact same local, `x = x` is a no-op! */
                if (cc->vstack[cc->cur_sp - 1].is_borrowed &&
                    cc->vstack[cc->cur_sp - 1].reg == lreg) {
                    cc->cur_sp--;
                    pos += sz;
                    break;
                }
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), vreg, 0,
                                   0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_set_loc0:
            case OP_set_loc1:
            case OP_set_loc2:
            case OP_set_loc3:
            case OP_set_loc8:
            case OP_set_loc: {
                uint16_t idx = (op >= OP_set_loc0 && op <= OP_set_loc3) ? (op - OP_set_loc0)
                               : (op == OP_set_loc8)                    ? cc->bc[pos + 1]
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t sreg = cc->stack_base + cc->cur_sp;
                if (vreg != sreg)
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, vreg, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), sreg,
                                   0, 0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                qjs_wjit_push_owned(cc, sreg);
                pos += sz;
                break;
            }
            case OP_set_loc_uninitialized: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_CONST_TAG, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), 0,
                                   0, JS_TAG_UNINITIALIZED, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_get_loc_check: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_LOC_CHK, dreg, lreg, 0, idx, pos, cc->cur_sp, 0,
                                   0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_loc_check: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_LOC_CHK, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR),
                                   vreg, 0, idx, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_put_loc_check_init: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + (uint8_t)idx;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), vreg, 0,
                                   0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_close_loc: {
                uint16_t idx = get_u16(cc->bc + pos + 1);
                if (cc->has_var_refs && idx < cc->var_count) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_CLOSE_LOC, (uint8_t)(cc->arg_count + idx), 0, 0,
                                       idx, pos, cc->cur_sp, 0, 0);
                }
                pos += sz;
                break;
            }
            case OP_get_arg0:
            case OP_get_arg1:
            case OP_get_arg2:
            case OP_get_arg3:
            case OP_get_arg: {
                uint16_t idx = (op >= OP_get_arg0 && op <= OP_get_arg3) ? (op - OP_get_arg0)
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->arg_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t areg = (uint8_t)idx;
                if (!cc->has_var_refs) {
                    qjs_wjit_push_borrowed(cc, areg);
                } else {
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, dreg, areg, 0, 0, pos, cc->cur_sp, 0,
                                       0);
                    qjs_wjit_push_owned(cc, dreg);
                }
                pos += sz;
                break;
            }
            case OP_put_arg0:
            case OP_put_arg1:
            case OP_put_arg2:
            case OP_put_arg3:
            case OP_put_arg: {
                uint16_t idx = (op >= OP_put_arg0 && op <= OP_put_arg3) ? (op - OP_put_arg0)
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->arg_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t areg = (uint8_t)idx;
                if (cc->vstack[cc->cur_sp - 1].is_borrowed &&
                    cc->vstack[cc->cur_sp - 1].reg == areg) {
                    cc->cur_sp--;
                    pos += sz;
                    break;
                }
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_spill_aliases(cc, areg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, (uint8_t)(areg | QJS_WJIT_REG_OVERWR), vreg, 0,
                                   0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_set_arg0:
            case OP_set_arg1:
            case OP_set_arg2:
            case OP_set_arg3:
            case OP_set_arg: {
                uint16_t idx = (op >= OP_set_arg0 && op <= OP_set_arg3) ? (op - OP_set_arg0)
                                                                        : get_u16(cc->bc + pos + 1);
                if (idx >= cc->arg_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t areg = (uint8_t)idx;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t sreg = cc->stack_base + cc->cur_sp;
                if (vreg != sreg)
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, vreg, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_spill_aliases(cc, areg, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, (uint8_t)(areg | QJS_WJIT_REG_OVERWR), sreg,
                                   0, 0, pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                qjs_wjit_push_owned(cc, sreg);
                pos += sz;
                break;
            }

            /* Closure var_refs */
            case OP_get_var_ref0:
            case OP_get_var_ref1:
            case OP_get_var_ref2:
            case OP_get_var_ref3:
            case OP_get_var_ref:
            case OP_get_var_ref_check: {
                uint16_t idx = (op >= OP_get_var_ref0 && op <= OP_get_var_ref3)
                                   ? (op - OP_get_var_ref0)
                                   : get_u16(cc->bc + pos + 1);
                if (idx >= b->closure_var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t chk = (op == OP_get_var_ref_check) ? 1u : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_VAR_REF, dreg, 0, chk, idx, pos, cc->cur_sp, 0,
                                   0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_var_ref0:
            case OP_put_var_ref1:
            case OP_put_var_ref2:
            case OP_put_var_ref3:
            case OP_put_var_ref:
            case OP_put_var_ref_check:
            case OP_put_var_ref_check_init: {
                uint16_t idx = (op >= OP_put_var_ref0 && op <= OP_put_var_ref3)
                                   ? (op - OP_put_var_ref0)
                                   : get_u16(cc->bc + pos + 1);
                if (idx >= b->closure_var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t chk = (op == OP_put_var_ref_check) ? 1u : 0u;
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_VAR_REF, 0, vreg, chk, idx, pos, cc->cur_sp, 0,
                                   0);
                pos += sz;
                break;
            }
            case OP_set_var_ref0:
            case OP_set_var_ref1:
            case OP_set_var_ref2:
            case OP_set_var_ref3:
            case OP_set_var_ref: {
                uint16_t idx = (op >= OP_set_var_ref0 && op <= OP_set_var_ref3)
                                   ? (op - OP_set_var_ref0)
                                   : get_u16(cc->bc + pos + 1);
                if (idx >= b->closure_var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t sreg = cc->stack_base + cc->cur_sp;
                if (vreg != sreg)
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, vreg, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_VAR_REF, 0, sreg, 2u /* dup */, idx, pos,
                                   cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, sreg);
                pos += sz;
                break;
            }

            /* Stack manipulations */
            case OP_drop: {
                uint8_t bf = 0;
                uint8_t r = qjs_wjit_pop_borrow_ok(cc, &bf);
                if (!bf)
                    qjs_wjit_emit_inst(cc, WJIT_OP_FREE_REG, 0, r, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_nip: {
                uint8_t b_reg = qjs_wjit_pop_owned(cc, pos);
                uint8_t af = 0;
                uint8_t a_reg = qjs_wjit_pop_borrow_ok(cc, &af);
                if (!af)
                    qjs_wjit_emit_inst(cc, WJIT_OP_FREE_REG, 0, a_reg, 0, 0, pos, cc->cur_sp, 0, 0);
                uint8_t sreg = cc->stack_base + cc->cur_sp;
                if (b_reg != sreg)
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV, sreg, b_reg, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, sreg);
                pos += sz;
                break;
            }
            case OP_dup: {
                if (cc->vstack[cc->cur_sp - 1].is_borrowed) {
                    qjs_wjit_push_borrowed(cc, cc->vstack[cc->cur_sp - 1].reg);
                } else {
                    uint8_t top = cc->vstack[cc->cur_sp - 1].reg;
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, dreg, top, 0, 0, pos, cc->cur_sp, 0, 0);
                    qjs_wjit_push_owned(cc, dreg);
                }
                pos += sz;
                break;
            }
            case OP_dup2: {
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r_a = cc->stack_base + cc->cur_sp - 2;
                uint8_t r_b = cc->stack_base + cc->cur_sp - 1;
                uint8_t d0 = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, d0, r_a, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, d0);
                uint8_t d1 = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, d1, r_b, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, d1);
                pos += sz;
                break;
            }
            case OP_nip1: {
                /* a b c -> b c */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t ra = cc->stack_base + cc->cur_sp - 3;
                uint8_t rb = cc->stack_base + cc->cur_sp - 2;
                uint8_t rc = cc->stack_base + cc->cur_sp - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_FREE_REG, 0, ra, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, ra, rb, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rb, rc, 0, 0, pos, cc->cur_sp, 0, 0);
                cc->cur_sp--;
                pos += sz;
                break;
            }
            case OP_dup1: {
                /* a b -> a a b */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t ra = cc->stack_base + cc->cur_sp - 2;
                uint8_t rb = cc->stack_base + cc->cur_sp - 1;
                uint8_t rtop = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rtop, rb, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, rb, ra, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, rtop);
                pos += sz;
                break;
            }
            case OP_swap: {
                /* a b -> b a (preserve canonical REG_STACK positions!) */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t ra = cc->stack_base + cc->cur_sp - 2;
                uint8_t rb = cc->stack_base + cc->cur_sp - 1;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, ra, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, ra, rb, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rb, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_insert2: {
                /* obj a -> a obj a */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 2;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 1;
                uint8_t r2 = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, r2);
                pos += sz;
                break;
            }
            case OP_insert3: {
                /* obj prop a -> a obj prop a */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 2;
                uint8_t r2 = cc->stack_base + cc->cur_sp - 1;
                uint8_t r3 = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, r3, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, r0, r3, 0, 0, pos, cc->cur_sp, 0, 0);
                /* Wait: r3 received dup(old r2), so moving old r2 into r0 without extra dup: */
                cc->ir_count -= 4;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV_DUP, r3, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, r3);
                pos += sz;
                break;
            }
            case OP_perm3: {
                /* obj a b -> a obj b */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 2;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_perm4: {
                /* obj prop a b -> a obj prop b */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 4;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r2 = cc->stack_base + cc->cur_sp - 2;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_rot3l: {
                /* x a b -> a b x */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 2;
                uint8_t r2 = cc->stack_base + cc->cur_sp - 1;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }
            case OP_rot3r: {
                /* a b x -> x a b */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t r0 = cc->stack_base + cc->cur_sp - 3;
                uint8_t r1 = cc->stack_base + cc->cur_sp - 2;
                uint8_t r2 = cc->stack_base + cc->cur_sp - 1;
                uint8_t rt = cc->total_regs - 1;
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, rt, r2, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r2, r1, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r1, r0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_emit_inst(cc, WJIT_OP_MOV, r0, rt, 0, 0, pos, cc->cur_sp, 0, 0);
                pos += sz;
                break;
            }

            /* Local in-place inc/dec/add */
            case OP_inc_loc:
            case OP_dec_loc: {
                uint8_t idx = cc->bc[pos + 1];
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + idx;
                qjs_wjit_spill_aliases(cc, lreg, pos);
                qjs_wjit_emit_inst(cc, (op == OP_inc_loc) ? WJIT_OP_INC_LOC : WJIT_OP_DEC_LOC,
                                   (uint8_t)(lreg | QJS_WJIT_REG_OVERWR), lreg, 0, idx, pos,
                                   cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                pos += sz;
                break;
            }
            case OP_add_loc: {
                uint8_t idx = cc->bc[pos + 1];
                if (idx >= cc->var_count) {
                    cc->overflow = true;
                    break;
                }
                uint8_t lreg = cc->arg_count + idx;
                uint8_t b2 = 0;
                uint8_t s2 = qjs_wjit_pop_borrow_ok(cc, &b2);
                qjs_wjit_spill_aliases(cc, lreg, pos);
                uint8_t fl = (uint8_t)(QJS_WJIT_F_BORROW_S1 | QJS_WJIT_F_DST_OLD |
                                       (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                qjs_wjit_emit_inst(cc, WJIT_OP_ADD, (uint8_t)(lreg | QJS_WJIT_REG_OVERWR),
                                   (uint8_t)(lreg | QJS_WJIT_REG_BORROW), s2, OP_add, pos,
                                   cc->cur_sp, fl, 0);
                pos += sz;
                break;
            }

            /* Binary arithmetic, bitwise, and fused `(a op b) | 0` */
            case OP_add:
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
            case OP_in:
            case OP_instanceof: {
                uint8_t b2 = 0, b1 = 0;
                uint8_t s2 = qjs_wjit_pop_borrow_ok(cc, &b2);
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t wop = (op == OP_add)   ? WJIT_OP_ADD
                              : (op == OP_sub) ? WJIT_OP_SUB
                              : (op == OP_mul) ? WJIT_OP_MUL
                              : (op == OP_div) ? WJIT_OP_DIV
                              : (op == OP_mod) ? WJIT_OP_MOD
                              : (op == OP_pow) ? WJIT_OP_POW
                              : (op == OP_shl) ? WJIT_OP_SHL
                              : (op == OP_sar) ? WJIT_OP_SAR
                              : (op == OP_shr) ? WJIT_OP_SHR
                              : (op == OP_and) ? WJIT_OP_AND
                              : (op == OP_or)  ? WJIT_OP_OR
                              : (op == OP_xor) ? WJIT_OP_XOR
                              : (op == OP_in)  ? WJIT_OP_IN
                                               : WJIT_OP_INSTANCEOF;
                uint32_t adv = sz;
                /* Peephole: `(a + b) | 0`, `(a - b) | 0`, `(a * b) | 0`! */
                uint32_t bimm = op;
                if ((op == OP_add || op == OP_sub || op == OP_mul) && pos + sz + 2 <= end &&
                    cc->bc[pos + sz] == OP_push_0 && cc->bc[pos + sz + 1] == OP_or) {
                    wop = (op == OP_add)   ? WJIT_OP_ADD_I32_WRAP
                          : (op == OP_sub) ? WJIT_OP_SUB_I32_WRAP
                                           : WJIT_OP_MUL_I32_WRAP;
                    bimm = (op == OP_add) ? 0xf1u : (op == OP_sub) ? 0xf2u : 0xf3u;
                    adv += 2;
                }
                uint8_t fl =
                    (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + adv, end, &dreg, &flen)) {
                    qjs_wjit_emit_inst(cc, wop, (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), s1, s2, bimm,
                                       pos, cc->cur_sp, (uint8_t)(fl | QJS_WJIT_F_DST_OLD), 0);
                    pos += adv + flen;
                } else {
                    qjs_wjit_emit_inst(cc, wop, dreg, s1, s2, bimm, pos, cc->cur_sp, fl, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += adv;
                }
                break;
            }

            /* Comparisons (+ immediate branch fusion!) */
            case OP_lt:
            case OP_lte:
            case OP_gt:
            case OP_gte:
            case OP_eq:
            case OP_neq:
            case OP_strict_eq:
            case OP_strict_neq: {
                uint8_t b2 = 0, b1 = 0;
                uint8_t s2 = qjs_wjit_pop_borrow_ok(cc, &b2);
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl =
                    (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));

                int32_t btgt = 0;
                bool buncond = false;
                if (pos + sz < end &&
                    (cc->bc[pos + sz] == OP_if_false8 || cc->bc[pos + sz] == OP_if_true8 ||
                     cc->bc[pos + sz] == OP_if_false || cc->bc[pos + sz] == OP_if_true) &&
                    qjs_wjit_branch_target(cc->bc, pos + sz, cc->bc_len, &btgt, &buncond)) {
                    uint8_t bop = cc->bc[pos + sz];
                    bool inv = (bop == OP_if_false8 || bop == OP_if_false);
                    uint8_t ckind = (op == OP_lt)           ? WJIT_CMP_LT
                                    : (op == OP_lte)        ? WJIT_CMP_LTE
                                    : (op == OP_gt)         ? WJIT_CMP_GT
                                    : (op == OP_gte)        ? WJIT_CMP_GTE
                                    : (op == OP_strict_eq)  ? WJIT_CMP_SEQ
                                    : (op == OP_strict_neq) ? WJIT_CMP_SNEQ
                                    : (op == OP_eq)         ? WJIT_CMP_EQ
                                                            : WJIT_CMP_NEQ;
                    uint16_t tbb = (uint16_t)cc->pc_to_bb[btgt];
                    if (tbb <= bi)
                        fl |= QJS_WJIT_F_BACKEDGE;
                    if (inv)
                        fl |= QJS_WJIT_F_INVERT;
                    qjs_wjit_flush_vstack(cc, pos);
                    qjs_wjit_emit_inst(cc, WJIT_OP_BR_CMP, ckind, s1, s2, op, pos, cc->cur_sp, fl,
                                       (uint16_t)(tbb + 1u));
                    pos += sz + qjs_wjit_bc_size[bop];
                    break;
                }

                uint8_t wop = (op == OP_lt)          ? WJIT_OP_LT
                              : (op == OP_lte)       ? WJIT_OP_LTE
                              : (op == OP_gt)        ? WJIT_OP_GT
                              : (op == OP_gte)       ? WJIT_OP_GTE
                              : (op == OP_eq)        ? WJIT_OP_EQ
                              : (op == OP_neq)       ? WJIT_OP_NEQ
                              : (op == OP_strict_eq) ? WJIT_OP_STRICT_EQ
                                                     : WJIT_OP_STRICT_NEQ;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, wop, dreg, s1, s2, op, pos, cc->cur_sp, fl, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }

            /* Unary ops & predicates */
            case OP_neg:
            case OP_plus:
            case OP_inc:
            case OP_dec:
            case OP_not:
            case OP_lnot:
            case OP_is_undefined:
            case OP_is_null:
            case OP_is_undefined_or_null:
            case OP_typeof:
            case OP_typeof_is_undefined:
            case OP_typeof_is_function:
            case OP_to_object:
            case OP_check_object:
            case OP_to_propkey: {
                uint8_t b1 = 0;
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t wop = (op == OP_neg)                    ? WJIT_OP_NEG
                              : (op == OP_plus)                 ? WJIT_OP_PLUS
                              : (op == OP_inc)                  ? WJIT_OP_INC
                              : (op == OP_dec)                  ? WJIT_OP_DEC
                              : (op == OP_not)                  ? WJIT_OP_NOT
                              : (op == OP_lnot)                 ? WJIT_OP_LNOT
                              : (op == OP_is_undefined)         ? WJIT_OP_IS_UNDEF
                              : (op == OP_is_null)              ? WJIT_OP_IS_NULL
                              : (op == OP_is_undefined_or_null) ? WJIT_OP_IS_UNDEF_OR_NULL
                              : (op == OP_typeof)               ? WJIT_OP_TYPEOF
                              : (op == OP_typeof_is_undefined)  ? WJIT_OP_TYPEOF_IS_UNDEF
                              : (op == OP_typeof_is_function)   ? WJIT_OP_TYPEOF_IS_FUNC
                              : (op == OP_to_object)            ? WJIT_OP_TO_OBJECT
                              : (op == OP_check_object)         ? WJIT_OP_CHECK_OBJ
                                                                : WJIT_OP_TO_PROPKEY;
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, wop, dreg, s1, 0, op, pos, cc->cur_sp, fl, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_post_inc:
            case OP_post_dec: {
                /* x -> ToNumeric(x), ToNumeric(x) +/- 1 */
                uint8_t b1 = 0;
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                uint8_t r_old = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_PLUS, r_old, s1, 0, op, pos, cc->cur_sp, fl, 0);
                qjs_wjit_push_owned(cc, r_old);
                uint8_t r_new = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, (op == OP_post_inc) ? WJIT_OP_INC : WJIT_OP_DEC, r_new,
                                   (uint8_t)(r_old | QJS_WJIT_REG_BORROW), 0, op, pos, cc->cur_sp,
                                   QJS_WJIT_F_BORROW_S1, 0);
                qjs_wjit_push_owned(cc, r_new);
                pos += sz;
                break;
            }

            /* Globals, Properties, Arrays & Objects */
            case OP_get_var:
            case OP_get_var_undef: {
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t sub = (op == OP_get_var_undef) ? 1u : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_GLOBAL, dreg, 0, sub, atom, pos, cc->cur_sp, 0,
                                   0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_var:
            case OP_put_var_init: {
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t sub = (op == OP_put_var_init) ? 2u : 0u;
                uint8_t b1 = 0;
                uint8_t vreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_GLOBAL, 0, vreg, sub, atom, pos, cc->cur_sp, fl,
                                   0);
                pos += sz;
                break;
            }
            case OP_get_field: {
                uint32_t atom = get_u32(cc->bc + pos + 1);
                if (cc->elide_args_loc >= 0 && atom == JS_ATOM_length && cc->cur_sp >= 1u &&
                    cc->vstack[cc->cur_sp - 1u].is_borrowed == 2u) {
                    cc->cur_sp--;
                    uint8_t areg = cc->arg_count + (uint8_t)cc->elide_args_loc;
                    uint32_t packed =
                        (uint32_t)cc->elide_args_loc | ((uint32_t)cc->elide_args_mapped << 16);
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    uint32_t flen = 0;
                    if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_LENGTH,
                                           (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), areg, 0, packed,
                                           pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                        pos += sz + flen;
                    } else {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_LENGTH, dreg, areg, 0, packed, pos,
                                           cc->cur_sp, 0, 0);
                        qjs_wjit_push_owned(cc, dreg);
                        pos += sz;
                    }
                    break;
                }
                uint8_t b1 = 0;
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_GET_FIELD, (uint8_t)(dreg | QJS_WJIT_REG_OVERWR),
                                       oreg, 0, atom, pos, cc->cur_sp,
                                       (uint8_t)(fl | QJS_WJIT_F_DST_OLD), 0);
                    pos += sz + flen;
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_GET_FIELD, dreg, oreg, 0, atom, pos, cc->cur_sp,
                                       fl, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += sz;
                }
                break;
            }
            case OP_get_field2: {
                /* obj -> obj val */
                qjs_wjit_flush_vstack(cc, pos);
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t oreg = cc->vstack[cc->cur_sp - 1].reg;
                if (cc->vstack[cc->cur_sp - 1].is_borrowed)
                    oreg |= QJS_WJIT_REG_BORROW;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_FIELD2, dreg, oreg, 0, atom, pos, cc->cur_sp,
                                   QJS_WJIT_F_KEEP_OBJ, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_field: {
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t b1 = 0;
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_FIELD, 0, oreg, vreg, atom, pos, cc->cur_sp, fl,
                                   0);
                pos += sz;
                break;
            }
            case OP_define_field: {
                /* obj val -> obj */
                qjs_wjit_flush_vstack(cc, pos);
                uint32_t atom = get_u32(cc->bc + pos + 1);
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t oreg = cc->vstack[cc->cur_sp - 1].reg;
                qjs_wjit_emit_inst(cc, WJIT_OP_DEFINE_FIELD, 0, oreg, vreg, atom, pos, cc->cur_sp,
                                   QJS_WJIT_F_KEEP_OBJ, 0);
                pos += sz;
                break;
            }
            case OP_get_array_el: {
                uint8_t b2 = 0, b1 = 0;
                uint8_t ireg = qjs_wjit_pop_borrow_ok(cc, &b2);
                if (cc->elide_args_loc >= 0 && cc->cur_sp >= 1u &&
                    cc->vstack[cc->cur_sp - 1u].is_borrowed == 2u) {
                    cc->cur_sp--;
                    uint8_t areg = cc->arg_count + (uint8_t)cc->elide_args_loc;
                    uint32_t packed =
                        (uint32_t)cc->elide_args_loc | ((uint32_t)cc->elide_args_mapped << 16);
                    uint8_t fl = b2 ? QJS_WJIT_F_BORROW_S1 : 0u;
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    uint32_t flen = 0;
                    if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                        qjs_wjit_emit_inst(
                            cc, WJIT_OP_ARGS_GET, (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), ireg, areg,
                            packed, pos, cc->cur_sp, (uint8_t)(fl | QJS_WJIT_F_DST_OLD), 0);
                        pos += sz + flen;
                    } else {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_GET, dreg, ireg, areg, packed, pos,
                                           cc->cur_sp, fl, 0);
                        qjs_wjit_push_owned(cc, dreg);
                        pos += sz;
                    }
                    break;
                }
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl =
                    (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                uint32_t flen = 0;
                if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                    qjs_wjit_emit_inst(cc, WJIT_OP_GET_ARRAY_EL,
                                       (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), oreg, ireg, 0, pos,
                                       cc->cur_sp, (uint8_t)(fl | QJS_WJIT_F_DST_OLD), 0);
                    pos += sz + flen;
                } else {
                    qjs_wjit_emit_inst(cc, WJIT_OP_GET_ARRAY_EL, dreg, oreg, ireg, 0, pos,
                                       cc->cur_sp, fl, 0);
                    qjs_wjit_push_owned(cc, dreg);
                    pos += sz;
                }
                break;
            }
            case OP_get_array_el2: {
                /* obj idx -> obj val */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t b2 = 0;
                uint8_t ireg = qjs_wjit_pop_borrow_ok(cc, &b2);
                uint8_t oreg = cc->vstack[cc->cur_sp - 1].reg;
                uint8_t fl = (uint8_t)(QJS_WJIT_F_KEEP_OBJ | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_ARRAY_EL2, dreg, oreg, ireg, 0, pos, cc->cur_sp,
                                   fl, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_put_array_el: {
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t b2 = 0, b1 = 0;
                uint8_t ireg = qjs_wjit_pop_borrow_ok(cc, &b2);
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl =
                    (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) | (b2 ? QJS_WJIT_F_BORROW_S2 : 0u));
                /* Note: oreg stored in dst (with BORROW in high bit!), ireg in s1, vreg in s2! */
                qjs_wjit_emit_inst(cc, WJIT_OP_PUT_ARRAY_EL, oreg, ireg, vreg, 0, pos, cc->cur_sp,
                                   fl, 0);
                pos += sz;
                break;
            }
            case OP_define_array_el: {
                /* obj idx val -> obj idx */
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t vreg = qjs_wjit_pop_owned(cc, pos);
                uint8_t ireg = cc->vstack[cc->cur_sp - 1].reg | QJS_WJIT_REG_BORROW;
                uint8_t oreg = cc->vstack[cc->cur_sp - 2].reg | QJS_WJIT_REG_BORROW;
                qjs_wjit_emit_inst(cc, WJIT_OP_DEF_ARRAY_EL, oreg, ireg, vreg, 0, pos, cc->cur_sp,
                                   QJS_WJIT_F_KEEP_OBJ | QJS_WJIT_F_BORROW_S2, 0);
                pos += sz;
                break;
            }
            case OP_get_length: {
                if (cc->elide_args_loc >= 0 && cc->cur_sp >= 1u &&
                    cc->vstack[cc->cur_sp - 1u].is_borrowed == 2u) {
                    cc->cur_sp--;
                    uint8_t areg = cc->arg_count + (uint8_t)cc->elide_args_loc;
                    uint32_t packed =
                        (uint32_t)cc->elide_args_loc | ((uint32_t)cc->elide_args_mapped << 16);
                    uint8_t dreg = cc->stack_base + cc->cur_sp;
                    uint32_t flen = 0;
                    if (qjs_wjit_try_fuse_put_loc(cc, pos + sz, end, &dreg, &flen)) {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_LENGTH,
                                           (uint8_t)(dreg | QJS_WJIT_REG_OVERWR), areg, 0, packed,
                                           pos, cc->cur_sp, QJS_WJIT_F_DST_OLD, 0);
                        pos += sz + flen;
                    } else {
                        qjs_wjit_emit_inst(cc, WJIT_OP_ARGS_LENGTH, dreg, areg, 0, packed, pos,
                                           cc->cur_sp, 0, 0);
                        qjs_wjit_push_owned(cc, dreg);
                        pos += sz;
                    }
                    break;
                }
                uint8_t b1 = 0;
                uint8_t oreg = qjs_wjit_pop_borrow_ok(cc, &b1);
                uint8_t fl = b1 ? QJS_WJIT_F_BORROW_S1 : 0u;
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_GET_LENGTH, dreg, oreg, 0, JS_ATOM_length, pos,
                                   cc->cur_sp, fl, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_object: {
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_NEW_OBJECT, dreg, 0, 0, 0, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_fclosure8:
            case OP_fclosure: {
                uint32_t cidx = (op == OP_fclosure8) ? cc->bc[pos + 1] : get_u32(cc->bc + pos + 1);
                if (cidx >= (uint32_t)b->cpool_count) {
                    free(cc);
                    return NULL;
                }
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_FCLOSURE, dreg, 0, 0, cidx, pos, cc->cur_sp, 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_special_object: {
                uint8_t kind = cc->bc[pos + 1];
                if (kind != OP_SPECIAL_OBJECT_THIS_FUNC && kind != OP_SPECIAL_OBJECT_NEW_TARGET &&
                    kind != OP_SPECIAL_OBJECT_ARGUMENTS && kind != OP_SPECIAL_OBJECT_HOME_OBJECT) {
                    if (bi == 0 && pos == 0) {
                        free(cc);
                        return NULL;
                    }
                    qjs_wjit_flush_vstack(cc, pos);
                    qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                    bb_terminated = true;
                    pos = end;
                    break;
                }
                uint8_t dreg = cc->stack_base + cc->cur_sp;
                qjs_wjit_emit_inst(cc, WJIT_OP_SPECIAL_OBJ, dreg, 0, 0, kind, pos, cc->cur_sp, 0,
                                   0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_array_from: {
                uint16_t argc_a = get_u16(cc->bc + pos + 1);
                qjs_wjit_flush_vstack(cc, pos);
                cc->cur_sp -= (uint8_t)argc_a;
                uint8_t bslot = cc->cur_sp;
                uint8_t dreg = cc->stack_base + bslot;
                uint32_t desc = WJIT_OP_ARRAY_FROM | ((uint32_t)argc_a << 8) | (sz << 24);
                qjs_wjit_emit_inst(cc, WJIT_OP_ARRAY_FROM, dreg, cc->stack_base + bslot,
                                   (uint8_t)argc_a, desc, pos, bslot, 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }

            /* Function Calls */
            case OP_call0:
            case OP_call1:
            case OP_call2:
            case OP_call3:
            case OP_call:
            case OP_call_method: {
                uint16_t argc_c = (op >= OP_call0 && op <= OP_call3) ? (op - OP_call0)
                                                                     : get_u16(cc->bc + pos + 1);
                bool is_method = (op == OP_call_method);
                uint8_t tot_pop = (uint8_t)(argc_c + (is_method ? 2u : 1u));
                if (tot_pop > 64u) {
                    qjs_wjit_flush_vstack(cc, pos);
                    qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                    bb_terminated = true;
                    pos = end;
                    break;
                }
                qjs_wjit_flush_vstack(cc, pos);
                cc->cur_sp -= tot_pop;
                uint8_t bslot = cc->cur_sp;
                uint8_t dreg = cc->stack_base + bslot;
                uint32_t desc =
                    WJIT_OP_CALL | (is_method ? 0x80u : 0u) | ((uint32_t)argc_c << 8) | (sz << 24);
                /* Note: pass total_depth = bslot + tot_pop in pc_map so on exception all unfreed
                 * call arguments on stack_buf are properly unwound and freed! */
                qjs_wjit_emit_inst(cc, WJIT_OP_CALL, dreg, cc->stack_base + bslot, tot_pop, desc,
                                   pos, (uint8_t)(bslot + tot_pop),
                                   is_method ? QJS_WJIT_F_METHOD : 0u, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_call_constructor: {
                uint16_t argc_c = get_u16(cc->bc + pos + 1);
                uint8_t tot_pop = (uint8_t)(argc_c + 2u);
                if (tot_pop > 64u) {
                    qjs_wjit_flush_vstack(cc, pos);
                    qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                    bb_terminated = true;
                    pos = end;
                    break;
                }
                qjs_wjit_flush_vstack(cc, pos);
                cc->cur_sp -= tot_pop;
                uint8_t bslot = cc->cur_sp;
                uint8_t dreg = cc->stack_base + bslot;
                uint32_t desc = WJIT_OP_CALL_CTOR | ((uint32_t)argc_c << 8) | (sz << 24);
                qjs_wjit_emit_inst(cc, WJIT_OP_CALL_CTOR, dreg, cc->stack_base + bslot, tot_pop,
                                   desc, pos, (uint8_t)(bslot + tot_pop), 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }
            case OP_apply: {
                uint16_t magic = get_u16(cc->bc + pos + 1);
                qjs_wjit_flush_vstack(cc, pos);
                cc->cur_sp -= 3u;
                uint8_t bslot = cc->cur_sp;
                uint8_t dreg = cc->stack_base + bslot;
                uint32_t desc = WJIT_OP_APPLY | ((uint32_t)magic << 8) | (sz << 24);
                qjs_wjit_emit_inst(cc, WJIT_OP_APPLY, dreg, cc->stack_base + bslot, 3u, desc, pos,
                                   (uint8_t)(bslot + 3u), 0, 0);
                qjs_wjit_push_owned(cc, dreg);
                pos += sz;
                break;
            }

            /* Branches & Returns */
            case OP_if_false8:
            case OP_if_false:
            case OP_if_true8:
            case OP_if_true: {
                int32_t btgt = 0;
                bool buncond = false;
                if (!qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &btgt, &buncond) || btgt < 0 ||
                    (uint32_t)btgt >= cc->bc_len || cc->pc_to_bb[btgt] < 0) {
                    free(cc);
                    return NULL;
                }
                uint16_t tbb = (uint16_t)cc->pc_to_bb[btgt];
                uint8_t b1 = 0;
                uint8_t s1 = qjs_wjit_pop_borrow_ok(cc, &b1);
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t fl = (uint8_t)((b1 ? QJS_WJIT_F_BORROW_S1 : 0u) |
                                       ((tbb <= bi) ? QJS_WJIT_F_BACKEDGE : 0u));
                uint8_t wop =
                    (op == OP_if_false8 || op == OP_if_false) ? WJIT_OP_BR_FALSE : WJIT_OP_BR_TRUE;
                qjs_wjit_emit_inst(cc, wop, 0, s1, 0, 0, pos, cc->cur_sp, fl, (uint16_t)(tbb + 1u));
                pos += sz;
                break;
            }
            case OP_goto8:
            case OP_goto16:
            case OP_goto: {
                int32_t btgt = 0;
                bool buncond = false;
                if (!qjs_wjit_branch_target(cc->bc, pos, cc->bc_len, &btgt, &buncond) || btgt < 0 ||
                    (uint32_t)btgt >= cc->bc_len || cc->pc_to_bb[btgt] < 0) {
                    free(cc);
                    return NULL;
                }
                uint16_t tbb = (uint16_t)cc->pc_to_bb[btgt];
                qjs_wjit_flush_vstack(cc, pos);
                uint8_t fl = (tbb <= bi) ? QJS_WJIT_F_BACKEDGE : 0u;
                qjs_wjit_emit_inst(cc, WJIT_OP_JUMP, 0, 0, 0, 0, pos, cc->cur_sp, fl,
                                   (uint16_t)(tbb + 1u));
                bb_terminated = true;
                pos += sz;
                break;
            }
            case OP_return: {
                uint8_t r = qjs_wjit_pop_owned(cc, pos);
                qjs_wjit_flush_vstack(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_RET, 0, r, 0, 0, pos, cc->cur_sp, 0, 0);
                bb_terminated = true;
                pos += sz;
                break;
            }
            case OP_return_undef: {
                qjs_wjit_flush_vstack(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_RET_UNDEF, 0, 0, 0, 0, pos, cc->cur_sp, 0, 0);
                bb_terminated = true;
                pos += sz;
                break;
            }

            /* Cold or tail-call opcodes: clean deoptimization to qjs_wasm_hot_loop */
            default: {
                if (bi == 0 && pos == 0) {
                    /* Do not compile functions whose very first opcode immediately deopts. */
                    free(cc);
                    return NULL;
                }
                for (uint8_t k = 0; k < cc->cur_sp; k++) {
                    if (cc->vstack[k].is_borrowed == 2u) {
                        free(cc);
                        return NULL;
                    }
                }
                qjs_wjit_flush_vstack(cc, pos);
                qjs_wjit_emit_inst(cc, WJIT_OP_DEOPT, 0, 0, 0, pos, pos, cc->cur_sp, 0, 0);
                bb_terminated = true;
                pos = end;
                break;
            }
            }
        }
        if (!bb_terminated)
            qjs_wjit_flush_vstack(cc, end);
        cc->bbs[bi].ir_end = cc->ir_count;
    }

    if (cc->overflow || cc->ir_count == 0) {
        free(cc);
        return NULL;
    }

    /* Resolve BB jump targets to exact IR indices. */
    for (uint16_t i = 0; i < cc->ir_count; i++) {
        uint16_t tbp1 = cc->bb_jump_fix[i];
        if (tbp1 != 0) {
            uint16_t tbb = tbp1 - 1u;
            cc->ir[i].imm = ((uint32_t)tbb << 16) | (uint32_t)cc->bbs[tbb].ir_start;
        }
    }

    /* Pack everything into a single contiguous runtime slab (zero fragmentation). */
    size_t sz_fn = (sizeof(QJSWjitFunc) + 7u) & ~7u;
    size_t sz_ir = (sizeof(QJSWjitInst) * (size_t)cc->ir_count + 7u) & ~7u;
    size_t sz_pm = (sizeof(uint32_t) * (size_t)cc->ir_count + 7u) & ~7u;
    size_t sz_bb = (sizeof(QJSWjitBB) * (size_t)cc->bb_count + 7u) & ~7u;
    size_t sz_i64 = sizeof(uint64_t) * (size_t)cc->imm64_count;
    uint8_t *slab = (uint8_t *)malloc(sz_fn + sz_ir + sz_pm + sz_bb + sz_i64);
    if (!slab) {
        free(cc);
        return NULL;
    }

    QJSWjitFunc *fn = (QJSWjitFunc *)slab;
    fn->b = b;
    fn->ir = (QJSWjitInst *)(slab + sz_fn);
    fn->pc_map = (uint32_t *)(slab + sz_fn + sz_ir);
    fn->bbs = (QJSWjitBB *)(slab + sz_fn + sz_ir + sz_pm);
    fn->imm64_pool = cc->imm64_count ? (uint64_t *)(slab + sz_fn + sz_ir + sz_pm + sz_bb) : NULL;
    fn->ir_count = cc->ir_count;
    fn->bb_count = cc->bb_count;
    fn->imm64_count = cc->imm64_count;
    fn->arg_count = cc->arg_count;
    fn->var_count = cc->var_count;
    fn->stack_base = cc->stack_base;
    fn->total_regs = cc->total_regs;
    fn->structured_ok = structured_ok ? 1u : 0u;
    fn->has_var_refs = cc->has_var_refs;
    fn->backedges = (backedges > 255u) ? 255u : (uint8_t)backedges;
    fn->l2_state = 0;
    fn->elide_args_loc = cc->elide_args_loc;
    fn->elide_args_end = cc->elide_args_end;
    fn->elide_args_mapped = cc->elide_args_mapped;
    fn->deopt_count = 0;
    fn->l1_work = 0;
    fn->l2_promote_work = 131072u;
    fn->l2_table_idx = 0;
    fn->uid = qjs_wjit_next_uid++;

    memcpy(fn->ir, cc->ir, sizeof(QJSWjitInst) * (size_t)cc->ir_count);
    memcpy(fn->pc_map, cc->pc_map, sizeof(uint32_t) * (size_t)cc->ir_count);
    memcpy(fn->bbs, cc->bbs, sizeof(QJSWjitBB) * (size_t)cc->bb_count);
    if (cc->imm64_count)
        memcpy(fn->imm64_pool, cc->imm64_pool, sz_i64);

    free(cc);
    return fn;
}

/* ============================================================================
 * Layer 1: Zero-Call, Zero-Shadow-Stack 64-bit Register-IR Nano-Loop
 * ============================================================================ */

enum {
    WJIT_L1_ACT_NONE = 0,
    WJIT_L1_ACT_FREE_OLD_AND_CONT = 1,
    WJIT_L1_ACT_FREE_REG_AND_CONT = 2,
    WJIT_L1_ACT_POLL = 3,
    WJIT_L1_ACT_CLOSE_LOC = 4,
    WJIT_L1_ACT_BINOP = 5,
    WJIT_L1_ACT_UNOP = 6,
    WJIT_L1_ACT_GET_FIELD = 7,
    WJIT_L1_ACT_PUT_FIELD = 8,
    WJIT_L1_ACT_ARRAY_GET = 9,
    WJIT_L1_ACT_ARRAY_PUT = 10,
    WJIT_L1_ACT_GLOBAL = 11,
    WJIT_L1_ACT_CALL = 12,
    WJIT_L1_ACT_BR_BOOL = 13,
    WJIT_L1_ACT_BR_CMP = 14,
    WJIT_L1_ACT_DEBUGGER = 15,
};

typedef struct QJSWjitL1State {
    uint32_t ir_pc;
    uint32_t action;
    uint32_t aux0;
    uint32_t aux1;
    JSValue val0;
    JSValue val1;
    JSValue val2;
    uint8_t dst_reg;
    uint8_t dst_overwr;
    JSValue regs[QJS_WJIT_MAX_REGS];
} QJSWjitL1State;

/* Leaf execution loop: ZERO `call` / `call_indirect` instructions, ZERO address-taken
 * local variables -> Cranelift & TurboFan keep all pointers/counters in hardware GPRs
 * with zero Wasm shadow-stack frame! */
static __attribute__((noinline)) int qjs_wjit_exec_l1(QJSWasmFrame *wf, const QJSWjitFunc *fn,
                                                      QJSWjitL1State *st)
{
    JSRuntime *rt = wf->rt;
    JSContext *ctx = wf->ctx;
    JSFunctionBytecode *b = wf->b;
    const QJSWjitInst *ir = fn->ir;
    const uint32_t *pc_map = fn->pc_map;
    const uint64_t *imm64_pool = fn->imm64_pool;
    JSValue *regs = st->regs;
    JSVarRef **var_refs = wf->var_refs;
    uint32_t pc = st->ir_pc;

#define L1_DEC_OR_YIELD_FREE(v_, next_pc_)                                                         \
    do {                                                                                           \
        JSValue _fv = (v_);                                                                        \
        if (_fv >= QJS_WASM_RC_MIN_VAL) {                                                          \
            void *_fp = JS_VALUE_GET_PTR(_fv);                                                     \
            if (unlikely(--JS_REF_COUNT(_fp) <= 0)) {                                              \
                st->ir_pc = (next_pc_);                                                            \
                st->action = WJIT_L1_ACT_FREE_REG_AND_CONT;                                        \
                st->val0 = _fv;                                                                    \
                return QJS_WJIT_RET_HELPER;                                                        \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define L1_STORE_DST(raw_dst_, new_v_, next_pc_)                                                   \
    do {                                                                                           \
        uint32_t _d = (raw_dst_);                                                                  \
        JSValue _nv = (new_v_);                                                                    \
        uint32_t _di = _d & QJS_WJIT_REG_MASK;                                                     \
        if (_d & QJS_WJIT_REG_OVERWR) {                                                            \
            JSValue _old = regs[_di];                                                              \
            regs[_di] = _nv;                                                                       \
            if (_old >= QJS_WASM_RC_MIN_VAL) {                                                     \
                void *_op = JS_VALUE_GET_PTR(_old);                                                \
                if (unlikely(--JS_REF_COUNT(_op) <= 0)) {                                          \
                    st->ir_pc = (next_pc_);                                                        \
                    st->action = WJIT_L1_ACT_FREE_OLD_AND_CONT;                                    \
                    st->val0 = _old;                                                               \
                    return QJS_WJIT_RET_HELPER;                                                    \
                }                                                                                  \
            }                                                                                      \
        } else {                                                                                   \
            regs[_di] = _nv;                                                                       \
        }                                                                                          \
    } while (0)

    for (;;) {
        QJSWjitInst ins = ir[pc];
        uint32_t next_pc = pc + 1u;
        switch (ins.op) {
        case WJIT_OP_NOP:
            pc = next_pc;
            continue;
        case WJIT_OP_MOV: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_MOV_DUP: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (v >= QJS_WASM_RC_MIN_VAL)
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_FREE_REG: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            L1_DEC_OR_YIELD_FREE(v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_CONST_I32: {
            JSValue v = (JSValue)(uint32_t)ins.imm;
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_CONST_TAG: {
            JSValue v = JS_MKVAL((int32_t)ins.imm, (int32_t)ins.s2);
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_CONST_CPOOL: {
            JSValue v = ins.s1 ? imm64_pool[ins.imm] : b->cpool[ins.imm];
            if (v >= QJS_WASM_RC_MIN_VAL)
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_PUSH_THIS: {
            JSValue tv = wf->this_obj;
            if (likely(b->is_strict_mode || JS_VALUE_GET_TAG(tv) == JS_TAG_OBJECT)) {
                if (tv >= QJS_WASM_RC_MIN_VAL)
                    JS_REF_COUNT(JS_VALUE_GET_PTR(tv))++;
                regs[ins.dst & QJS_WJIT_REG_MASK] = tv;
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            return QJS_WJIT_RET_DEOPT;
        }
        case WJIT_OP_GET_LOC_CHK: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (unlikely(JS_IsUninitialized(v)))
                goto yield_unop;
            if (v >= QJS_WASM_RC_MIN_VAL)
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
            regs[ins.dst & QJS_WJIT_REG_MASK] = v;
            pc = next_pc;
            continue;
        }
        case WJIT_OP_PUT_LOC_CHK: {
            uint32_t di = ins.dst & QJS_WJIT_REG_MASK;
            if (unlikely(JS_IsUninitialized(regs[di]))) {
                /* Free incoming value before throwing TDZ ReferenceError */
                JSValue nv = regs[ins.s1 & QJS_WJIT_REG_MASK];
                regs[ins.s1 & QJS_WJIT_REG_MASK] = JS_UNDEFINED;
                st->ir_pc = pc;
                st->action = WJIT_L1_ACT_UNOP;
                st->aux0 = WJIT_OP_PUT_LOC_CHK;
                st->aux1 = ins.imm;
                st->val0 = nv;
                st->dst_reg = 0xffu;
                return QJS_WJIT_RET_HELPER;
            }
            JSValue nv = regs[ins.s1 & QJS_WJIT_REG_MASK];
            L1_STORE_DST(ins.dst, nv, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_GET_VAR_REF: {
            JSValue v = *var_refs[ins.imm]->pvalue;
            if (unlikely(ins.s2 && JS_IsUninitialized(v)))
                goto yield_unop;
            if (v >= QJS_WASM_RC_MIN_VAL)
                JS_REF_COUNT(JS_VALUE_GET_PTR(v))++;
            L1_STORE_DST(ins.dst, v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_PUT_VAR_REF: {
            JSValue *pv = var_refs[ins.imm]->pvalue;
            JSValue old_v = *pv;
            if (unlikely((ins.s2 & 1u) && JS_IsUninitialized(old_v)))
                goto yield_unop;
            JSValue nv = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (ins.s2 & 2u) {
                if (nv >= QJS_WASM_RC_MIN_VAL)
                    JS_REF_COUNT(JS_VALUE_GET_PTR(nv))++;
            }
            *pv = nv;
            L1_DEC_OR_YIELD_FREE(old_v, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_CLOSE_LOC: {
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_CLOSE_LOC;
            st->aux0 = ins.imm;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_INC_LOC: {
            uint32_t di = ins.dst & QJS_WJIT_REG_MASK;
            JSValue v = regs[di];
            if (likely((v >> 32) == 0 && (int32_t)v != INT32_MAX)) {
                regs[di] = (JSValue)(uint32_t)((int32_t)v + 1);
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_UNOP;
            st->aux0 = WJIT_OP_INC | (QJS_WJIT_F_BORROW_S1 << 8);
            st->aux1 = 0;
            st->val0 = v;
            st->dst_reg = (uint8_t)di;
            st->dst_overwr = 1;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_DEC_LOC: {
            uint32_t di = ins.dst & QJS_WJIT_REG_MASK;
            JSValue v = regs[di];
            if (likely((v >> 32) == 0 && (int32_t)v != INT32_MIN)) {
                regs[di] = (JSValue)(uint32_t)((int32_t)v - 1);
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_UNOP;
            st->aux0 = WJIT_OP_DEC | (QJS_WJIT_F_BORROW_S1 << 8);
            st->aux1 = 0;
            st->val0 = v;
            st->dst_reg = (uint8_t)di;
            st->dst_overwr = 1;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_ADD: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int64_t r = (int64_t)(int32_t)a + (int64_t)(int32_t)bv;
                JSValue rv = likely(r == (int32_t)r) ? (JSValue)(uint32_t)(int32_t)r
                                                     : __JS_NewFloat64((double)r);
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                JSValue rv = __JS_NewFloat64(qjs_wasm_num_to_f64(a) + qjs_wasm_num_to_f64(bv));
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_SUB: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int64_t r = (int64_t)(int32_t)a - (int64_t)(int32_t)bv;
                JSValue rv = likely(r == (int32_t)r) ? (JSValue)(uint32_t)(int32_t)r
                                                     : __JS_NewFloat64((double)r);
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                JSValue rv = __JS_NewFloat64(qjs_wasm_num_to_f64(a) - qjs_wasm_num_to_f64(bv));
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_MUL: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int64_t r = (int64_t)(int32_t)a * (int64_t)(int32_t)bv;
                if (likely(r == (int32_t)r && (r != 0 || ((int32_t)a | (int32_t)bv) >= 0))) {
                    L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(int32_t)r, next_pc);
                    pc = next_pc;
                    continue;
                }
                JSValue rv = __JS_NewFloat64((double)(int32_t)a * (double)(int32_t)bv);
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                JSValue rv = __JS_NewFloat64(qjs_wasm_num_to_f64(a) * qjs_wasm_num_to_f64(bv));
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_DIV: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                JSValue rv = js_number(qjs_wasm_num_to_f64(a) / qjs_wasm_num_to_f64(bv));
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_MOD: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0 && (int32_t)a >= 0 && (int32_t)bv > 0)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)((int32_t)a % (int32_t)bv), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_ADD_I32_WRAP: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                L1_STORE_DST(ins.dst, (JSValue)((uint32_t)a + (uint32_t)bv), next_pc);
                pc = next_pc;
                continue;
            }
            if (qjs_wasm_is_num(a) && qjs_wasm_is_num(bv)) {
                double d = qjs_wasm_num_to_f64(a) + qjs_wasm_num_to_f64(bv);
                if (likely(d >= -2147483648.0 && d <= 2147483647.0)) {
                    L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(int32_t)d, next_pc);
                    pc = next_pc;
                    continue;
                }
            }
            goto yield_binop;
        }
        case WJIT_OP_SUB_I32_WRAP: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                L1_STORE_DST(ins.dst, (JSValue)((uint32_t)a - (uint32_t)bv), next_pc);
                pc = next_pc;
                continue;
            }
            if (qjs_wasm_is_num(a) && qjs_wasm_is_num(bv)) {
                double d = qjs_wasm_num_to_f64(a) - qjs_wasm_num_to_f64(bv);
                if (likely(d >= -2147483648.0 && d <= 2147483647.0)) {
                    L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(int32_t)d, next_pc);
                    pc = next_pc;
                    continue;
                }
            }
            goto yield_binop;
        }
        case WJIT_OP_MUL_I32_WRAP: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int64_t p64 = (int64_t)(int32_t)a * (int64_t)(int32_t)bv;
                if (likely((uint64_t)(p64 + (INT64_C(1) << 53)) <= (UINT64_C(1) << 54))) {
                    L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(int32_t)p64, next_pc);
                    pc = next_pc;
                    continue;
                }
            }
            goto yield_binop;
        }
        case WJIT_OP_SHL:
        case WJIT_OP_SAR:
        case WJIT_OP_SHR:
        case WJIT_OP_AND:
        case WJIT_OP_OR:
        case WJIT_OP_XOR: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(qjs_wasm_is_fast_i32_num(a) && qjs_wasm_is_fast_i32_num(bv))) {
                int32_t ia = qjs_wasm_fast_num_to_i32(a);
                int32_t ib = qjs_wasm_fast_num_to_i32(bv);
                JSValue rv;
                if (ins.op == WJIT_OP_AND)
                    rv = (JSValue)(uint32_t)(ia & ib);
                else if (ins.op == WJIT_OP_OR)
                    rv = (JSValue)(uint32_t)(ia | ib);
                else if (ins.op == WJIT_OP_XOR)
                    rv = (JSValue)(uint32_t)(ia ^ ib);
                else if (ins.op == WJIT_OP_SHL)
                    rv = (JSValue)((uint32_t)ia << ((uint32_t)ib & 31u));
                else if (ins.op == WJIT_OP_SAR)
                    rv = (JSValue)(uint32_t)(ia >> ((uint32_t)ib & 31u));
                else {
                    uint32_t ur = (uint32_t)ia >> ((uint32_t)ib & 31u);
                    rv = likely((int32_t)ur >= 0) ? (JSValue)ur : __JS_NewFloat64((double)ur);
                }
                L1_STORE_DST(ins.dst, rv, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }
        case WJIT_OP_POW:
        case WJIT_OP_IN:
        case WJIT_OP_INSTANCEOF:
            goto yield_binop;

        case WJIT_OP_NOT: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(qjs_wasm_is_fast_i32_num(a))) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(~qjs_wasm_fast_num_to_i32(a)), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_NEG: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely((a >> 32) == 0 && (int32_t)a != 0 && (int32_t)a != INT32_MIN)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)(-(int32_t)a), next_pc);
                pc = next_pc;
                continue;
            }
            if (qjs_wasm_is_float64(a)) {
                L1_STORE_DST(ins.dst, __JS_NewFloat64(-JS_VALUE_GET_FLOAT64(a)), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_PLUS: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(qjs_wasm_is_num(a))) {
                L1_STORE_DST(ins.dst, a, next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_INC: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely((a >> 32) == 0 && (int32_t)a != INT32_MAX)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)((int32_t)a + 1), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_DEC: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely((a >> 32) == 0 && (int32_t)a != INT32_MIN)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)((int32_t)a - 1), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }

        /* Comparisons */
        case WJIT_OP_LT:
        case WJIT_OP_LTE:
        case WJIT_OP_GT:
        case WJIT_OP_GTE: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            int c;
            if (likely(((a | bv) >> 32) == 0)) {
                int32_t ia = (int32_t)a, ib = (int32_t)bv;
                c = (ins.op == WJIT_OP_LT)    ? (ia < ib)
                    : (ins.op == WJIT_OP_LTE) ? (ia <= ib)
                    : (ins.op == WJIT_OP_GT)  ? (ia > ib)
                                              : (ia >= ib);
            } else if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                double da = qjs_wasm_num_to_f64(a), db = qjs_wasm_num_to_f64(bv);
                c = (ins.op == WJIT_OP_LT)    ? (da < db)
                    : (ins.op == WJIT_OP_LTE) ? (da <= db)
                    : (ins.op == WJIT_OP_GT)  ? (da > db)
                                              : (da >= db);
            } else {
                goto yield_binop;
            }
            L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, c), next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_STRICT_EQ:
        case WJIT_OP_STRICT_NEQ: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            int c;
            if (likely(((a | bv) >> 32) == 0)) {
                c = ((int32_t)a == (int32_t)bv);
            } else if (qjs_wasm_is_num(a) && qjs_wasm_is_num(bv)) {
                c = (qjs_wasm_num_to_f64(a) == qjs_wasm_num_to_f64(bv));
            } else {
                uint32_t t1 = (uint32_t)JS_VALUE_GET_TAG(a);
                uint32_t t2 = (uint32_t)JS_VALUE_GET_TAG(bv);
                if (t1 == t2 && (t1 == (uint32_t)JS_TAG_OBJECT || t1 == (uint32_t)JS_TAG_BOOL ||
                                 t1 == (uint32_t)JS_TAG_NULL || t1 == (uint32_t)JS_TAG_UNDEFINED ||
                                 t1 == (uint32_t)JS_TAG_SYMBOL)) {
                    c = (a == bv);
                } else if (t1 != t2 && t1 != (uint32_t)JS_TAG_STRING &&
                           t2 != (uint32_t)JS_TAG_STRING && t1 != (uint32_t)JS_TAG_STRING_ROPE &&
                           t2 != (uint32_t)JS_TAG_STRING_ROPE && t1 != (uint32_t)JS_TAG_BIG_INT &&
                           t2 != (uint32_t)JS_TAG_BIG_INT && t1 != (uint32_t)JS_TAG_SHORT_BIG_INT &&
                           t2 != (uint32_t)JS_TAG_SHORT_BIG_INT) {
                    c = 0;
                } else {
                    goto yield_binop;
                }
                if (!(ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(a)) <= 0))
                        goto yield_binop_restore_a;
                }
                if (!(ins.s2 & QJS_WJIT_REG_BORROW) && bv >= QJS_WASM_RC_MIN_VAL) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(bv)) <= 0)) {
                        if (!(ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL)
                            JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                        JS_REF_COUNT(JS_VALUE_GET_PTR(bv))++;
                        goto yield_binop;
                    }
                }
                if (ins.op == WJIT_OP_STRICT_NEQ)
                    c ^= 1;
                L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, c), next_pc);
                pc = next_pc;
                continue;
            yield_binop_restore_a:
                JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                goto yield_binop;
            }
            if (ins.op == WJIT_OP_STRICT_NEQ)
                c ^= 1;
            L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, c), next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_EQ:
        case WJIT_OP_NEQ: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(((a | bv) >> 32) == 0)) {
                int c = ((int32_t)a == (int32_t)bv) ^ (ins.op == WJIT_OP_NEQ);
                L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, c), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_binop;
        }

        case WJIT_OP_LNOT: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t tag = (uint32_t)(a >> 32);
            if (likely(tag <= (uint32_t)JS_TAG_UNDEFINED)) {
                L1_STORE_DST(ins.dst, JS_MKVAL(JS_TAG_BOOL, ((int32_t)a != 0) ? 0 : 1), next_pc);
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_IS_UNDEF:
        case WJIT_OP_IS_NULL:
        case WJIT_OP_IS_UNDEF_OR_NULL: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            int res = (ins.op == WJIT_OP_IS_UNDEF)  ? (a == JS_UNDEFINED)
                      : (ins.op == WJIT_OP_IS_NULL) ? (a == JS_NULL)
                                                    : (a == JS_UNDEFINED || a == JS_NULL);
            regs[ins.dst & QJS_WJIT_REG_MASK] = JS_MKVAL(JS_TAG_BOOL, res);
            if (!(ins.s1 & QJS_WJIT_REG_BORROW))
                L1_DEC_OR_YIELD_FREE(a, next_pc);
            pc = next_pc;
            continue;
        }
        case WJIT_OP_TO_OBJECT: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(JS_VALUE_GET_TAG(a) == JS_TAG_OBJECT)) {
                if (ins.s1 & QJS_WJIT_REG_BORROW)
                    JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                regs[ins.dst & QJS_WJIT_REG_MASK] = a;
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_CHECK_OBJ: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(!JS_IsUndefined(a) && !JS_IsNull(a))) {
                if (ins.s1 & QJS_WJIT_REG_BORROW) {
                    if (a >= QJS_WASM_RC_MIN_VAL)
                        JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                }
                regs[ins.dst & QJS_WJIT_REG_MASK] = a;
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_TO_PROPKEY: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t kt = (uint32_t)JS_VALUE_GET_TAG(a);
            if (likely(kt == JS_TAG_INT || kt == JS_TAG_STRING || kt == JS_TAG_SYMBOL)) {
                if ((ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL)
                    JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                regs[ins.dst & QJS_WJIT_REG_MASK] = a;
                pc = next_pc;
                continue;
            }
            goto yield_unop;
        }
        case WJIT_OP_TYPEOF:
        case WJIT_OP_TYPEOF_IS_UNDEF:
        case WJIT_OP_TYPEOF_IS_FUNC:
        case WJIT_OP_NEW_OBJECT:
        case WJIT_OP_FCLOSURE:
        case WJIT_OP_SPECIAL_OBJ:
            goto yield_unop;

        /* Globals */
        case WJIT_OP_GET_GLOBAL: {
#ifdef QJS_PROPERTY_IC
            JSPropertyIC *ic = b->property_ic;
            if (likely(js_property_ic_is_ptr(ic) && rt->property_ic_mode == 1)) {
                uint32_t pos = QJS_WJIT_PCMAP_PC(pc_map[pc]) >> 2;
                if (likely(pos < ic->map_count)) {
                    uintptr_t entry = (uintptr_t)ic->map[pos];
                    if (likely(entry & 1u)) {
                        JSValue val = *(JSValue *)(entry & ~(uintptr_t)3u);
                        if (likely(!JS_IsUninitialized(val))) {
                            if (val >= QJS_WASM_RC_MIN_VAL)
                                JS_REF_COUNT(JS_VALUE_GET_PTR(val))++;
                            L1_STORE_DST(ins.dst, val, next_pc);
                            pc = next_pc;
                            continue;
                        }
                    }
                }
            }
#endif
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_GLOBAL;
            st->aux0 = WJIT_OP_GET_GLOBAL | ((uint32_t)ins.s2 << 8);
            st->aux1 = ins.imm;
            st->val0 = JS_UNDEFINED;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_PUT_GLOBAL: {
            JSValue v = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t bfl = (ins.s1 & QJS_WJIT_REG_BORROW) ? (QJS_WJIT_F_BORROW_S1 << 16) : 0u;
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_GLOBAL;
            st->aux0 = WJIT_OP_PUT_GLOBAL | ((uint32_t)ins.s2 << 8) | bfl;
            st->aux1 = ins.imm;
            st->val0 = v;
            st->dst_reg = 0xffu;
            return QJS_WJIT_RET_HELPER;
        }

        /* Property IC */
        case WJIT_OP_GET_FIELD:
        case WJIT_OP_GET_FIELD2: {
            JSValue obj = regs[ins.s1 & QJS_WJIT_REG_MASK];
#ifdef QJS_PROPERTY_IC
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *r = JS_VALUE_GET_OBJ(obj);
                JSPropertyIC *ic = b->property_ic;
                if (likely(!r->is_exotic && js_property_ic_is_ptr(ic) &&
                           rt->property_ic_mode == 1)) {
                    uint32_t pos = QJS_WJIT_PCMAP_PC(pc_map[pc]) >> 2;
                    JSPropertyICSite *s = ic->map[pos];
                    if (likely(s != NULL && !s->megamorphic)) {
                        JSPropertyICWay *w = NULL;
                        if (likely(s->primary.shape == r->shape)) {
                            w = &s->primary;
                        } else if (s->count > 1 && s->secondary) {
                            if (s->secondary[0].shape == r->shape)
                                w = &s->secondary[0];
                            else if (s->count > 2 && s->secondary[1].shape == r->shape)
                                w = &s->secondary[1];
                        }
                        if (likely(w != NULL)) {
                            uint32_t k = w->kind;
                            JSValue val;
                            bool hit = false;
                            if (likely(k == JS_IC_OWN)) {
                                val = r->prop[w->slot].u.value;
                                hit = true;
                            } else if (rt->property_ic_epoch && w->epoch == rt->property_ic_epoch &&
                                       (k == JS_IC_PROTO || k == JS_IC_UNSET)) {
                                val = (k == JS_IC_UNSET) ? JS_UNDEFINED
                                                         : w->holder->prop[w->slot].u.value;
                                hit = true;
                            }
                            if (likely(hit)) {
                                if (val >= QJS_WASM_RC_MIN_VAL)
                                    JS_REF_COUNT(JS_VALUE_GET_PTR(val))++;
                                bool need_free_obj = (ins.op == WJIT_OP_GET_FIELD) &&
                                                     !(ins.s1 & QJS_WJIT_REG_BORROW);
                                if (need_free_obj && unlikely(--JS_REF_COUNT(r) <= 0)) {
                                    /* Store result first, then yield to free `obj`! */
                                    if (ins.dst & QJS_WJIT_REG_OVERWR) {
                                        /* Restore `r` RC and let helper handle rare double-free edge */
                                        JS_REF_COUNT(r)++;
                                        if (val >= QJS_WASM_RC_MIN_VAL)
                                            JS_REF_COUNT(JS_VALUE_GET_PTR(val))--;
                                        goto yield_get_field;
                                    }
                                    regs[ins.dst & QJS_WJIT_REG_MASK] = val;
                                    st->ir_pc = next_pc;
                                    st->action = WJIT_L1_ACT_FREE_REG_AND_CONT;
                                    st->val0 = obj;
                                    return QJS_WJIT_RET_HELPER;
                                }
                                L1_STORE_DST(ins.dst, val, next_pc);
                                pc = next_pc;
                                continue;
                            }
                        }
                    }
                }
            }
#endif
        yield_get_field:
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_GET_FIELD;
            st->aux0 = ins.imm;
            st->aux1 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_PUT_FIELD: {
            JSValue obj = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue val = regs[ins.s2 & QJS_WJIT_REG_MASK];
#ifdef QJS_PROPERTY_IC
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *r = JS_VALUE_GET_OBJ(obj);
                JSPropertyIC *ic = b->property_ic;
                if (likely(!r->is_exotic && js_property_ic_is_ptr(ic) &&
                           rt->property_ic_mode == 1)) {
                    uint32_t pos = QJS_WJIT_PCMAP_PC(pc_map[pc]) >> 2;
                    JSPropertyICSite *s = ic->map[pos];
                    if (likely(s != NULL && !s->megamorphic && s->primary.shape == r->shape &&
                               s->primary.kind == JS_IC_REPLACE)) {
                        JSValue old_v = r->prop[s->primary.slot].u.value;
                        if (!(old_v >= QJS_WASM_RC_MIN_VAL &&
                              JS_REF_COUNT(JS_VALUE_GET_PTR(old_v)) <= 1)) {
                            if (old_v >= QJS_WASM_RC_MIN_VAL)
                                JS_REF_COUNT(JS_VALUE_GET_PTR(old_v))--;
                            r->prop[s->primary.slot].u.value = val;
                            if (!(ins.s1 & QJS_WJIT_REG_BORROW)) {
                                if (unlikely(--JS_REF_COUNT(r) <= 0)) {
                                    st->ir_pc = next_pc;
                                    st->action = WJIT_L1_ACT_FREE_REG_AND_CONT;
                                    st->val0 = obj;
                                    return QJS_WJIT_RET_HELPER;
                                }
                            }
                            pc = next_pc;
                            continue;
                        }
                    }
                }
            }
#endif
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_PUT_FIELD;
            st->aux0 = ins.imm;
            st->aux1 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->val1 = val;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_DEFINE_FIELD: {
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_PUT_FIELD;
            st->aux0 = ins.imm;
            st->aux1 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = regs[ins.s1 & QJS_WJIT_REG_MASK];
            st->val1 = regs[ins.s2 & QJS_WJIT_REG_MASK];
            return QJS_WJIT_RET_HELPER;
        }

        /* Arrays & TypedArrays */
        case WJIT_OP_GET_ARRAY_EL:
        case WJIT_OP_GET_ARRAY_EL2: {
            JSValue obj = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue iv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely(JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT && (iv >> 32) == 0)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                uint32_t idx = (uint32_t)(int32_t)iv;
                uint32_t cid = p->class_id;
                if (likely(idx < p->u.array.count)) {
                    JSValue val;
                    bool hit = false;
                    if (likely(cid == JS_CLASS_ARRAY)) {
                        val = p->u.array.u.values[idx];
                        if (val >= QJS_WASM_RC_MIN_VAL)
                            JS_REF_COUNT(JS_VALUE_GET_PTR(val))++;
                        hit = true;
                    } else if (cid == JS_CLASS_INT32_ARRAY) {
                        val = (JSValue)(uint32_t)p->u.array.u.int32_ptr[idx];
                        hit = true;
                    } else if (cid == JS_CLASS_UINT8_ARRAY || cid == JS_CLASS_UINT8C_ARRAY) {
                        val = (JSValue)(uint32_t)p->u.array.u.uint8_ptr[idx];
                        hit = true;
                    } else if (cid == JS_CLASS_FLOAT64_ARRAY) {
                        val = __JS_NewFloat64(p->u.array.u.double_ptr[idx]);
                        hit = true;
                    }
                    if (likely(hit)) {
                        bool free_obj =
                            (ins.op == WJIT_OP_GET_ARRAY_EL) && !(ins.s1 & QJS_WJIT_REG_BORROW);
                        if (free_obj && unlikely(--JS_REF_COUNT(p) <= 0)) {
                            JS_REF_COUNT(p)++;
                            if (val >= QJS_WASM_RC_MIN_VAL)
                                JS_REF_COUNT(JS_VALUE_GET_PTR(val))--;
                            goto yield_array_get;
                        }
                        L1_STORE_DST(ins.dst, val, next_pc);
                        pc = next_pc;
                        continue;
                    }
                }
            }
        yield_array_get:
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_ARRAY_GET;
            st->aux0 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->val1 = iv;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_PUT_ARRAY_EL: {
            JSValue obj = regs[ins.dst & QJS_WJIT_REG_MASK];
            JSValue iv = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue val = regs[ins.s2 & QJS_WJIT_REG_MASK];
            if (likely((iv >> 32) == 0 && JS_VALUE_GET_TAG(obj) == JS_TAG_OBJECT)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                uint32_t idx = (uint32_t)(int32_t)iv;
                uint32_t cid = p->class_id;
                if (likely(idx < p->u.array.count)) {
                    bool hit = false;
                    if (likely(cid == JS_CLASS_ARRAY)) {
                        JSValue old_v = p->u.array.u.values[idx];
                        if (!(old_v >= QJS_WASM_RC_MIN_VAL &&
                              JS_REF_COUNT(JS_VALUE_GET_PTR(old_v)) <= 1)) {
                            if (old_v >= QJS_WASM_RC_MIN_VAL)
                                JS_REF_COUNT(JS_VALUE_GET_PTR(old_v))--;
                            p->u.array.u.values[idx] = val;
                            hit = true;
                        }
                    } else if (cid == JS_CLASS_INT32_ARRAY && (val >> 32) == 0 &&
                               !typed_array_is_immutable(p)) {
                        p->u.array.u.int32_ptr[idx] = (int32_t)val;
                        hit = true;
                    } else if (cid == JS_CLASS_UINT8_ARRAY && (val >> 32) == 0 &&
                               !typed_array_is_immutable(p)) {
                        p->u.array.u.uint8_ptr[idx] = (uint8_t)(int32_t)val;
                        hit = true;
                    } else if (cid == JS_CLASS_FLOAT64_ARRAY && qjs_wasm_is_num(val) &&
                               !typed_array_is_immutable(p)) {
                        p->u.array.u.double_ptr[idx] = qjs_wasm_num_to_f64(val);
                        hit = true;
                    }
                    if (likely(hit)) {
                        if (!(ins.dst & QJS_WJIT_REG_BORROW))
                            L1_DEC_OR_YIELD_FREE(obj, next_pc);
                        pc = next_pc;
                        continue;
                    }
                }
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_ARRAY_PUT;
            st->aux0 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->val1 = iv;
            st->val2 = val;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_DEF_ARRAY_EL: {
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_ARRAY_PUT;
            st->aux0 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = regs[ins.dst & QJS_WJIT_REG_MASK];
            st->val1 = regs[ins.s1 & QJS_WJIT_REG_MASK];
            st->val2 = regs[ins.s2 & QJS_WJIT_REG_MASK];
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_GET_LENGTH: {
            JSValue obj = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t tag = (uint32_t)JS_VALUE_GET_TAG(obj);
            if (likely(tag == (uint32_t)JS_TAG_OBJECT)) {
                JSObject *p = JS_VALUE_GET_OBJ(obj);
                if (likely(p->class_id == JS_CLASS_ARRAY &&
                           !(get_shape_prop(p->shape)[0].flags & JS_PROP_TMASK))) {
                    JSValue lv = p->prop[0].u.value;
                    if (lv >= QJS_WASM_RC_MIN_VAL)
                        JS_REF_COUNT(JS_VALUE_GET_PTR(lv))++;
                    regs[ins.dst & QJS_WJIT_REG_MASK] = lv;
                    if (!(ins.s1 & QJS_WJIT_REG_BORROW))
                        L1_DEC_OR_YIELD_FREE(obj, next_pc);
                    pc = next_pc;
                    continue;
                }
            } else if (tag == (uint32_t)JS_TAG_STRING) {
                JSString *s = JS_VALUE_GET_STRING(obj);
                regs[ins.dst & QJS_WJIT_REG_MASK] = (JSValue)(uint32_t)s->len;
                if (!(ins.s1 & QJS_WJIT_REG_BORROW))
                    L1_DEC_OR_YIELD_FREE(obj, next_pc);
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_GET_FIELD;
            st->aux0 = JS_ATOM_length;
            st->aux1 = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
            st->val0 = obj;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = 0;
            return QJS_WJIT_RET_HELPER;
        }

        case WJIT_OP_ARGS_LENGTH: {
            JSValue aobj = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(JS_VALUE_GET_TAG(aobj) != JS_TAG_OBJECT)) {
                L1_STORE_DST(ins.dst, (JSValue)(uint32_t)wf->argc, next_pc);
                pc = next_pc;
                continue;
            }
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_UNOP;
            st->aux0 = WJIT_OP_ARGS_LENGTH;
            st->aux1 = ins.imm;
            st->val0 = aobj;
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
            return QJS_WJIT_RET_HELPER;
        }
        case WJIT_OP_ARGS_GET: {
            JSValue aobj = regs[ins.s2 & QJS_WJIT_REG_MASK];
            JSValue iv = regs[ins.s1 & QJS_WJIT_REG_MASK];
            if (likely(JS_VALUE_GET_TAG(aobj) != JS_TAG_OBJECT && (iv >> 32) == 0)) {
                uint32_t idx = (uint32_t)(int32_t)iv;
                if (likely(idx < (uint32_t)wf->argc)) {
                    JSValue val = wf->argv[idx];
                    if (val >= QJS_WASM_RC_MIN_VAL)
                        JS_REF_COUNT(JS_VALUE_GET_PTR(val))++;
                    L1_STORE_DST(ins.dst, val, next_pc);
                    pc = next_pc;
                    continue;
                }
            }
            goto yield_unop;
        }

        /* Calls & Array literal */
        case WJIT_OP_ARRAY_FROM:
        case WJIT_OP_CALL:
        case WJIT_OP_CALL_CTOR:
        case WJIT_OP_APPLY: {
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_CALL;
            st->aux0 = ins.imm;
            st->aux1 = ins.s1; /* base slot in st->regs */
            st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
            return QJS_WJIT_RET_HELPER;
        }

        /* Control Flow */
        case WJIT_OP_JUMP: {
            uint32_t tpc = ins.imm & 0xffffu;
            if (tpc <= pc && unlikely(--ctx->interrupt_counter <= 0)) {
                st->ir_pc = tpc;
                st->action = WJIT_L1_ACT_POLL;
                st->aux0 = QJS_WJIT_PCMAP_PC(pc_map[tpc]);
                return QJS_WJIT_RET_HELPER;
            }
            pc = tpc;
            continue;
        }
        case WJIT_OP_BR_FALSE:
        case WJIT_OP_BR_TRUE: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            uint32_t tag = (uint32_t)(a >> 32);
            int truthy;
            if (likely(tag <= (uint32_t)JS_TAG_UNDEFINED)) {
                truthy = ((int32_t)a != 0);
            } else if (tag == (uint32_t)JS_TAG_OBJECT && !JS_VALUE_GET_OBJ(a)->is_HTMLDDA) {
                truthy = 1;
                if (!(ins.s1 & QJS_WJIT_REG_BORROW)) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(a)) <= 0)) {
                        JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                        goto yield_br_bool;
                    }
                }
            } else {
            yield_br_bool:
                st->ir_pc = pc;
                st->action = WJIT_L1_ACT_BR_BOOL;
                st->aux0 = (ins.op == WJIT_OP_BR_TRUE) ? 1u : 0u;
                st->aux1 = ins.imm & 0xffffu;
                st->val0 = a;
                st->dst_overwr = (ins.s1 & QJS_WJIT_REG_BORROW) ? 1 : 0;
                return QJS_WJIT_RET_HELPER;
            }
            bool take = (ins.op == WJIT_OP_BR_TRUE) ? (truthy != 0) : (truthy == 0);
            if (take) {
                uint32_t tpc = ins.imm & 0xffffu;
                if (tpc <= pc && unlikely(--ctx->interrupt_counter <= 0)) {
                    st->ir_pc = tpc;
                    st->action = WJIT_L1_ACT_POLL;
                    st->aux0 = QJS_WJIT_PCMAP_PC(pc_map[tpc]);
                    return QJS_WJIT_RET_HELPER;
                }
                pc = tpc;
            } else {
                pc = next_pc;
            }
            continue;
        }
        case WJIT_OP_BR_CMP: {
            JSValue a = regs[ins.s1 & QJS_WJIT_REG_MASK];
            JSValue bv = regs[ins.s2 & QJS_WJIT_REG_MASK];
            uint32_t pm = pc_map[pc];
            int cond;
            if (likely(((a | bv) >> 32) == 0)) {
                int32_t ia = (int32_t)a, ib = (int32_t)bv;
                switch (ins.dst) {
                case WJIT_CMP_LT:
                    cond = ia < ib;
                    break;
                case WJIT_CMP_LTE:
                    cond = ia <= ib;
                    break;
                case WJIT_CMP_GT:
                    cond = ia > ib;
                    break;
                case WJIT_CMP_GTE:
                    cond = ia >= ib;
                    break;
                case WJIT_CMP_SEQ:
                case WJIT_CMP_EQ:
                    cond = ia == ib;
                    break;
                default:
                    cond = ia != ib;
                    break;
                }
            } else if (likely(qjs_wasm_is_num(a) && qjs_wasm_is_num(bv))) {
                double da = qjs_wasm_num_to_f64(a), db = qjs_wasm_num_to_f64(bv);
                switch (ins.dst) {
                case WJIT_CMP_LT:
                    cond = da < db;
                    break;
                case WJIT_CMP_LTE:
                    cond = da <= db;
                    break;
                case WJIT_CMP_GT:
                    cond = da > db;
                    break;
                case WJIT_CMP_GTE:
                    cond = da >= db;
                    break;
                case WJIT_CMP_SEQ:
                case WJIT_CMP_EQ:
                    cond = da == db;
                    break;
                default:
                    cond = da != db;
                    break;
                }
            } else if ((ins.dst == WJIT_CMP_SEQ || ins.dst == WJIT_CMP_SNEQ) &&
                       (uint32_t)JS_VALUE_GET_TAG(a) != (uint32_t)JS_TAG_STRING &&
                       (uint32_t)JS_VALUE_GET_TAG(bv) != (uint32_t)JS_TAG_STRING &&
                       (uint32_t)JS_VALUE_GET_TAG(a) != (uint32_t)JS_TAG_STRING_ROPE &&
                       (uint32_t)JS_VALUE_GET_TAG(bv) != (uint32_t)JS_TAG_STRING_ROPE &&
                       (uint32_t)JS_VALUE_GET_TAG(a) != (uint32_t)JS_TAG_BIG_INT &&
                       (uint32_t)JS_VALUE_GET_TAG(bv) != (uint32_t)JS_TAG_BIG_INT &&
                       (uint32_t)JS_VALUE_GET_TAG(a) != (uint32_t)JS_TAG_SHORT_BIG_INT &&
                       (uint32_t)JS_VALUE_GET_TAG(bv) != (uint32_t)JS_TAG_SHORT_BIG_INT) {
                if (!(ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(a)) <= 0)) {
                        JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                        goto yield_brcmp_slow;
                    }
                }
                if (!(ins.s2 & QJS_WJIT_REG_BORROW) && bv >= QJS_WASM_RC_MIN_VAL) {
                    if (unlikely(--JS_REF_COUNT(JS_VALUE_GET_PTR(bv)) <= 0)) {
                        if (!(ins.s1 & QJS_WJIT_REG_BORROW) && a >= QJS_WASM_RC_MIN_VAL)
                            JS_REF_COUNT(JS_VALUE_GET_PTR(a))++;
                        JS_REF_COUNT(JS_VALUE_GET_PTR(bv))++;
                        goto yield_brcmp_slow;
                    }
                }
                cond = (ins.dst == WJIT_CMP_SEQ) ? (a == bv) : (a != bv);
            } else {
            yield_brcmp_slow:;
                uint32_t fl = QJS_WJIT_PCMAP_FLAGS(pm);
                st->ir_pc = pc;
                st->action = WJIT_L1_ACT_BR_CMP;
                st->aux0 = (ins.imm & 0xffffu); /* target ir_pc */
                st->aux1 = ((uint32_t)b->byte_code_buf[QJS_WJIT_PCMAP_PC(pm)]) | (fl << 8);
                st->val0 = a;
                st->val1 = bv;
                return QJS_WJIT_RET_HELPER;
            }
            if (QJS_WJIT_PCMAP_FLAGS(pm) & QJS_WJIT_F_INVERT)
                cond = !cond;
            if (cond) {
                uint32_t tpc = ins.imm & 0xffffu;
                if (tpc <= pc && unlikely(--ctx->interrupt_counter <= 0)) {
                    st->ir_pc = tpc;
                    st->action = WJIT_L1_ACT_POLL;
                    st->aux0 = QJS_WJIT_PCMAP_PC(pc_map[tpc]);
                    return QJS_WJIT_RET_HELPER;
                }
                pc = tpc;
            } else {
                pc = next_pc;
            }
            continue;
        }
        case WJIT_OP_RET:
            wf->ret_val = regs[ins.s1 & QJS_WJIT_REG_MASK];
            st->ir_pc = pc;
            return QJS_WJIT_RET_DONE;
        case WJIT_OP_RET_UNDEF:
            wf->ret_val = JS_UNDEFINED;
            st->ir_pc = pc;
            return QJS_WJIT_RET_DONE;
        case WJIT_OP_DEBUGGER:
#ifdef QJS_DEBUGGER
            if (unlikely(qjs_debug_session_active(rt))) {
                st->ir_pc = pc;
                st->action = WJIT_L1_ACT_DEBUGGER;
                st->aux0 = ins.imm;
                return QJS_WJIT_RET_HELPER;
            }
#endif
            pc = next_pc;
            continue;
        case WJIT_OP_DEOPT:
        default:
            st->ir_pc = pc;
            st->action = WJIT_L1_ACT_NONE;
            st->aux0 = 0xffffffffu;
            return QJS_WJIT_RET_DEOPT;
        }

    yield_binop: {
        uint32_t fl = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
        st->ir_pc = pc;
        st->action = WJIT_L1_ACT_BINOP;
        st->aux0 = (ins.imm & 0xffu) | (fl << 8);
        st->val0 = regs[ins.s1 & QJS_WJIT_REG_MASK];
        st->val1 = regs[ins.s2 & QJS_WJIT_REG_MASK];
        st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
        st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
        return QJS_WJIT_RET_HELPER;
    }
    yield_unop: {
        uint32_t fl = QJS_WJIT_PCMAP_FLAGS(pc_map[pc]);
        st->ir_pc = pc;
        st->action = WJIT_L1_ACT_UNOP;
        st->aux0 = (uint32_t)ins.op | (fl << 8);
        st->aux1 = ins.imm;
        st->val0 = regs[ins.s1 & QJS_WJIT_REG_MASK];
        st->dst_reg = ins.dst & QJS_WJIT_REG_MASK;
        st->dst_overwr = (ins.dst & QJS_WJIT_REG_OVERWR) ? 1 : 0;
        return QJS_WJIT_RET_HELPER;
    }
    }
#undef L1_DEC_OR_YIELD_FREE
#undef L1_STORE_DST
}

static inline void qjs_wjit_sync_to_frame(QJSWasmFrame *wf, const QJSWjitFunc *fn,
                                          const JSValue *regs)
{
    for (uint8_t i = 0; i < fn->arg_count; i++)
        wf->arg_buf[i] = regs[i];
    for (uint8_t i = 0; i < fn->var_count; i++) {
        if (fn->elide_args_loc >= 0 && i == (uint8_t)fn->elide_args_loc &&
            JS_VALUE_GET_TAG(regs[fn->arg_count + i]) != JS_TAG_OBJECT)
            continue;
        wf->var_buf[i] = regs[fn->arg_count + i];
    }
}

static inline void qjs_wjit_load_from_frame(QJSWasmFrame *wf, const QJSWjitFunc *fn, JSValue *regs)
{
    for (uint8_t i = 0; i < fn->arg_count; i++)
        regs[i] = wf->arg_buf[i];
    for (uint8_t i = 0; i < fn->var_count; i++)
        regs[fn->arg_count + i] = wf->var_buf[i];
}

static __attribute__((noinline)) int qjs_wjit_run_l1(QJSWasmFrame *wf, QJSWjitFunc *fn,
                                                     uint32_t entry_pc_off)
{
    uint32_t start_ir = 0;
    uint32_t entry_depth = 0;
    if (unlikely(entry_pc_off != 0)) {
        bool found = false;
        for (uint16_t bi = 0; bi < fn->bb_count; bi++) {
            if (fn->bbs[bi].bc_start == entry_pc_off) {
                start_ir = fn->bbs[bi].ir_start;
                entry_depth = fn->bbs[bi].entry_depth;
                found = true;
                break;
            }
        }
        if (!found || (uint32_t)(wf->cur_sp - wf->stack_buf) != entry_depth)
            return -1;
        qjs_wjit_stat_osr_entries++;
    }
    qjs_wjit_stat_l1_entries++;

    QJSWjitL1State st;
    st.ir_pc = start_ir;
    st.action = WJIT_L1_ACT_NONE;
    st.aux0 = 0;
    qjs_wjit_load_from_frame(wf, fn, st.regs);
    for (uint32_t k = 0; k < entry_depth; k++)
        st.regs[fn->stack_base + k] = wf->stack_buf[k];

    for (;;) {
        int32_t ic_start = wf->ctx->interrupt_counter;
        int rc = qjs_wjit_exec_l1(wf, fn, &st);
        int32_t ic_delta = ic_start - wf->ctx->interrupt_counter;
        if (ic_delta > 0)
            fn->l1_work += (uint32_t)ic_delta;
        if (likely(rc == QJS_WJIT_RET_DONE)) {
            fn->l1_work += 8u;
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            uint32_t rem = QJS_WJIT_PCMAP_DEPTH(fn->pc_map[st.ir_pc]);
            for (uint32_t k = 0; k < rem; k++)
                wf->stack_buf[k] = st.regs[fn->stack_base + k];
            wf->cur_sp = wf->stack_buf + rem;
            return QJS_WJIT_RET_DONE;
        }
        if (rc == QJS_WJIT_RET_DEOPT) {
            qjs_wjit_stat_deopts++;
            bool retire = unlikely(++fn->deopt_count > 64u && !qjs_wjit_is_force_all());
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            uint32_t pm = fn->pc_map[st.ir_pc];
            uint32_t d = (st.aux0 != 0xffffffffu && st.action == WJIT_L1_ACT_NONE && st.aux0 > 0)
                             ? st.aux0
                             : QJS_WJIT_PCMAP_DEPTH(pm);
            for (uint32_t k = 0; k < d; k++)
                wf->stack_buf[k] = st.regs[fn->stack_base + k];
            wf->cur_sp = wf->stack_buf + d;
            uint32_t dpc = QJS_WJIT_PCMAP_PC(pm);
            wf->cur_pc = wf->b->byte_code_buf + dpc;
            bool mat_ok = qjs_wjit_materialize_elided_args(wf, fn, dpc);
            if (unlikely(retire))
                qjs_wjit_retire_func(wf->rt, wf->b);
            return mat_ok ? QJS_WJIT_RET_DEOPT : QJS_WJIT_RET_EXC;
        }

        /* Handle helper call outside leaf loop */
        uint32_t ir_idx = st.ir_pc;
        if (st.action == WJIT_L1_ACT_FREE_OLD_AND_CONT ||
            st.action == WJIT_L1_ACT_FREE_REG_AND_CONT) {
            qjs_wjit_h_free_slow(wf, st.val0);
            continue;
        }
        if (st.action == WJIT_L1_ACT_POLL) {
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            int32_t prc = qjs_wjit_h_poll(wf, st.aux0);
            if (unlikely(prc == QJS_WJIT_RET_EXC)) {
                uint32_t d = QJS_WJIT_PCMAP_DEPTH(fn->pc_map[ir_idx]);
                for (uint32_t k = 0; k < d; k++)
                    wf->stack_buf[k] = st.regs[fn->stack_base + k];
                wf->cur_sp = wf->stack_buf + d;
                return QJS_WJIT_RET_EXC;
            }
            if (unlikely(prc == QJS_WJIT_RET_DEOPT || prc == QJS_WJIT_RET_DEBUG_DEOPT)) {
                qjs_wjit_stat_deopts++;
                bool retire = (prc == QJS_WJIT_RET_DEOPT &&
                               unlikely(++fn->deopt_count > 64u && !qjs_wjit_is_force_all()));
                uint32_t pm = fn->pc_map[ir_idx];
                uint32_t d = QJS_WJIT_PCMAP_DEPTH(pm);
                for (uint32_t k = 0; k < d; k++)
                    wf->stack_buf[k] = st.regs[fn->stack_base + k];
                wf->cur_sp = wf->stack_buf + d;
                uint32_t dpc = QJS_WJIT_PCMAP_PC(pm);
                wf->cur_pc = wf->b->byte_code_buf + dpc;
                bool mat_ok = qjs_wjit_materialize_elided_args(wf, fn, dpc);
                if (unlikely(retire))
                    qjs_wjit_retire_func(wf->rt, wf->b);
                return mat_ok ? (int)prc : QJS_WJIT_RET_EXC;
            }
#ifdef QJS_DEBUGGER
            qjs_wjit_load_from_frame(wf, fn, st.regs);
#endif
            continue;
        }

#ifdef QJS_DEBUGGER
        if (st.action == WJIT_L1_ACT_DEBUGGER) {
            uint32_t pm_dbg = fn->pc_map[ir_idx];
            uint32_t d_dbg = QJS_WJIT_PCMAP_DEPTH(pm_dbg);
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            int32_t prc = qjs_wjit_h_poll(wf, st.aux0 | 0x80000000u);
            if (unlikely(prc == QJS_WJIT_RET_EXC)) {
                for (uint32_t k = 0; k < d_dbg; k++)
                    wf->stack_buf[k] = st.regs[fn->stack_base + k];
                wf->cur_sp = wf->stack_buf + d_dbg;
                return QJS_WJIT_RET_EXC;
            }
            if (unlikely(prc == QJS_WJIT_RET_DEBUG_DEOPT || prc == QJS_WJIT_RET_DEOPT)) {
                qjs_wjit_stat_deopts++;
                for (uint32_t k = 0; k < d_dbg; k++)
                    wf->stack_buf[k] = st.regs[fn->stack_base + k];
                wf->cur_sp = wf->stack_buf + d_dbg;
                wf->cur_pc = wf->b->byte_code_buf + st.aux0 + 1u;
                if (!qjs_wjit_materialize_elided_args(wf, fn, st.aux0 + 1u))
                    return QJS_WJIT_RET_EXC;
                return QJS_WJIT_RET_DEBUG_DEOPT;
            }
            qjs_wjit_load_from_frame(wf, fn, st.regs);
            st.ir_pc = ir_idx + 1u;
            continue;
        }
#endif

        uint32_t pm = fn->pc_map[ir_idx];
        uint32_t pc_off = QJS_WJIT_PCMAP_PC(pm);
#ifdef QJS_DEBUGGER
        if (fn->has_var_refs || st.action == WJIT_L1_ACT_CALL)
#else
        if (fn->has_var_refs)
#endif
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
        else if (fn->elide_args_loc >= 0 && st.action == WJIT_L1_ACT_UNOP &&
                 (st.aux0 & 0xffu) == WJIT_OP_ARGS_GET &&
                 JS_VALUE_GET_TAG(st.regs[fn->arg_count + fn->elide_args_loc]) == JS_TAG_OBJECT)
            wf->var_buf[fn->elide_args_loc] = st.regs[fn->arg_count + fn->elide_args_loc];

        if (st.action == WJIT_L1_ACT_CLOSE_LOC) {
            qjs_wjit_h_close_loc(wf, st.aux0);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            st.ir_pc = ir_idx + 1u;
            continue;
        }

        if (st.action == WJIT_L1_ACT_BR_CMP) {
            JSValue cv = qjs_wjit_h_binop(wf, pc_off, st.aux1, st.val0, st.val1);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(JS_IsException(cv)))
                goto l1_exc;
            int cond = JS_VALUE_GET_INT(cv);
            if ((st.aux1 >> 8) & QJS_WJIT_F_INVERT)
                cond = !cond;
            if (cond) {
                uint32_t tpc = st.aux0;
                if (tpc <= ir_idx && unlikely(--wf->ctx->interrupt_counter <= 0)) {
                    qjs_wjit_sync_to_frame(wf, fn, st.regs);
                    int32_t prc = qjs_wjit_h_poll(wf, QJS_WJIT_PCMAP_PC(fn->pc_map[tpc]));
                    if (unlikely(prc == QJS_WJIT_RET_EXC)) {
                        uint32_t d_t = QJS_WJIT_PCMAP_DEPTH(fn->pc_map[tpc]);
                        for (uint32_t k = 0; k < d_t; k++)
                            wf->stack_buf[k] = st.regs[fn->stack_base + k];
                        wf->cur_sp = wf->stack_buf + d_t;
                        return QJS_WJIT_RET_EXC;
                    }
                    if (unlikely(prc == QJS_WJIT_RET_DEOPT || prc == QJS_WJIT_RET_DEBUG_DEOPT)) {
                        qjs_wjit_stat_deopts++;
                        uint32_t pm_t = fn->pc_map[tpc];
                        uint32_t d_t = QJS_WJIT_PCMAP_DEPTH(pm_t);
                        for (uint32_t k = 0; k < d_t; k++)
                            wf->stack_buf[k] = st.regs[fn->stack_base + k];
                        wf->cur_sp = wf->stack_buf + d_t;
                        uint32_t dpc_t = QJS_WJIT_PCMAP_PC(pm_t);
                        wf->cur_pc = wf->b->byte_code_buf + dpc_t;
                        if (!qjs_wjit_materialize_elided_args(wf, fn, dpc_t))
                            return QJS_WJIT_RET_EXC;
                        return (int)prc;
                    }
#ifdef QJS_DEBUGGER
                    qjs_wjit_load_from_frame(wf, fn, st.regs);
#endif
                }
                st.ir_pc = tpc;
            } else {
                st.ir_pc = ir_idx + 1u;
            }
            continue;
        }

        if (st.action == WJIT_L1_ACT_BR_BOOL) {
            uint32_t fl = st.dst_overwr ? (QJS_WJIT_F_BORROW_S1 << 8) : 0u;
            JSValue bv = qjs_wjit_h_unop(wf, pc_off, WJIT_OP_BR_TRUE | fl, st.val0, 0);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(JS_IsException(bv)))
                goto l1_exc;
            int cond = JS_VALUE_GET_INT(bv);
            bool take = st.aux0 ? (cond != 0) : (cond == 0);
            if (take) {
                uint32_t tpc = st.aux1;
                if (tpc <= ir_idx && unlikely(--wf->ctx->interrupt_counter <= 0)) {
                    qjs_wjit_sync_to_frame(wf, fn, st.regs);
                    int32_t prc = qjs_wjit_h_poll(wf, QJS_WJIT_PCMAP_PC(fn->pc_map[tpc]));
                    if (unlikely(prc == QJS_WJIT_RET_EXC)) {
                        uint32_t d_t = QJS_WJIT_PCMAP_DEPTH(fn->pc_map[tpc]);
                        for (uint32_t k = 0; k < d_t; k++)
                            wf->stack_buf[k] = st.regs[fn->stack_base + k];
                        wf->cur_sp = wf->stack_buf + d_t;
                        return QJS_WJIT_RET_EXC;
                    }
                    if (unlikely(prc == QJS_WJIT_RET_DEOPT || prc == QJS_WJIT_RET_DEBUG_DEOPT)) {
                        qjs_wjit_stat_deopts++;
                        uint32_t pm_t = fn->pc_map[tpc];
                        uint32_t d_t = QJS_WJIT_PCMAP_DEPTH(pm_t);
                        for (uint32_t k = 0; k < d_t; k++)
                            wf->stack_buf[k] = st.regs[fn->stack_base + k];
                        wf->cur_sp = wf->stack_buf + d_t;
                        uint32_t dpc_t = QJS_WJIT_PCMAP_PC(pm_t);
                        wf->cur_pc = wf->b->byte_code_buf + dpc_t;
                        if (!qjs_wjit_materialize_elided_args(wf, fn, dpc_t))
                            return QJS_WJIT_RET_EXC;
                        return (int)prc;
                    }
#ifdef QJS_DEBUGGER
                    qjs_wjit_load_from_frame(wf, fn, st.regs);
#endif
                }
                st.ir_pc = tpc;
            } else {
                st.ir_pc = ir_idx + 1u;
            }
            continue;
        }

        if (st.action == WJIT_L1_ACT_PUT_FIELD) {
            JSValue rv =
                qjs_wjit_h_put_field(wf, pc_off | (st.aux1 << 16), st.aux0, st.val0, st.val1);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(JS_IsException(rv)))
                goto l1_exc;
            st.ir_pc = ir_idx + 1u;
            continue;
        }

        if (st.action == WJIT_L1_ACT_ARRAY_PUT) {
            int32_t arc = qjs_wjit_h_array_put(wf, pc_off, st.aux0, st.val0, st.val1, st.val2);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(arc < 0))
                goto l1_exc;
            st.ir_pc = ir_idx + 1u;
            continue;
        }

        JSValue res;
        if (st.action == WJIT_L1_ACT_BINOP) {
            res = qjs_wjit_h_binop(wf, pc_off, st.aux0, st.val0, st.val1);
        } else if (st.action == WJIT_L1_ACT_UNOP) {
            res = qjs_wjit_h_unop(wf, pc_off, st.aux0, st.val0, (JSValue)st.aux1);
        } else if (st.action == WJIT_L1_ACT_GET_FIELD) {
            res = qjs_wjit_h_get_field(wf, pc_off, st.aux0, st.val0, (JSValue)st.aux1);
        } else if (st.action == WJIT_L1_ACT_ARRAY_GET) {
            res = qjs_wjit_h_array_get(wf, pc_off, st.aux0, st.val0, st.val1);
        } else if (st.action == WJIT_L1_ACT_GLOBAL) {
            res = qjs_wjit_h_global_op(wf, pc_off, st.aux0, (JSValue)st.aux1, st.val0);
            if (fn->has_var_refs)
                qjs_wjit_load_from_frame(wf, fn, st.regs);
            if (unlikely(JS_IsException(res)))
                goto l1_exc;
            if (st.dst_reg != 0xffu) {
                if (st.dst_overwr) {
                    JSValue old_v = st.regs[st.dst_reg];
                    st.regs[st.dst_reg] = res;
                    qjs_wasm_free_fast(wf->ctx, old_v);
                } else {
                    st.regs[st.dst_reg] = res;
                }
            }
            st.ir_pc = ir_idx + 1u;
            continue;
        } else {
            /* WJIT_L1_ACT_CALL */
            res = qjs_wjit_h_call(wf, pc_off, st.aux0, (JSValue)(uintptr_t)(&st.regs[st.aux1]), 0);
        }

#ifdef QJS_DEBUGGER
        if (fn->has_var_refs || st.action == WJIT_L1_ACT_CALL)
#else
        if (fn->has_var_refs)
#endif
            qjs_wjit_load_from_frame(wf, fn, st.regs);
        else if (fn->elide_args_loc >= 0 && st.action == WJIT_L1_ACT_UNOP &&
                 (st.aux0 & 0xffu) == WJIT_OP_ARGS_GET)
            st.regs[fn->arg_count + fn->elide_args_loc] = wf->var_buf[fn->elide_args_loc];
        if (unlikely(JS_IsException(res)))
            goto l1_exc;
        if (st.dst_reg != 0xffu) {
            if (st.action != WJIT_L1_ACT_CALL && st.dst_overwr) {
                JSValue old_v = st.regs[st.dst_reg];
                st.regs[st.dst_reg] = res;
                qjs_wasm_free_fast(wf->ctx, old_v);
            } else {
                st.regs[st.dst_reg] = res;
            }
        }
#ifdef QJS_DEBUGGER
        if (st.action == WJIT_L1_ACT_CALL && unlikely(!qjs_wasm_debug_inactive(wf->rt))) {
            uint32_t next_bc = pc_off + ((st.aux0 >> 24) & 0xffu);
            uint32_t next_d = (st.aux1 - fn->stack_base) + 1u;
            qjs_wjit_stat_deopts++;
            qjs_wjit_sync_to_frame(wf, fn, st.regs);
            for (uint32_t k = 0; k < next_d; k++)
                wf->stack_buf[k] = st.regs[fn->stack_base + k];
            wf->cur_sp = wf->stack_buf + next_d;
            wf->cur_pc = wf->b->byte_code_buf + next_bc;
            if (!qjs_wjit_materialize_elided_args(wf, fn, next_bc))
                return QJS_WJIT_RET_EXC;
            return QJS_WJIT_RET_DEBUG_DEOPT;
        }
#endif
        st.ir_pc = ir_idx + 1u;
        continue;

    l1_exc:
        qjs_wjit_sync_to_frame(wf, fn, st.regs);
        {
            uint32_t d = QJS_WJIT_PCMAP_DEPTH(pm);
            for (uint32_t k = 0; k < d; k++)
                wf->stack_buf[k] = st.regs[fn->stack_base + k];
            wf->cur_sp = wf->stack_buf + d;
            wf->cur_pc = wf->sf->cur_pc ? wf->sf->cur_pc : (wf->b->byte_code_buf + pc_off + 1);
            return QJS_WJIT_RET_EXC;
        }
    }
}
