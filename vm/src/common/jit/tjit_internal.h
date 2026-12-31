/*
 * QuickJS-Turbo Three-Tier Light-JIT Internal Submodule Contract
 *
 * Single source of truth for shared ABI frames, runtime cache structures,
 * builtin dispatch aliases, upstream engine prototypes, and cross-submodule
 * interfaces within the TJIT unity compilation unit (`tjit.inc`).
 */
#ifndef QUICKJS_TURBO_TJIT_INTERNAL_H
#define QUICKJS_TURBO_TJIT_INTERNAL_H

#include "src/common/jit/tjit_arena.h"
#if !defined(_WIN32)
#include <unistd.h>
#endif
#if (defined(__linux__) || defined(__ANDROID__) || defined(__unix__) || defined(__APPLE__)) &&     \
    !defined(TJIT_HAVE_POSIX_ENVIRON)
extern char **environ;
#define TJIT_HAVE_POSIX_ENVIRON 1
#endif
#include "jit/tjit_emit_arch.h"

#ifdef QJS_PROPERTY_IC
static inline int tjit_ic_is_site_ptr(const JSPropertyICSite *s)
{
    return (uintptr_t)s > 8u && ((uintptr_t)s & 3u) == 0;
}
#endif

#if !defined(QJS_DEBUGGER) && !defined(qjs_tjit_pools_allowed)
#ifdef QJS_TJIT_ASAN_ACTIVE
#define qjs_tjit_pools_allowed(rt)                                                                 \
    ((rt) != NULL && (rt)->fast_pool_ok != 0 && qjs_tjit_asan_pools_mode())
#else
#define qjs_tjit_pools_allowed(rt) ((rt) != NULL && (rt)->fast_pool_ok != 0)
#endif
#endif

/* ---- 1. Execution Exit Codes, Function Flags & ABI State Frame ---- */

enum {
    TJIT_EXIT_RETURN = 0,
    TJIT_EXIT_BAILOUT = 1,
    TJIT_EXIT_EXCEPTION = 2,
    TJIT_EXIT_YIELD = 3,
    TJIT_EXIT_DEBUG_BAILOUT = 4,
};

#define TJIT_FLAG_FAST_CALL 1u
#define TJIT_FLAG_NEEDS_FULL_STATE 2u
#define TJIT_FLAG_HAS_LOOP 4u
#define TJIT_FLAG_HAS_FCLOSURE 8u
#define TJIT_FLAG_NO_PUT_ARG 16u
#define TJIT_FLAG_LEAF_SIMPLE 32u
#define TJIT_FLAG_USES_THIS 64u
#define TJIT_FLAG_CORO_SIMPLE_CLOSE 128u
#define TJIT_FLAG_LEAF_PURE 256u
#define TJIT_FLAG_T2_RETRIED 512u
#define TJIT_FLAG_COMPACT_CALL 1024u
#define TJIT_FLAG_TINY_CALL 2048u
#define TJIT_FLAG_TINY_LEAF 4096u
#define TJIT_FLAG_NO_SPEC 8192u
#define TJIT_FLAG_DFG_T2_CAND 16384u
#define TJIT_FLAG_DFG_LOOP_ARITH 32768u
#define TJIT_FLAG_DFG_DEFERRED 65536u
#define TJIT_FLAG_NO_REF_LOCALS 131072u
#define TJIT_FLAG_BORROW_ARGS 262144u
#define TJIT_FLAG_BORROW_PCS 524288u
#define TJIT_FLAG_BORROW_DCS 1048576u
#define TJIT_FLAG_LAZY_VREFS 2097152u
#define TJIT_FLAG_ELIDED_ARGS 4194304u
#define TJIT_HOTNESS_INLINE_PINNED 0x7ffffff0u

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

_Static_assert(JS_TAG_BIG_INT == -9 && JS_TAG_SHORT_BIG_INT == 7, "TJIT BigInt tags");

#define TJIT_TURBO_FAST_CLOS 0x48u
#define TJIT_TURBO_CAP64 0x04u
#define TJIT_TAG_FAST_ARR_ITER 0x7f00
#define TJIT_TAG_BORROWED_SELF 0x7f01
#define TJIT_CALL_MODE_THIN_SELF 0x40
#define TJIT_TAG_CATCH_BASE 0x20000000u
#define TJIT_TAG_GOSUB_BASE 0x40000000u

typedef struct TJitCallICSite {
    uint32_t pc_off;
    uint8_t count;
    uint8_t megamorphic;
    uint8_t non_bc_seen;
    uint8_t poly_flags;
    uint64_t epoch;
    JSFunctionBytecode *targets[4];
    uint32_t hits[4];
} TJitCallICSite;
_Static_assert(sizeof(TJitCallICSite) == 64, "TJitCallICSite 64B cacheline");
_Static_assert(offsetof(TJitCallICSite, megamorphic) == offsetof(TJitCallICSite, count) + 1,
               "TJitCallICSite count+megamorphic u16");

#define TJIT_DYN_CALL_POOL_MAX 16384u
typedef struct TJitT2DynCallWay {
    uint64_t epoch;
    void *target_cb;
    void *target_jc;
    uint8_t *lane_entry;
} TJitT2DynCallWay;
_Static_assert(sizeof(TJitT2DynCallWay) == 32, "TJitT2DynCallWay 32B");

typedef struct TJitT2DynCallSite {
    TJitT2DynCallWay w[2];
} TJitT2DynCallSite;
_Static_assert(sizeof(TJitT2DynCallSite) == 64, "TJitT2DynCallSite 64B cacheline");

static inline int tjit_cic_target_is_cfunc(const JSFunctionBytecode *t)
{
    return ((uintptr_t)t & 1u) != 0u;
}

static inline JSFunctionBytecode *tjit_cic_target_bc(JSFunctionBytecode *t)
{
    return ((uintptr_t)t & 1u) ? NULL : t;
}

static inline uint64_t tjit_cic_target_cfunc(const JSFunctionBytecode *t)
{
    return ((uintptr_t)t & 1u) ? (uint64_t)((uintptr_t)t & ~(uintptr_t)1u) : 0ULL;
}

static inline const TJitCFuncDispSlot *tjit_lookup_dcs_cfunc_slot(const TJitRuntime *jrt,
                                                                  uint64_t cfunc)
{
    if (!jrt || !cfunc)
        return NULL;
    uint32_t idx = (uint32_t)(((cfunc >> 4) ^ (cfunc >> 12)) & TJIT_DCS_CFUNC_TAB_MASK);
    for (uint32_t n = 0; n < TJIT_DCS_CFUNC_TAB_SIZE; n++) {
        const TJitCFuncDispSlot *s = &jrt->dcs_cfunc_tab[idx];
        if (s->cfunc == cfunc)
            return s;
        if (s->cfunc == 0)
            return NULL;
        idx = (idx + 1u) & TJIT_DCS_CFUNC_TAB_MASK;
    }
    return NULL;
}

static inline int tjit_code_lc_lane_idx(const JSFunctionBytecode *cb, const TJitCode *jc)
{
    if (!cb || !jc || jc->disabled ||
        (jc->flags & (TJIT_FLAG_FAST_CALL | TJIT_FLAG_NEEDS_FULL_STATE)) != TJIT_FLAG_FAST_CALL)
        return -1;
    switch (jc->dcs_lane_idx) {
    case 6:
        return (cb->var_count == 0) ? 0 : 2;
    case 7:
        return (cb->var_count == 0) ? 1 : 3;
    case 0:
        return 4;
    case 1:
        return 5;
    case 2:
        return 6;
    case 3:
        return 7;
    case 4:
        return 8;
    default:
        return -1;
    }
}

/* M2: Shared 4-Bucket Folded-Frame Geometry for Tier-1 Functions (`bkt = 0..3`, stored as `folded_bkt = 1..4`):
 *   bkt 0: stk <= 4  (64B),  arg <= 4 (64B),  var <= 4  (64B),  no vrefs (SF0)
 *   bkt 1: stk <= 8  (128B), arg <= 6 (96B),  var <= 12 (192B), vrefs<=8 (SF8)
 *   bkt 2: stk <= 16 (256B), arg <= 8 (128B), var <= 28 (448B), vrefs<=8 (SF8)
 *   bkt 3: stk <= 32 (512B), arg <= 8 (128B), var <= 64 (1024B),vrefs<=8 (SF8) */
static inline int tjit_pick_folded_bucket(int eff_max_stk, int arg_count, int var_count,
                                          int need_vrefs)
{
    if (eff_max_stk > 32 || arg_count > 8 || var_count > 64)
        return -1;
    if (!need_vrefs && eff_max_stk <= 4 && arg_count <= 4 && var_count <= 4)
        return 0;
    if (eff_max_stk <= 8 && arg_count <= 6 && var_count <= 12)
        return 1;
    if (eff_max_stk <= 16 && arg_count <= 8 && var_count <= 28)
        return 2;
    return 3;
}

static inline void tjit_folded_bucket_layout(int bkt, int32_t base_off, int32_t tail_bytes,
                                             int32_t *out_stk_off, int32_t *out_pad_off,
                                             int32_t *out_var_off, int32_t *out_cst_off,
                                             int32_t *out_fold_sz)
{
    static const int32_t k_stk_b[4] = {64, 128, 256, 512};
    static const int32_t k_pad_b[4] = {64, 96, 128, 128};
    static const int32_t k_var_b[4] = {64, 192, 448, 1024};
    const int32_t sf_b =
        (int32_t)((sizeof(JSStackFrame) + ((bkt > 0) ? 64u : 0u) + 15u) & ~(size_t)15u);
    const int32_t stk_off = base_off;
    const int32_t pad_off = stk_off + k_stk_b[bkt];
    const int32_t var_off = pad_off + k_pad_b[bkt];
    const int32_t cst_off = var_off + k_var_b[bkt] + sf_b;
    *out_stk_off = stk_off;
    *out_pad_off = pad_off;
    *out_var_off = var_off;
    *out_cst_off = cst_off;
    *out_fold_sz = cst_off + tail_bytes;
}

static inline int tc_can_fast_fclosure_refs(const JSFunctionBytecode *ccb)
{
    if (!ccb || ccb->func_kind != JS_FUNC_NORMAL ||
        ccb->closure_var_count > (int)TJIT_CLOS_TAIL_CAP)
        return 0;
    for (int i = 0; i < ccb->closure_var_count; i++) {
        uint8_t ct = ccb->closure_var[i].closure_type;
        if (ct != JS_CLOSURE_LOCAL && ct != JS_CLOSURE_ARG && ct != JS_CLOSURE_REF &&
            ct != JS_CLOSURE_GLOBAL_REF)
            return 0;
    }
    return 1;
}
#define TJIT_CALL_IC_POOL_MAX 32768u

typedef struct TJitInlineCallSite {
    void *callee_b;
    uint32_t caller_call_pos;
    uint32_t callee_call_pos;
} TJitInlineCallSite;

typedef struct TJitResumeEntry {
    uint32_t pc_off;
    uint32_t code_off;
} TJitResumeEntry;

typedef struct TJitSubstrEntry {
    uint32_t hash;
    uint32_t len;
    JSString *s;
} TJitSubstrEntry;

typedef struct TJitJsonStrShapeSlot {
    JSShape *sh;
    uint16_t cnt;
    uint16_t off[24];
    uint8_t klen[24];
    uint8_t buf[640];
} TJitJsonStrShapeSlot;

typedef struct TJitObjLitSite {
    JSShape *shape;     /* 0 */
    JSObject *proto;    /* 8 */
    JSContext *realm;   /* 16 */
    uint32_t count;     /* 24 */
    uint32_t atoms[12]; /* 28..75 */
    uint8_t is_acyclic; /* 76 */
    uint8_t pool_bkt;   /* 77: 0=prom_obj_pool(0-prop), 1..5=obj_pool[0..4], 0xff=unpooled */
    uint8_t
        fused_all_pure; /* 78: 1 when OP_object fused count pure straight-line OP_define_field ops */
} TJitObjLitSite;

typedef struct TJitState {
    JSContext *ctx;          /* 0 */
    JSFunctionBytecode *b;   /* 8 */
    JSStackFrame *sf;        /* 16 */
    JSValue *var_buf;        /* 24 */
    JSValue *arg_buf;        /* 32 */
    JSValue *sp;             /* 40 */
    uint8_t *pc;             /* 48 */
    JSValue result;          /* 56 (16B: val@56, tag@64) */
    JSValue *cpool;          /* 72 */
    JSVarRef **var_refs;     /* 80 */
    JSValueConst this_obj;   /* 88 (16B) */
    JSValueConst func_obj;   /* 104 (16B) */
    JSValueConst new_target; /* 120 (16B) */
    JSValueConst *argv;      /* 136 */
    int32_t argc;            /* 144 */
    int32_t exit_kind;       /* 148 */
    JSValue *stack_buf;      /* 152 */
} TJitState;
_Static_assert(sizeof(TJitState) == 160, "TJitState must stay 160B for stub frames");

typedef void (*TJitEntryFn)(TJitState *st);
#if defined(_WIN32) && defined(__x86_64__)
typedef void (*TJitAbiEnterTrampFn)(const uint8_t *code, TJitState *st);
static uint8_t *tjit_ensure_abi_enter_tramp(TJitRuntime *jrt);
static TJIT_NO_SAN_FUNC inline void tjit_invoke_entry(const uint8_t *code, TJitState *st)
{
    TJitRuntime *jrt = (st && st->ctx && st->ctx->rt) ? st->ctx->rt->tjit_rt : NULL;
    uint8_t *tramp =
        jrt ? (jrt->abi_enter_tramp ? jrt->abi_enter_tramp : tjit_ensure_abi_enter_tramp(jrt))
            : NULL;
    if (likely(tramp != NULL))
        ((TJitAbiEnterTrampFn)(uintptr_t)tramp)(code, st);
}
#else
static TJIT_NO_SAN_FUNC inline void tjit_invoke_entry(const uint8_t *code, TJitState *st)
{
    ((TJitEntryFn)(uintptr_t)code)(st);
}
#endif

static inline void tjit_invoke_entry_caller(TJitRuntime *jrt, const uint8_t *code, TJitState *st,
                                            JSContext *caller_ctx)
{
    if (likely(jrt != NULL)) {
        void *prev_st = jrt->top_caller_st;
        void *prev_ctx = jrt->top_caller_ctx;
        jrt->top_caller_st = st;
        jrt->top_caller_ctx = caller_ctx;
        tjit_invoke_entry(code, st);
        jrt->top_caller_st = prev_st;
        jrt->top_caller_ctx = prev_ctx;
    } else {
        tjit_invoke_entry(code, st);
    }
}

static inline JSContext *tjit_state_caller_ctx(const TJitState *st)
{
    JSContext *ctx = st->ctx;
    TJitRuntime *jrt = ctx->rt->tjit_rt;
    if (jrt && jrt->top_caller_st == (const void *)st && jrt->top_caller_ctx)
        return (JSContext *)jrt->top_caller_ctx;
    return ctx;
}

/* ---- 2. Shared IC, Constructor, Global-Cell, LBBV & Iterator Cache Contracts ---- */

enum {
    TJIT_LBBV_NONE = 0,
    TJIT_LBBV_OWN = 1,
    TJIT_LBBV_PROTO = 2,
    TJIT_LBBV_UNSET = 3,
    TJIT_LBBV_REPLACE = 4,
};

#define TJIT_LBBV_MAX_BLKS 6
#define TJIT_LBBV_MAX_VERS 18

typedef struct TJitLbbvBlk {
    uint32_t b_lo, b_hi;
    uint8_t sid;
    uint8_t n_sh;
    uint8_t has_str_ver;
    uint8_t needs_epoch_exo;
    uint8_t has_put_replace;
    uint8_t ends_uncond;
#ifdef QJS_PROPERTY_IC
    JSPropertyICSite *asite;
#else
    void *asite;
#endif
    JSShape *shapes[3];
    int32_t ver_lbls[3];
    int32_t str_lbl;
} TJitLbbvBlk;

typedef struct TJitLbbvVer {
    uint32_t b_lo, b_hi;
    uint8_t sid;
    uint8_t is_str;
    uint8_t ends_uncond;
    JSShape *shape;
    int32_t ver_lbl;
} TJitLbbvVer;

typedef struct TJitGlobalCell {
    JSValue *slot;
    uint64_t epoch;
    uint8_t writable;
} TJitGlobalCell;

#define TJIT_CTOR_FINAL_WAYS 16
enum {
    TJIT_BP_UNDEF = 0,
    TJIT_BP_NULL = 1,
    TJIT_BP_BOOL = 2,
    TJIT_BP_INT32 = 3,
    TJIT_BP_CONST = 4,
    TJIT_BP_EMPTY_STR = 5,
    TJIT_BP_ARG = 6,
    TJIT_BP_EXT = 7,
    TJIT_BP_ARG_PROP = 8,
    TJIT_BP_EMPTY_ARR = 9,
};

#define TJIT_TURBO_SELF_VREF 0x10u

typedef struct TJitBpOp {
    uint8_t kind;
    uint8_t arg_idx;
    uint16_t cached_slot;
    int32_t imm;
} TJitBpOp;

typedef struct TJitCtorCache {
    JSShape *ctor_shape;
    uint32_t proto_slot;
    uint32_t init_slot;
    uint32_t apply_slot;
    uint16_t init_prop_cap;
    int8_t bp_state; /* 0=unchecked, -1=ineligible, -2=poly_cb, 1=boilerplate OK */
    uint8_t bp_count;
    uint8_t bp_complete;
    uint8_t bp_has_field_init_vref;
    uint8_t final_cnt;
    JSFunctionBytecode *bp_cb;
    uint8_t bp_epoch_resets;
    JSFunctionBytecode *wrap_cb;
    JSShape *proto_shape;
    JSShape *init_fn_shape;
    JSShape *fproto_shape;
    JSObject *cached_apply_fn;
    uint64_t init_epoch;
    uint64_t final_epoch;
    JSShape *final_nt_shapes[TJIT_CTOR_FINAL_WAYS];
    uint16_t final_proto_slots[TJIT_CTOR_FINAL_WAYS];
    uint16_t final_caps[TJIT_CTOR_FINAL_WAYS];
    uint8_t final_bkts[TJIT_CTOR_FINAL_WAYS];
    JSObject *final_protos[TJIT_CTOR_FINAL_WAYS];
    JSShape *final_shapes[TJIT_CTOR_FINAL_WAYS];
    JSShape *empty_shapes[TJIT_CTOR_FINAL_WAYS];
    JSShape *mono_nt_shape;
    JSObject *mono_proto;
    JSShape *mono_empty_shape;
    uint64_t mono_epoch;
    uint16_t mono_proto_slot;
    JSShape *bp_arg_shapes[4];
    uint64_t arg_mega_epoch;
    uint32_t pc_off, bp_ext_base, bp_ext_prop;
    uint8_t bp_has_ext, bp_ext_is_vref;
    uint16_t bp_ext_slot;
    JSShape *bp_ext_shape;
    TJitBpOp bp_ops[28];
} TJitCtorCache;

typedef struct TJitInstanceOfCache {
    JSObject *rhs_obj;
    JSShape *rhs_shape;
    uint32_t proto_slot;
    uint32_t custom_slot;
    uint64_t epoch;
    JSObject *custom_holder;
    JSShape *custom_holder_shape;
    JSObject *custom_fn;
    uint32_t custom_depth;
    uint16_t rhs_class_id;
    uint16_t _pad2;
    uint64_t custom_epoch;
} TJitInstanceOfCache;

typedef struct TJitArrIterLayout {
    JSValue obj;
    JSIteratorKindEnum kind;
    uint32_t idx;
} TJitArrIterLayout;

typedef struct TJitMapIterLayout {
    JSValue obj;
    JSIteratorKindEnum kind;
    JSMapRecord *cur_record;
} TJitMapIterLayout;

/* ---- 3. Native Frame Builtin Dispatch Aliases & Upstream Prototypes ---- */

JSValue JS_FrameDenseArrayPop(JSContext *, JSValueConst, int, JSValueConst *, int);
JSValue JS_FrameCachedArraySort(JSContext *, JSValueConst, int, JSValueConst *);
static __maybe_unused JSValue js_array_sort(JSContext *ctx, JSValueConst this_val, int argc,
                                            JSValueConst *argv);
static JSValue js_date_constructor(JSContext *ctx, JSValueConst new_target, int argc,
                                   JSValueConst *argv);
static double time_clip(double t);
static int64_t date_now(void);
static __maybe_unused int tjit_fast_array_slice(JSContext *ctx, JSValueConst this_val, int argc,
                                                JSValue *call_argv, JSValue *pret);
static __maybe_unused int tjit_fast_array_sort(JSContext *ctx, JSObject *fn, JSValueConst tval,
                                               int argc, JSValue *call_argv, JSValue *pret);
#if defined(_WIN32)
JSValue JS_FrameLocaleCompare(JSContext *, JSValueConst, int, JSValueConst *);
JSValue JS_FrameJSONParse(JSContext *, JSValueConst, int, JSValueConst *);
JSValue JS_FrameJSONStringify(JSContext *, JSValueConst, int, JSValueConst *);
JSValue JS_RegExpOwnedReplace(JSContext *, JSValueConst, int, JSValueConst *);
JSValue JS_RegExpOwnedFlags(JSContext *, JSValueConst);
static JSValue js_array_pop(JSContext *, JSValueConst, int, JSValueConst *, int);
static JSValue js_array_every(JSContext *, JSValueConst, int, JSValueConst *, int);
static JSValue js_array_reduce(JSContext *, JSValueConst, int, JSValueConst *, int);
static JSValue js_array_find(JSContext *, JSValueConst, int, JSValueConst *, int);
static JSValue js_array_sort(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_regexp_Symbol_match(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_regexp_Symbol_matchAll(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_regexp_Symbol_split(JSContext *, JSValueConst, int, JSValueConst *);
static JSValue js_async_generator_next(JSContext *, JSValueConst, int, JSValueConst *, int);

#define TJIT_CFUNC_ARRAY_POP js_array_pop
#define TJIT_CFUNC_ARRAY_EVERY js_array_every
#define TJIT_CFUNC_ARRAY_REDUCE js_array_reduce
#define TJIT_CFUNC_ARRAY_FIND js_array_find
#define TJIT_CFUNC_LOCALE_COMPARE JS_FrameLocaleCompare
#define TJIT_CFUNC_REGEXP_MATCH js_regexp_Symbol_match
#define TJIT_CFUNC_REGEXP_MATCHALL js_regexp_Symbol_matchAll
#define TJIT_CFUNC_REGEXP_REPLACE JS_RegExpOwnedReplace
#define TJIT_CFUNC_REGEXP_SPLIT js_regexp_Symbol_split
#define TJIT_CFUNC_REGEXP_GET_FLAGS JS_RegExpOwnedFlags
#define TJIT_CFUNC_ASYNC_GEN_NEXT js_async_generator_next
#define TJIT_CFUNC_JSON_PARSE JS_FrameJSONParse
#define TJIT_CFUNC_JSON_STRINGIFY JS_FrameJSONStringify
#define TJIT_CFUNC_ARRAY_SORT js_array_sort
#else
JSValue JS_FrameCallbackWriteArrayEvery(JSContext *, JSValueConst, int, JSValueConst *, int);
JSValue JS_FrameCallbackWriteArrayReduce(JSContext *, JSValueConst, int, JSValueConst *, int);
JSValue JS_FrameLocaleCompare(JSContext *, JSValueConst, int, JSValueConst *);
JSValue JS_FrameJSONParse(JSContext *, JSValueConst, int, JSValueConst *);
JSValue JS_FrameJSONStringify(JSContext *, JSValueConst, int, JSValueConst *);
TJIT_HIDDEN JSValue JS_RegExpOwnedMatch(JSContext *, JSValueConst, int, JSValueConst *);
TJIT_HIDDEN JSValue JS_RegExpOwnedMatchAll(JSContext *, JSValueConst, int, JSValueConst *);
TJIT_HIDDEN JSValue JS_LinuxRegExpReplaceDispatch(JSContext *, JSValueConst, int, JSValueConst *);
TJIT_HIDDEN JSValue JS_LinuxRegExpSplitDispatch(JSContext *, JSValueConst, int, JSValueConst *);
TJIT_HIDDEN JSValue JS_RegExpOwnedFlags(JSContext *, JSValueConst);
static JSValue JS_GeneratorCapabilityNext(JSContext *, JSValueConst, int, JSValueConst *, int);
static JSValue js_array_find(JSContext *, JSValueConst, int, JSValueConst *, int);

#define TJIT_CFUNC_ARRAY_POP JS_FrameDenseArrayPop
#define TJIT_CFUNC_ARRAY_EVERY JS_FrameCallbackWriteArrayEvery
#define TJIT_CFUNC_ARRAY_REDUCE JS_FrameCallbackWriteArrayReduce
#define TJIT_CFUNC_ARRAY_FIND js_array_find
#define TJIT_CFUNC_LOCALE_COMPARE JS_FrameLocaleCompare
#define TJIT_CFUNC_REGEXP_MATCH JS_RegExpOwnedMatch
#define TJIT_CFUNC_REGEXP_MATCHALL JS_RegExpOwnedMatchAll
#define TJIT_CFUNC_REGEXP_REPLACE JS_LinuxRegExpReplaceDispatch
#define TJIT_CFUNC_REGEXP_SPLIT JS_LinuxRegExpSplitDispatch
#define TJIT_CFUNC_REGEXP_GET_FLAGS JS_RegExpOwnedFlags
#define TJIT_CFUNC_ASYNC_GEN_NEXT JS_GeneratorCapabilityNext
#define TJIT_CFUNC_JSON_PARSE JS_FrameJSONParse
#define TJIT_CFUNC_JSON_STRINGIFY JS_FrameJSONStringify
#define TJIT_CFUNC_ARRAY_SORT JS_FrameCachedArraySort
#endif

static JSValue js_math_imul(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_math_clz32(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static double js_math_pow(double a, double b);
static double js_math_atan2(double a, double b);
static JSValue js_object_is(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_object_create(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_object_assign(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_object_fromEntries(JSContext *ctx, JSValueConst this_val, int argc,
                                     JSValueConst *argv);
static JSValue js_number_isSafeInteger(JSContext *ctx, JSValueConst this_val, int argc,
                                       JSValueConst *argv);
static JSValue js_number_isInteger(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv);
static JSValue js_number_isFinite(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv);
static JSValue js_global_isNaN(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_global_isFinite(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv);
static JSValue js_global_decodeURI(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv, int isComponent);
static JSValue js_global_encodeURI(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv, int isComponent);
static JSValue js_string_substr(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_string_concat(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_string_pad(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                             int padEnd);
static JSValue js_string_at(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_array_join(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                             int toLocaleString);
static JSValue js_array_includes(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv);
static JSValue js_array_reverse(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_array_at(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static bool js_same_value(JSContext *ctx, JSValueConst op1, JSValueConst op2);
static bool is_safe_integer(double d);
static JSValue js_linearize_string_rope(JSContext *ctx, JSValueConst rope);
static JSValue qjs_array_join_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv, int toLocaleString);
static JSValue qjs_array_indexof_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv, bool is_includes);
static int qjs_copy_data_properties_fast(JSContext *ctx, JSValue target, JSValue source,
                                         bool setprop);
static JSValue qjs_decode_uri_str_fast(JSContext *ctx, JSValue str, int isComponent);
static JSValue qjs_encode_uri_str_fast(JSContext *ctx, JSValue str, int isComponent);
static JSValue qjs_object_from_entries_fast(JSContext *ctx, JSValueConst iterable);
static JSValue qjs_string_pad_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv, int padEnd);
static JSValue qjs_string_replace_str_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                           JSValueConst *argv, int is_replaceAll);
static int qjs_string_split_single_byte_fast(JSContext *ctx, JSString *sp, uint8_t sep,
                                             uint32_t lim, JSValue A);
static int qjs_string_split_empty_fast(JSContext *ctx, JSString *sp, uint32_t lim, JSValue A);

extern int lre_rjit_sticky_reject8(const uint8_t *bc_buf, const uint8_t *cbuf, int cindex,
                                   int clen);

static JSValue js_array_isArray(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_array_from(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_regexp_string_iterator_next(JSContext *ctx, JSValueConst this_val, int argc,
                                              JSValueConst *argv, int *pdone, int magic);
static __maybe_unused JSValue js_regexp_Symbol_matchAll(JSContext *ctx, JSValueConst this_val,
                                                        int argc, JSValueConst *argv);
static __maybe_unused JSValue js_array_pop(JSContext *ctx, JSValueConst this_val, int argc,
                                           JSValueConst *argv, int shift);
static JSValue js_array_indexOf(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_array_slice(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                              int splice);
static __maybe_unused JSValue js_array_every(JSContext *ctx, JSValueConst this_val, int argc,
                                             JSValueConst *argv, int special);
static __maybe_unused JSValue js_array_reduce(JSContext *ctx, JSValueConst this_val, int argc,
                                              JSValueConst *argv, int special);
static JSValue JS_ArraySpeciesCreate(JSContext *ctx, JSValueConst obj, JSValueConst len_val);

static JSValue js_map_has(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                          int magic);
static JSValue js_map_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                          int magic);
static JSValue js_map_set(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                          int magic);
static JSValue js_map_delete(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                             int magic);
static JSMapRecord *map_add_record(JSContext *ctx, JSMapState *s, JSValueConst key);
static JSValue js_map_get_size(JSContext *ctx, JSValueConst this_val, int magic);
static JSValue js_create_map_iterator(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv, int magic);
static JSValue JS_ThrowReferenceErrorUninitialized2(JSContext *ctx, JSFunctionBytecode *b, int idx,
                                                    bool is_ref);
static JSVarRef *js_create_var_ref(JSContext *ctx, bool is_gc_object);
static __maybe_unused JSValue js_map_forEach(JSContext *ctx, JSValueConst this_val, int argc,
                                             JSValueConst *argv, int magic);
typedef struct TJitLazyHOFFrameCtx {
    TJitState *caller_st;
    JSStackFrame c_sf;
    JSValue cur_func;
    JSValue *arg_buf;
    uint16_t arg_count;
    uint8_t linked;
} TJitLazyHOFFrameCtx;

static int tjit_fast_array_hof_ex(JSContext *ctx, TJitState *caller_st, JSObject *fn,
                                  JSValueConst tval, int argc, JSValue *call_argv, int is_reduce,
                                  int void_hint, JSValue *pret);
static JSValue js_map_iterator_next(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv, int *pdone, int magic);
static void map_delete_record(JSRuntime *rt, JSMapState *s, JSMapRecord *mr);
static void map_decref_record(JSRuntime *rt, JSMapRecord *mr);
static JSValue qjs_string_indexof_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                       JSValueConst *argv, int lastIndexOf);
static JSValue qjs_string_includes_fast(JSContext *ctx, JSValueConst this_val, int argc,
                                        JSValueConst *argv, int magic);

static JSValue js_string_charAt(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_string_charCodeAt(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv);
static JSValue js_string_codePointAt(JSContext *ctx, JSValueConst this_val, int argc,
                                     JSValueConst *argv);
static JSValue js_string_fromCharCode(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv);
static JSValue js_string_fromCodePoint(JSContext *ctx, JSValueConst this_val, int argc,
                                       JSValueConst *argv);
static JSValue qjs_object_keys_fast(JSContext *ctx, JSValueConst obj1, int flags, int kind);
static JSValue js_object_keys(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                              int kind);
static JSValue js_object_hasOwnProperty(JSContext *ctx, JSValueConst this_val, int argc,
                                        JSValueConst *argv);
static JSValue js_object_hasOwn(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static int tjit_asm_bound_call(TJitState *st, JSValue *call_argv, int argc, int is_method);
static __maybe_unused JSValue js_string_localeCompare(JSContext *ctx, JSValueConst this_val,
                                                      int argc, JSValueConst *argv);
static JSValue js_string_toLowerCase(JSContext *ctx, JSValueConst this_val, int argc,
                                     JSValueConst *argv, int to_lower);
static JSValue js_string_indexOf(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv, int lastIndexOf);
static JSValue js_string_substring(JSContext *ctx, JSValueConst this_val, int argc,
                                   JSValueConst *argv);
static JSValue js_string_slice(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_string_toString(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv);
static JSValue js_string_match(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                               int atom);
static JSValue js_string_replace(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv, int is_replaceAll);
static JSValue js_string_split(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_string_includes(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv, int magic);
static JSValue js_string_trim(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                              int magic);
static JSValue js_string_repeat(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static int64_t string_advance_index(JSString *p, int64_t index, bool unicode);

static JSValue js_regexp_constructor_internal(JSContext *ctx, JSValueConst ctor, JSValue pat1,
                                              JSValue bc1);
static JSValue js_regexp_exec(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_regexp_test(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static __maybe_unused JSValue js_regexp_Symbol_match(JSContext *ctx, JSValueConst this_val,
                                                     int argc, JSValueConst *argv);
static __maybe_unused JSValue js_regexp_Symbol_replace(JSContext *ctx, JSValueConst this_val,
                                                       int argc, JSValueConst *argv);
static __maybe_unused JSValue js_regexp_Symbol_split(JSContext *ctx, JSValueConst this_val,
                                                     int argc, JSValueConst *argv);
static __maybe_unused JSValue js_regexp_Symbol_search(JSContext *ctx, JSValueConst this_val,
                                                      int argc, JSValueConst *argv);
static bool js_regexp_split_guard(JSContext *ctx, JSValueConst receiver, JSValueConst input,
                                  JSValueConst limit);
static __maybe_unused JSValue js_regexp_get_flags(JSContext *ctx, JSValueConst this_val);
static JSValue js_regexp_get_flag(JSContext *ctx, JSValueConst this_val, int mask);

static JSValue js_string_constructor(JSContext *ctx, JSValueConst new_target, int argc,
                                     JSValueConst *argv);
static JSValue js_boolean_constructor(JSContext *ctx, JSValueConst new_target, int argc,
                                      JSValueConst *argv);
static JSValue js_number_constructor(JSContext *ctx, JSValueConst new_target, int argc,
                                     JSValueConst *argv);
static JSValue js_number_isNaN(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_number_toString(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv, int magic);
static JSValue js_number_toFixed(JSContext *ctx, JSValueConst this_val, int argc,
                                 JSValueConst *argv);
static JSValue js_number_toExponential(JSContext *ctx, JSValueConst this_val, int argc,
                                       JSValueConst *argv);
static JSValue js_number_toPrecision(JSContext *ctx, JSValueConst this_val, int argc,
                                     JSValueConst *argv);
static JSValue js_parseInt(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_bigint_constructor(JSContext *ctx, JSValueConst new_target, int argc,
                                     JSValueConst *argv);

static JSValue js_object_getPrototypeOf(JSContext *ctx, JSValueConst this_val, int argc,
                                        JSValueConst *argv, int magic);
static JSValue js_object_toString(JSContext *ctx, JSValueConst this_val, int argc,
                                  JSValueConst *argv);
static JSValue js_parseFloat(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_Date_now(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_Date_UTC(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_date_getTime(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_date_setTime(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_date_getTimezoneOffset(JSContext *ctx, JSValueConst this_val, int argc,
                                         JSValueConst *argv);
static JSValue get_date_field(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                              int magic);
static JSValue set_date_field(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                              int magic);
static __exception int get_date_fields(JSContext *ctx, JSValueConst obj, double fields[9],
                                       int is_local, int force);
static double set_date_fields(double fields[7], int is_local);
static int getTimezoneOffset(int64_t time);
static int64_t days_from_year(int64_t y);
static int64_t days_in_year(int64_t y);
static JSValue js_math_random(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_math_min_max(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv,
                               int magic);
static double js_math_floor(double d);
static double js_math_ceil(double d);
static double js_math_round(double a);
static double js_math_trunc(double d);
static double js_math_fabs(double d);
static double js_math_sqrt(double d);
static double js_math_sin(double d);
static double js_math_cos(double d);
static double js_math_tan(double d);
static double js_math_asin(double d);
static double js_math_acos(double d);
static double js_math_atan(double d);
static double js_math_log(double d);
static double js_math_log2(double d);
static double js_math_log10(double d);
static double js_math_exp(double d);
static double js_math_sign(double a);
static double js_math_fround(double a);

static JSValue js_typed_array_get_length(JSContext *ctx, JSValueConst this_val);
static JSValue js_typed_array_get_byteLength(JSContext *ctx, JSValueConst this_val);
static JSValue js_typed_array_get_byteOffset(JSContext *ctx, JSValueConst this_val);
static JSValue js_typed_array_get_buffer(JSContext *ctx, JSValueConst this_val);
static JSValue js_array_buffer_get_byteLength(JSContext *ctx, JSValueConst this_val, int class_id);

static JSValue js_symbol_for(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue JS_NewSymbolInternal(JSContext *ctx, JSString *p, int atom_type);
static JSValue js_function_call(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static JSValue js_function_hasInstance(JSContext *ctx, JSValueConst this_val, int argc,
                                       JSValueConst *argv);
static JSValue js_get_this(JSContext *ctx, JSValueConst this_val);
static JSValue js_create_from_ctor(JSContext *ctx, JSValueConst ctor, int class_id);
static int check_function(JSContext *ctx, JSValueConst obj);
static JSValue js_iterator_proto_iterator(JSContext *ctx, JSValueConst this_val, int argc,
                                          JSValueConst *argv);
static __maybe_unused JSValue js_async_generator_next(JSContext *ctx, JSValueConst this_val,
                                                      int argc, JSValueConst *argv, int magic);
static JSValue js_call_generator_function(JSContext *ctx, JSValueConst func_obj,
                                          JSValueConst this_obj, int argc, JSValueConst *argv,
                                          int flags);
static JSValue js_async_function_call(JSContext *ctx, JSValueConst func_obj, JSValueConst this_obj,
                                      int argc, JSValueConst *argv, int flags);
static JSValue js_async_generator_function_call(JSContext *ctx, JSValueConst func_obj,
                                                JSValueConst this_obj, int argc, JSValueConst *argv,
                                                int flags);

/* ---- 4. Cross-Submodule Internal TJIT Function Contracts ---- */

static TJitCode *tjit_compile_function_ex(JSContext *ctx, JSFunctionBytecode *b,
                                          JSVarRef **live_var_refs);
static TJitCode *tjit_compile_function_tiered(JSContext *ctx, JSFunctionBytecode *b,
                                              JSVarRef **live_var_refs, int tier,
                                              const TJitCode *prev_jc);
static JSValue js_get_this(JSContext *ctx, JSValueConst this_val);
static JSValue js_promise_then(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_promise_catch(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv);
static __maybe_unused int tjit_fast_promise_then_catch(JSContext *ctx, JSObject *fn,
                                                       JSValueConst tval, int argc,
                                                       const JSValue *call_argv, JSValue *pret);
static const uint8_t tjit_op_size[OP_COUNT] = {
#define DEF(id, size, n_pop, n_push, f) size,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
};
static const uint8_t tc_op_npop[OP_COUNT] = {
#define DEF(id, size, n_pop, n_push, f) n_pop,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
};
static const uint8_t tc_op_npush[OP_COUNT] = {
#define DEF(id, size, n_pop, n_push, f) n_push,
#define def(id, size, n_pop, n_push, f)
#include "quickjs-opcode.h"
};
typedef struct TJitObjLitPlan {
    uint32_t obj_pos;
    uint32_t count;
    uint32_t atoms[12];
    uint32_t def_pos[12];
} TJitObjLitPlan;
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
static inline int tjit_is_non_bailout_op_common(const uint8_t *bc, uint32_t pos, int op)
{
    switch (op) {
    case OP_invalid:
    case OP_eval:
    case OP_apply_eval:
    case OP_import:
    case OP_init_ctor:
    case OP_put_super_value:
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
    case OP_get_ref_value:
    case OP_put_ref_value:
    case OP_define_var:
    case OP_check_define_var:
    case OP_define_func:
    case OP_delete_var:
    case OP_using_dispose_init:
    case OP_using_dispose:
    case OP_using_dispose_async:
    case OP_using_dispose_merge:
    case OP_using_dispose_end:
    case OP_using_check:
    case OP_for_await_of_start:
    case OP_return_async:
    case OP_initial_yield:
    case OP_yield:
    case OP_yield_star:
    case OP_async_yield_star:
    case OP_await:
        return 0;
    case OP_special_object:
        return bc[pos + 1] == OP_SPECIAL_OBJECT_THIS_FUNC;
    default:
        return op > 0 && op < OP_COUNT;
    }
}

static inline int tjit_is_thin_self_safe_op(const uint8_t *bc, uint32_t pos, int op)
{
    switch (op) {
    case OP_nop:
    case OP_drop:
    case OP_dup:
    case OP_dup1:
    case OP_dup2:
    case OP_dup3:
    case OP_insert2:
    case OP_insert3:
    case OP_insert4:
    case OP_perm3:
    case OP_perm4:
    case OP_perm5:
    case OP_swap:
    case OP_swap2:
    case OP_nip:
    case OP_nip1:
    case OP_rot3l:
    case OP_rot3r:
    case OP_rot4l:
    case OP_rot5l:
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
    case OP_push_const8:
    case OP_push_const:
    case OP_push_atom_value:
    case OP_push_empty_string:
    case OP_push_bigint_i32:
    case OP_get_loc0:
    case OP_get_loc1:
    case OP_get_loc2:
    case OP_get_loc3:
    case OP_get_loc8:
    case OP_get_loc:
    case OP_get_loc_check:
    case OP_get_loc0_loc1:
    case OP_put_loc0:
    case OP_put_loc1:
    case OP_put_loc2:
    case OP_put_loc3:
    case OP_put_loc8:
    case OP_put_loc:
    case OP_put_loc_check:
    case OP_put_loc_check_init:
    case OP_set_loc0:
    case OP_set_loc1:
    case OP_set_loc2:
    case OP_set_loc3:
    case OP_set_loc8:
    case OP_set_loc:
    case OP_set_loc_uninitialized:
    case OP_inc_loc:
    case OP_dec_loc:
    case OP_add_loc:
    case OP_get_arg0:
    case OP_get_arg1:
    case OP_get_arg2:
    case OP_get_arg3:
    case OP_get_arg:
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
    case OP_get_var:
    case OP_get_var_undef:
    case OP_put_var:
    case OP_put_var_init:
    case OP_neg:
    case OP_plus:
    case OP_dec:
    case OP_inc:
    case OP_post_dec:
    case OP_post_inc:
    case OP_not:
    case OP_lnot:
    case OP_typeof:
    case OP_mul:
    case OP_div:
    case OP_mod:
    case OP_add:
    case OP_sub:
    case OP_pow:
    case OP_shl:
    case OP_sar:
    case OP_shr:
    case OP_and:
    case OP_xor:
    case OP_or:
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
    case OP_typeof_is_undefined:
    case OP_typeof_is_function:
    case OP_if_false8:
    case OP_if_true8:
    case OP_if_false:
    case OP_if_true:
    case OP_goto8:
    case OP_goto16:
    case OP_goto:
    case OP_return:
    case OP_return_undef:
        return 1;
    case OP_special_object:
        return bc[pos + 1] == OP_SPECIAL_OBJECT_THIS_FUNC;
    default:
        return 0;
    }
}

static inline int tjit_op_guarantees_nonref_result(int op)
{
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
    case OP_shr:
    case OP_lnot:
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
    case OP_typeof_is_undefined:
    case OP_typeof_is_function:
    case OP_instanceof:
    case OP_in:
    case OP_private_in:
    case OP_delete:
    case OP_delete_var:
        return 1;
    default:
        return 0;
    }
}

static inline int tjit_call_is_direct_return_tail(const uint8_t *bc, uint32_t bc_len,
                                                  uint32_t next_pos)
{
    if (next_pos >= bc_len)
        return 0;
    uint8_t nop = bc[next_pos];
    if (nop == OP_return)
        return 1;
    if (nop == OP_goto8 || nop == OP_goto16 || nop == OP_goto) {
        int32_t gt = tc_branch_target(bc, next_pos, nop);
        if (gt >= 0 && (uint32_t)gt < bc_len && bc[(uint32_t)gt] == OP_return)
            return 1;
    }
    return 0;
}

static inline uint32_t tjit_prescan_self_call_sites(
    const JSFunctionBytecode *b, const uint8_t *bc, uint32_t bc_len, const uint8_t *boundaries,
    const int32_t *pc_labels, const TJitCallICSite *cic_pool, const TJitCode *prev_jc,
    uint64_t bc_free_epoch, const uint8_t *inlined_call_pcs, uint8_t *out_self_push_pcs,
    uint8_t *out_self_call_modes, int *out_all_non_bailout, int *out_thin_self_safe)
{
    int32_t cand_pc[32];
    uint8_t cand_static[32];
    uint8_t slot_nonref[32];
    int32_t rel_h = 0;
    uint32_t matched = 0;
    int all_ok = 1;
    int thin_ok = 1;

    for (int i = 0; i < 32; i++) {
        cand_pc[i] = -1;
        cand_static[i] = 0;
        slot_nonref[i] = 0;
    }

    for (uint32_t p = 0; p < bc_len;) {
        int op = bc[p];
        int sz = tc_opcode_size(op);
        if (sz <= 0 || p + (uint32_t)sz > bc_len) {
            all_ok = 0;
            thin_ok = 0;
            break;
        }
        if (p == 0u || (boundaries && ((boundaries[p >> 3] >> (p & 7u)) & 1u)) ||
            (pc_labels && pc_labels[p] >= 0)) {
            rel_h = 0;
            for (int i = 0; i < 32; i++) {
                cand_pc[i] = -1;
                cand_static[i] = 0;
                slot_nonref[i] = 0;
            }
        }
        if (!tjit_is_non_bailout_op_common(bc, p, op))
            all_ok = 0;

        if ((op >= OP_call0 && op <= OP_call3) || op == OP_call || op == OP_tail_call) {
            int is_tail = (op == OP_tail_call);
            uint32_t argc =
                (op == OP_call || is_tail) ? get_u16(bc + p + 1u) : (uint32_t)(op - OP_call0);
            int32_t npop = (int32_t)argc + 1;
            int is_inl =
                inlined_call_pcs != NULL && ((inlined_call_pcs[p >> 3] >> (p & 7u)) & 1u) != 0u;
            int matched_here = 0;
            if (!is_inl && argc == (uint32_t)b->arg_count && argc <= 4u && rel_h >= npop &&
                (rel_h - npop) < 32) {
                int32_t h_fn = rel_h - npop;
                int32_t c_pc = cand_pc[h_fn];
                uint8_t c_st = cand_static[h_fn];
                if (c_pc >= 0) {
                    int cic_self = 0, cic_other = 0;
                    if (cic_pool && prev_jc && prev_jc->call_ic_cnt > 0u) {
                        for (uint32_t ci = 0; ci < prev_jc->call_ic_cnt; ci++) {
                            const TJitCallICSite *cs = &cic_pool[prev_jc->call_ic_base + ci];
                            if (cs->pc_off == p) {
                                if (cs->epoch == bc_free_epoch && cs->count >= 1u) {
                                    if (!cs->megamorphic && cs->count == 1u &&
                                        tjit_cic_target_bc(cs->targets[0]) == b)
                                        cic_self = 1;
                                    else
                                        cic_other = 1;
                                }
                                break;
                            }
                        }
                    }
                    if (cic_self || (!cic_other && c_st)) {
                        uint8_t cm = 4u;
                        int all_args_nr = 1;
                        for (uint32_t ai = 0; ai < argc; ai++) {
                            if ((h_fn + 1 + (int32_t)ai) >= 32 ||
                                !slot_nonref[h_fn + 1 + (int32_t)ai]) {
                                all_args_nr = 0;
                                break;
                            }
                        }
                        if (argc == 0u || all_args_nr)
                            cm |= 2u;
                        if (out_self_push_pcs && out_self_call_modes) {
                            out_self_push_pcs[(uint32_t)c_pc >> 3] |=
                                (uint8_t)(1u << ((uint32_t)c_pc & 7u));
                            out_self_call_modes[p] = cm;
                        }
                        matched++;
                        matched_here = 1;
                    }
                }
            }
            if (!matched_here)
                thin_ok = 0;
            if (is_tail || rel_h < npop) {
                rel_h = 0;
                for (int i = 0; i < 32; i++) {
                    cand_pc[i] = -1;
                    cand_static[i] = 0;
                    slot_nonref[i] = 0;
                }
            } else {
                int32_t base_h = rel_h - npop;
                for (int32_t k = base_h; k < 32; k++) {
                    cand_pc[k] = -1;
                    cand_static[k] = 0;
                    slot_nonref[k] = 0;
                }
                rel_h = base_h + 1;
            }
            p += (uint32_t)sz;
            continue;
        }

        if (!tjit_is_thin_self_safe_op(bc, p, op))
            thin_ok = 0;

        if (tc_branch_target(bc, p, op) >= 0 || op == OP_return || op == OP_return_undef ||
            op == OP_return_async || op == OP_throw || op == OP_throw_error || op == OP_ret ||
            op == OP_tail_call || op == OP_tail_call_method || op == OP_for_of_next ||
            op == OP_iterator_close || op == OP_for_in_next || op == OP_copy_data_properties) {
            rel_h = 0;
            for (int i = 0; i < 32; i++) {
                cand_pc[i] = -1;
                cand_static[i] = 0;
                slot_nonref[i] = 0;
            }
            p += (uint32_t)sz;
            continue;
        }

        int32_t npop = (int32_t)tc_op_npop[op];
        int32_t npush = (int32_t)tc_op_npush[op];
        if (op == OP_call_method || op == OP_call_constructor)
            npop = (int32_t)get_u16(bc + p + 1u) + 2;
        else if (op == OP_array_from)
            npop = (int32_t)get_u16(bc + p + 1u);
        else if (op == OP_eval)
            npop = (int32_t)get_u16(bc + p + 1u) + 1;

        int is_cand = 0;
        int is_st_match = 0;
        if (op == OP_special_object && bc[p + 1u] == OP_SPECIAL_OBJECT_THIS_FUNC) {
            is_cand = 1;
            is_st_match = 1;
        } else if (op == OP_get_var) {
            uint32_t atom = get_u32(bc + p + 1u);
            is_cand = 1;
            is_st_match = (b->func_name != JS_ATOM_NULL && atom == (uint32_t)b->func_name);
        } else if ((op >= OP_get_var_ref0 && op <= OP_get_var_ref3) || op == OP_get_var_ref) {
            uint32_t vidx =
                (op == OP_get_var_ref) ? get_u16(bc + p + 1u) : (uint32_t)(op - OP_get_var_ref0);
            is_cand = 1;
            is_st_match = (b->func_name != JS_ATOM_NULL && b->closure_var &&
                           vidx < (uint32_t)b->closure_var_count &&
                           b->closure_var[vidx].var_name == b->func_name);
        } else if ((op >= OP_get_loc0 && op <= OP_get_loc3) || op == OP_get_loc8 ||
                   op == OP_get_loc || op == OP_get_loc_check) {
            uint32_t lidx = (op == OP_get_loc8) ? bc[p + 1u]
                            : (op == OP_get_loc || op == OP_get_loc_check)
                                ? get_u16(bc + p + 1u)
                                : (uint32_t)(op - OP_get_loc0);
            is_cand = 1;
            is_st_match =
                (b->func_name != JS_ATOM_NULL && b->vardefs && lidx < (uint32_t)b->var_count &&
                 b->vardefs[b->arg_count + lidx].var_name == b->func_name);
        } else if ((op >= OP_get_arg0 && op <= OP_get_arg3) || op == OP_get_arg) {
            uint32_t aidx =
                (op == OP_get_arg) ? get_u16(bc + p + 1u) : (uint32_t)(op - OP_get_arg0);
            is_cand = 1;
            is_st_match =
                (b->func_name != JS_ATOM_NULL && b->vardefs && aidx < (uint32_t)b->arg_count &&
                 b->vardefs[aidx].var_name == b->func_name);
        }

        int out_nr = tjit_op_guarantees_nonref_result(op);
        if ((op == OP_push_const8 || op == OP_push_const) && b->cpool) {
            uint32_t cidx = (op == OP_push_const8) ? bc[p + 1u] : get_u32(bc + p + 1u);
            if (cidx < (uint32_t)b->cpool_count && !JS_VALUE_HAS_REF_COUNT(b->cpool[cidx]))
                out_nr = 1;
        } else if ((op == OP_add || op == OP_sub || op == OP_mul || op == OP_div || op == OP_mod) &&
                   rel_h >= 2 && (rel_h - 2) < 32) {
            /* Binary numeric op where at least one operand is a known numeric immediate (e.g. `n - 1`)
             * can NEVER return a BigInt (BigInt mixed with Number throws TypeError), and for `sub/mul/div/mod`
             * `ToNumeric` only ever produces Int32 or Float64 (never a refcounted String/Object)! */
            if (op != OP_add && (slot_nonref[rel_h - 1] == 2u || slot_nonref[rel_h - 2] == 2u))
                out_nr = 2;
        }
        if ((op >= OP_push_minus1 && op <= OP_push_7) || op == OP_push_i8 || op == OP_push_i16 ||
            op == OP_push_i32)
            out_nr = 2;

        if (rel_h < npop) {
            rel_h = 0;
            for (int i = 0; i < 32; i++) {
                cand_pc[i] = -1;
                cand_static[i] = 0;
                slot_nonref[i] = 0;
            }
        } else {
            int32_t base_h = rel_h - npop;
            for (int32_t k = base_h; k < 32; k++) {
                cand_pc[k] = -1;
                cand_static[k] = 0;
                slot_nonref[k] = 0;
            }
            if (is_cand && npop == 0 && npush == 1 && base_h < 32) {
                cand_pc[base_h] = (int32_t)p;
                cand_static[base_h] = (uint8_t)is_st_match;
            }
            if (npush == 1 && base_h < 32 && out_nr > 0)
                slot_nonref[base_h] = (uint8_t)out_nr;
            rel_h = base_h + npush;
        }
        p += (uint32_t)sz;
    }

    if (out_all_non_bailout)
        *out_all_non_bailout = all_ok;
    if (out_thin_self_safe)
        *out_thin_self_safe = (all_ok && thin_ok) ? 1 : 0;
    return matched;
}

static __maybe_unused void tjit_begin_compile_pic_deps(TJitRuntime *jrt, JSFunctionBytecode *b);
static __maybe_unused void tjit_end_compile_pic_deps(TJitRuntime *jrt);
static __maybe_unused void tjit_finalize_compile_pic_deps(TJitRuntime *jrt, TJitCode *jc);
static __maybe_unused void tjit_record_compile_pic_dep(JSRuntime *rt, JSFunctionBytecode *dep_b);
#ifdef ENABLE_DUMPS
#define TJIT_NO_DUMP_FREE(rt_) (!check_dump_flag((rt_), JS_DUMP_FREE))
#define TJIT_DUMP_FREE(rt_) (check_dump_flag((rt_), JS_DUMP_FREE))
#else
#define TJIT_NO_DUMP_FREE(rt_) (1)
#define TJIT_DUMP_FREE(rt_) (0)
#endif
#ifdef QJS_HYBRID_INLINE_PROPERTIES
#define TJIT_NOT_INLINE_PROP(p_) (!qjs_inline_property_current(p_))
#else
#define TJIT_NOT_INLINE_PROP(p_) (1)
#endif
#ifdef QJS_PROPERTY_IC
#define TJIT_SHAPE_IS_PROTO_WEAK(sh_) (((sh_)->is_hashed & JS_IC_PROTO_WEAK) != 0)
#else
#define TJIT_SHAPE_IS_PROTO_WEAK(sh_) (0)
#endif

#ifdef QJS_PROPERTY_IC
#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__)
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
               "little-endian required for JSPropertyICSite.reserved2 upper-byte hints");
#endif
#define TJIT_IC_MRU_STREAK_OFF ((int32_t)offsetof(JSPropertyICSite, reserved2) + 5)
#define TJIT_IC_HOMO_HINT_OFF ((int32_t)offsetof(JSPropertyICSite, reserved2) + 6)

static inline uint16_t tjit_ic_get_homo_hint(const JSPropertyICSite *s)
{
    uint16_t hh = 0;
    memcpy(&hh, (const uint8_t *)s + TJIT_IC_HOMO_HINT_OFF, sizeof(hh));
    return hh;
}

static inline void tjit_ic_set_homo_hint(JSPropertyICSite *s, uint16_t hh)
{
    memcpy((uint8_t *)s + TJIT_IC_HOMO_HINT_OFF, &hh, sizeof(hh));
}

static inline void tjit_ic_update_homo_own_slot(JSPropertyICSite *s, uint32_t slot, int is_exotic)
{
    if (!tjit_ic_is_site_ptr(s))
        return;
    uint16_t cur = tjit_ic_get_homo_hint(s);
    if (cur == 0xFFFFu)
        return;
    if (is_exotic || slot >= 254u) {
        tjit_ic_set_homo_hint(s, 0xFFFFu);
        return;
    }
    uint16_t want = (uint16_t)(slot + 1u);
    if (cur == 0u)
        tjit_ic_set_homo_hint(s, want);
    else if (cur != want)
        tjit_ic_set_homo_hint(s, 0xFFFFu);
}

static inline void tjit_ic_poison_homo_hint(JSPropertyICSite *s)
{
    if (!tjit_ic_is_site_ptr(s))
        return;
    if (tjit_ic_get_homo_hint(s) != 0xFFFFu)
        tjit_ic_set_homo_hint(s, 0xFFFFu);
}

static inline void tjit_ic_sync_site_ways_to_homo_hint(JSPropertyICSite *s, int expect_kind)
{
    if (!tjit_ic_is_site_ptr(s) || tjit_ic_get_homo_hint(s) == 0xFFFFu || s->count == 0)
        return;
    if ((int)s->primary.kind != expect_kind || s->primary.slot >= 254u) {
        tjit_ic_set_homo_hint(s, 0xFFFFu);
        return;
    }
    uint32_t sl = s->primary.slot;
    int nsec = (s->count >= 2 && s->secondary != NULL) ? (int)(s->count - 1) : 0;
    for (int k = 0; k < nsec; k++) {
        if ((int)s->secondary[k].kind != expect_kind || s->secondary[k].slot != sl) {
            tjit_ic_set_homo_hint(s, 0xFFFFu);
            return;
        }
    }
    tjit_ic_update_homo_own_slot(s, sl, 0);
}

static inline int tjit_ic_has_homo_mega(JSPropertyICSite *s, int expect_kind)
{
    if (!tjit_ic_is_site_ptr(s) || !s->megamorphic)
        return 0;
    tjit_ic_sync_site_ways_to_homo_hint(s, expect_kind);
    uint16_t hh = tjit_ic_get_homo_hint(s);
    return (hh >= 1u && hh <= 254u) ? (int)hh : 0;
}

static inline JSPropertyICSite *tc_compile_ic_site(JSContext *ctx, JSFunctionBytecode *b,
                                                   const uint8_t *pc)
{
    if (!js_property_ic_is_ptr(b->property_ic) && ctx->rt->property_ic_warmup != 0)
        return NULL;
    JSPropertyICSite *s = js_ic_site(ctx, b, pc);
    if (!tjit_ic_is_site_ptr(s))
        return NULL;
    tjit_record_compile_pic_dep(ctx->rt, b);
    if (*pc == OP_get_field || *pc == OP_get_field2)
        tjit_ic_sync_site_ways_to_homo_hint(s, JS_IC_OWN);
    else if (*pc == OP_put_field)
        tjit_ic_sync_site_ways_to_homo_hint(s, JS_IC_REPLACE);
    return s;
}
#endif
static __maybe_unused int tjit_fast_grow_array_no_gc(JSContext *ctx, JSObject *p, uint32_t min_len)
{
#if defined(FORCE_GC_AT_MALLOC)
    (void)ctx;
    (void)p;
    (void)min_len;
    return -1;
#else
    if (unlikely(!ctx || !p || min_len > 0x7FFFFFF0u))
        return -1;
    JSRuntime *rt = ctx->rt;
    uint32_t old_size = p->u.array.u1.size;
    uint32_t new_size = old_size + (old_size >> 1);
    if (new_size < 4u)
        new_size = 4u;
    if (new_size < min_len)
        new_size = min_len;
    if (unlikely(new_size > 0x7FFFFFF0u || new_size <= old_size))
        return -1;
    size_t add_bytes = (size_t)(new_size - old_size) * sizeof(JSValue);
    if (unlikely(rt->malloc_state.malloc_size + add_bytes + 512u > rt->malloc_gc_threshold))
        return -1;
    if (unlikely(rt->malloc_state.malloc_limit &&
                 rt->malloc_state.malloc_size + add_bytes + 128u > rt->malloc_state.malloc_limit))
        return -1;
    JSValue *nv =
        (JSValue *)js_realloc_rt(rt, p->u.array.u.values, (size_t)new_size * sizeof(JSValue));
    if (unlikely(!nv))
        return -1;
    p->u.array.u.values = nv;
    p->u.array.u1.size = new_size;
    return 0;
#endif
}
static __maybe_unused int tjit_prepare_arr_pop_push_meta(JSContext *ctx, TJitRuntime *jrt,
                                                         uint32_t atom, int is_push)
{
    if (!jrt || !ctx->std_array_prototype || !ctx->class_proto || !ctx->array_shape ||
        __JS_AtomIsTaggedInt((JSAtom)atom))
        return 0;
    JSValue apv = ctx->class_proto[JS_CLASS_ARRAY];
    if (JS_VALUE_GET_TAG(apv) != JS_TAG_OBJECT)
        return 0;
    JSObject *ap = JS_VALUE_GET_OBJ(apv);
    if (!ap || ap->class_id != JS_CLASS_ARRAY || ctx->array_shape->proto != ap || !ap->shape)
        return 0;
    JSProperty *pr = NULL;
    JSShapeProperty *prs = find_own_property(&pr, ap, (JSAtom)atom);
    if (!prs || (prs->flags & JS_PROP_TMASK) != JS_PROP_NORMAL || !pr)
        return 0;
    JSValue fnv = pr->u.value;
    if (JS_VALUE_GET_TAG(fnv) != JS_TAG_OBJECT)
        return 0;
    JSObject *fno = JS_VALUE_GET_OBJ(fnv);
    if (!fno || fno->class_id != JS_CLASS_C_FUNCTION ||
        fno->u.cfunc.cproto != JS_CFUNC_generic_magic || fno->u.cfunc.magic != 0 ||
        fno->u.cfunc.c_function.generic_magic != (is_push ? js_array_push : TJIT_CFUNC_ARRAY_POP))
        return 0;
    int32_t slot = (int32_t)(pr - ap->prop);
    uint32_t prs_off = (uint32_t)((const uint8_t *)prs - (const uint8_t *)ap->shape);
    if (slot < 0 || slot > 4096)
        return 0;
    jrt->ap_fast_sh = ap->shape;
    if (is_push) {
        jrt->ap_push_fn = fno;
        jrt->ap_push_slot = slot;
        jrt->ap_push_prs_off = prs_off;
        jrt->ap_push_atom = atom;
    } else {
        jrt->ap_pop_fn = fno;
        jrt->ap_pop_slot = slot;
        jrt->ap_pop_prs_off = prs_off;
        jrt->ap_pop_atom = atom;
    }
    return 1;
}
static int tjit_revalidate_ctor_final_epoch(JSContext *ctx, JSObject *p_fn, TJitCtorCache *cache,
                                            uint64_t ep);
#ifdef __x86_64__
static int tc_decode_get_slot(const uint8_t *bc, uint32_t pos, int *pbase, uint32_t *pidx,
                              uint32_t *psz);
static int tc_is_general_inlineable_callee_ex(JSContext *ctx, JSFunctionBytecode *caller_b,
                                              JSFunctionBytecode *cb, int is_method, uint32_t argc,
                                              int32_t sp_after_pop, uint32_t max_bc_len,
                                              uint8_t *out_uses_this);
static int tc_scan_sro_callee_quick(JSContext *ctx, JSFunctionBytecode *caller_b,
                                    JSFunctionBytecode *cb, int is_method, uint32_t max_bc_len);
static int tjit_has_inlineable_ctor_ic(const TJitRuntime *jrt, const TJitCode *old_jc);
static uint8_t *tc_try_prepare_cca_stub(JSContext *ctx, TJitRuntime *jrt, uint32_t atom);
static uint8_t *tc_try_prepare_arr_pop_push_stub(JSContext *ctx, TJitRuntime *jrt, uint32_t atom,
                                                 int is_push);
static uint8_t *tjit_ensure_mega_this_put_stub(TJitRuntime *jrt);
static uint8_t *tjit_ensure_gen_for_of_next_stub(TJitRuntime *jrt);
static uint8_t *tjit_ensure_light_call_stub(TJitRuntime *jrt);
#endif

static void tjit_capture_backtrace_if_needed(JSContext *ctx);
static void tjit_materialize_thin_self_chain(TJitState *leaf_st);
static int tjit_tco_poll_interrupts(TJitState *st, JSContext *ctx);
static void tjit_lazy_init_leaf_sf(TJitState *st);
static inline void tjit_ensure_leaf_sf_pc(TJitState *st, uint32_t pc_advance)
{
    if (unlikely(st->sf == NULL))
        tjit_lazy_init_leaf_sf(st);
    st->sf->cur_pc = st->pc + pc_advance;
}
static void tjit_asm_free_obj(JSContext *ctx, JSObject *obj);
static void tjit_asm_free_vals(JSContext *ctx, JSValue *vals, uint32_t n);
static void tjit_asm_free_val_ctx(JSContext *ctx, void *ptr, int32_t tag);
static void tjit_asm_free_val_st(TJitState *st, void *ptr, int32_t tag);
static inline int tjit_try_fast_free_leaf_obj(JSRuntime *rt, JSObject *p);
static inline int tjit_af6_exec_enabled(void)
{
    static uint8_t cached = 0;
    uint8_t m = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (unlikely(m == 0)) {
        const char *env = getenv("QJS_RJIT_DISABLE_AF6_EXEC");
        m = (env && env[0] == '1') ? 2u : 1u;
        __atomic_store_n(&cached, m, __ATOMIC_RELAXED);
    }
    return m == 1u;
}
static int tjit_try_fast_free_leaf_obj_slow(JSRuntime *rt, JSObject *p);
static __maybe_unused TJitClosSite *
tjit_alloc_clos_site(TJitRuntime *jrt, const JSFunctionBytecode *b, JSFunctionBytecode *ccb);
static __maybe_unused JSObject *tjit_fast_fclosure_site_cold(JSContext *ctx, TJitState *st,
                                                             const TJitClosSite *site);
#ifdef __x86_64__
static __maybe_unused uint8_t *tjit_ensure_recycle_rc1_obj_stub(TJitRuntime *jrt);
static __maybe_unused uint8_t *tjit_ensure_free_vals_stub(TJitRuntime *jrt);
static inline __maybe_unused uint64_t tjit_free_vals_fn_addr(TJitRuntime *jrt)
{
    uint8_t *st = jrt ? tjit_ensure_free_vals_stub(jrt) : NULL;
    return st ? (uint64_t)(uintptr_t)st : (uint64_t)(uintptr_t)tjit_asm_free_vals;
}
static inline __maybe_unused void tjit_emit_call_free_vals(TJitBuf *c, TJitRuntime *jrt)
{
    uint8_t *st = jrt ? tjit_ensure_free_vals_stub(jrt) : NULL;
    if (st) {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)st);
        x_call_reg(c, X_RAX);
    } else {
        x_mov_ri64(c, X_RAX, (uint64_t)(uintptr_t)tjit_asm_free_vals);
        x_call_c_reg(c, X_RAX);
    }
}
#endif
static inline void tjit_dec_or_free_val(JSContext *ctx, JSValue v);
static int tjit_try_fast_free_completed_gen_ex(JSRuntime *rt, JSObject *p, int already_unlinked);
typedef struct TJitHeapVrefsNode {
    struct TJitHeapVrefsNode *next;
    JSStackFrame *sf;
    JSVarRef *vrefs[];
} TJitHeapVrefsNode;

static int tjit_ensure_heap_vrefs_for_sf(JSContext *ctx, JSStackFrame *sf, JSFunctionBytecode *b);
static void tjit_close_var_refs_fast(JSRuntime *rt, JSStackFrame *sf);
#ifdef QJS_DEBUGGER
static inline void tjit_dbg_record_elided_argc(TJitRuntime *jrt, JSStackFrame *sf,
                                               JSFunctionBytecode *b, JSValue *var_buf,
                                               JSValue *arg_buf, int argc)
{
    if (!jrt || !sf || !b)
        return;
    for (uint32_t i = 0; i < TJIT_DBG_ELIDED_ARGC_CAP; i++) {
        if (jrt->dbg_elided_argc[i].sf == (void *)sf) {
            jrt->dbg_elided_argc[i].b = (void *)b;
            jrt->dbg_elided_argc[i].var_buf = (void *)var_buf;
            jrt->dbg_elided_argc[i].arg_buf = (void *)arg_buf;
            jrt->dbg_elided_argc[i].argc = (int32_t)argc;
            return;
        }
    }
    uint32_t slot = jrt->dbg_elided_argc_next++ & (TJIT_DBG_ELIDED_ARGC_CAP - 1u);
    jrt->dbg_elided_argc[slot].sf = (void *)sf;
    jrt->dbg_elided_argc[slot].b = (void *)b;
    jrt->dbg_elided_argc[slot].var_buf = (void *)var_buf;
    jrt->dbg_elided_argc[slot].arg_buf = (void *)arg_buf;
    jrt->dbg_elided_argc[slot].argc = (int32_t)argc;
}

static __maybe_unused int tjit_dbg_lookup_elided_argc(JSRuntime *rt, JSStackFrame *sf,
                                                      JSFunctionBytecode *b, int *out_argc)
{
    TJitRuntime *jrt = rt ? rt->tjit_rt : NULL;
    if (!jrt || !sf || !b)
        return 0;
    for (uint32_t i = 0; i < TJIT_DBG_ELIDED_ARGC_CAP; i++) {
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
static void tjit_try_collapse_self_vref_rc1(JSRuntime *rt, JSObject *obj);
static void tjit_asm_close_vrefs(JSContext *ctx, JSStackFrame *sf);
static int tjit_try_fast_create_generator(JSContext *ctx, JSValue func_obj, JSValue this_val,
                                          int argc, JSValue *call_argv, int take_ownership,
                                          JSValue *pret);
static int tjit_asm_gen_fn_call(TJitState *st, JSValue *call_argv, int argc, int mode);
static void tjit_asm_unwind_exc(TJitState *cst, JSValue *stack_buf);

static inline int tjit_try_get_obj_str_key(JSContext *ctx, JSObject *p, JSString *str,
                                           JSValue *out_val);
static inline int tjit_iter_proto_no_return(JSContext *ctx, TJitRuntime *jrt);
static int tjit_materialize_fast_arr_iter(JSContext *ctx, JSValue *slot);
static int tjit_for_of_next_gen_direct(JSContext *ctx, JSValue *sp, int offset);
static int tjit_close_gen_fast(JSContext *ctx, JSValue gen_val);
static int tjit_step_async_gen_unboxed(JSContext *ctx, JSValue gen_val, JSValue *out_val,
                                       int *out_done);

static inline int tjit_direct_call_cfunc(JSContext *ctx, JSValueConst func_obj,
                                         JSValueConst this_val, int argc, JSValue *call_argv,
                                         JSValue *pret);
static inline int tjit_direct_call_coro_fn(JSContext *ctx, JSValueConst func_obj,
                                           JSValueConst this_val, int argc, JSValue *call_argv,
                                           JSValue *pret);
static int tjit_slow_call(TJitState *st, int argc, int is_method);
static JSValue tjit_fast_json_parse(JSContext *ctx, JSValueConst text_val, int *p_ok);
static JSValue tjit_fast_json_stringify(JSContext *ctx, JSValueConst obj, JSValueConst replacer,
                                        JSValueConst space0, int *p_ok);
static int tjit_fast_regexp_exec_zbt(JSContext *ctx, JSValueConst rx_val, JSValueConst str_val,
                                     int from_match, JSValue *pret);
static int tjit_fast_regexp_replace_plain8(JSContext *ctx, JSString *sp, JSValueConst rx_val,
                                           JSString *repp, int is_all, int check_sr, JSValue *pret);
static int tjit_fast_regexp_replace_subst8(JSContext *ctx, JSString *sp, JSValueConst rx_val,
                                           JSString *repp, int is_all, int check_sr, JSValue *pret);
static int tjit_fast_regexp_replace_fn8(JSContext *ctx, TJitState *st, JSString *sp,
                                        JSValueConst rx_val, JSValueConst rep_fn, int is_all,
                                        int check_sr, JSValue *pret);
static int tjit_fast_regexp_replace_miss16(JSContext *ctx, JSString *sp, JSValueConst rx_val,
                                           int is_all, int check_sr, JSValue *pret);
static int tjit_fast_regexp_split_0cap8(JSContext *ctx, JSString *sp, JSValueConst rx_val,
                                        uint32_t lim, JSValue *pret);
static JSValue tjit_fast_regexp_match_nonglobal(JSContext *ctx, JSValueConst str_val,
                                                JSValueConst rx_val, int check_sm_prop, int *p_ok);
static int tjit_fast_regexp_test_zbt(JSContext *ctx, JSValueConst rx_val, JSValueConst str_val,
                                     int from_bool_fusion, JSValue *pret);
static JSValue tjit_fast_regexp_search(JSContext *ctx, JSValueConst str_val, JSValueConst rx_val,
                                       int check_ss_prop, int *p_ok);
static JSValue tjit_fast_regexp_match_bool_zbt(JSContext *ctx, JSValueConst str_val,
                                               JSValueConst rx_val, int check_sm_prop, int *p_ok);
static inline bool tjit_caller_is_bool_test(const TJitState *st)
{
    if (!st || !st->b || !st->pc)
        return false;
    const uint8_t *bc = st->b->byte_code_buf;
    uint32_t bc_len = (uint32_t)st->b->byte_code_len;
    if (st->pc < bc || (size_t)(st->pc - bc) + 4u > (size_t)bc_len)
        return false;
    if (st->pc[0] != OP_call_method || get_u16(st->pc + 1) != 1u)
        return false;
    uint8_t nop = st->pc[3];
    if (nop != OP_if_false && nop != OP_if_true && nop != OP_if_false8 && nop != OP_if_true8 &&
        nop != OP_lnot)
        return false;
    const TJitCode *jc = st->b->tjit_code;
    if (jc && unlikely(jc->inl_call_cnt > 0 && jc->inl_calls != NULL)) {
        uint32_t call_off = (uint32_t)(st->pc - bc);
        const TJitInlineCallSite *ics = (const TJitInlineCallSite *)jc->inl_calls;
        for (uint16_t k = 0; k < jc->inl_call_cnt; k++) {
            if (ics[k].caller_call_pos == call_off)
                return false;
        }
    }
    return true;
}
static void tjit_flush_re_exec_shape_cache(JSRuntime *rt, TJitRuntime *jrt);
static void tjit_free_re_exec_shape_cache(JSRuntime *rt, TJitRuntime *jrt);
static inline __attribute__((always_inline)) JSValue tjit_alloc_object_with_cap(JSContext *ctx,
                                                                                JSShape *sh,
                                                                                uint32_t pre_cap);
static JSValue tjit_json_alloc_arr_fast(JSContext *ctx, uint32_t cnt, const JSValue *els);
static inline __attribute__((always_inline)) JSValue
tjit_ctor_alloc_this(JSContext *ctx, JSValueConst new_target, JSObject *p, TJitCtorCache *cache,
                     int allow_fallback_create);

/* Cached compiler-layout bitfield offsets/masks (probed once per process) */
typedef struct TJitBitfieldLayout {
    uint8_t ready;
    uint16_t obj_exotic_off;
    uint8_t obj_exotic_mask;
    uint16_t obj_proto_off;
    uint8_t obj_proto_mask;
    uint16_t obj_ext_off;
    uint8_t obj_ext_mask;
    uint16_t obj_fast_arr_off;
    uint8_t obj_fast_arr_mask;
    uint16_t obj_free_mark_off;
    uint8_t obj_free_mark_mask;
    uint16_t obj_htmldda_off;
    uint8_t obj_htmldda_mask;
    uint16_t obj_ctor_off;
    uint8_t obj_ctor_mask;
    uint16_t obj_tflags8_off;
    uint8_t obj_tflags8_mask;
    uint16_t obj_tflags32_off;
    uint8_t obj_tflags32_mask;
    uint16_t obj_tflags64_off;
    uint8_t obj_tflags64_mask;
    uint16_t obj_tflags1_off;
    uint8_t obj_tflags1_mask;
    uint8_t obj_tflags1_bit;
    uint16_t obj_tcap64_off;
    uint8_t obj_tcap64_mask;
    uint16_t obj_tflags_other_off;
    uint8_t obj_tflags_other_mask;
    uint16_t rt_gc_phase_off;
    uint8_t rt_gc_phase_mask;
    uint16_t vr_detached_off;
    uint8_t vr_detached_mask;
    uint16_t vr_coro_off;
    uint8_t vr_coro_mask;
    uint16_t fb_strict_off;
    uint8_t fb_strict_mask;
    uint16_t fb_derived_off;
    uint8_t fb_derived_mask;
    uint16_t ctx_sap_off;
    uint8_t ctx_sap_mask;
    uint16_t str_ak_off;
    uint8_t str_atom_mask;
    uint8_t str_kind_mask;
    uint8_t str_kind_normal;
    uint8_t str_kind_slice;
    uint8_t obj_hdr32_ok;
    uint8_t obj_arr_hdr32_ok;
    uint16_t obj_hdr32_off;
    uint32_t obj_plain_hdr32_mask;
    uint32_t obj_plain_hdr32_val;
    uint32_t obj_arr_hdr32_mask;
    uint32_t obj_arr_hdr32_val;
} TJitBitfieldLayout;

static __attribute__((noinline)) void tjit_bf_layout_init(TJitBitfieldLayout *pL)
{
    TJitBitfieldLayout tmp;
    memset(&tmp, 0, sizeof(tmp));
    JSObject d1, d2, d3, d4, d5, d6, d7, d8, d9, d10, d11, d12, d13;
    memset(&d13, 0, sizeof(d13));
    d13.turbo_obj_flags = TJIT_TURBO_SELF_VREF;
    memset(&d1, 0, sizeof(d1));
    d1.is_exotic = 1;
    memset(&d2, 0, sizeof(d2));
    d2.is_prototype = 1;
    memset(&d3, 0, sizeof(d3));
    d3.extensible = 1;
    memset(&d4, 0, sizeof(d4));
    d4.fast_array = 1;
    memset(&d5, 0, sizeof(d5));
    d5.free_mark = 1;
    memset(&d6, 0, sizeof(d6));
    d6.is_HTMLDDA = 1;
    memset(&d7, 0, sizeof(d7));
    d7.is_constructor = 1;
    memset(&d8, 0, sizeof(d8));
    d8.turbo_obj_flags = 32u;
    memset(&d9, 0, sizeof(d9));
    d9.turbo_obj_flags = 64u;
    memset(&d10, 0, sizeof(d10));
    d10.turbo_obj_flags = TJIT_TURBO_CAP64;
    memset(&d11, 0, sizeof(d11));
    d11.turbo_obj_flags = (uint8_t)(0x7fu & ~32u);
    memset(&d12, 0, sizeof(d12));
    d12.turbo_obj_flags = 8u;
    for (size_t k = 0; k < sizeof(JSObject); k++) {
        if (((uint8_t *)&d1)[k]) {
            tmp.obj_exotic_off = (uint16_t)k;
            tmp.obj_exotic_mask = ((uint8_t *)&d1)[k];
        }
        if (((uint8_t *)&d2)[k]) {
            tmp.obj_proto_off = (uint16_t)k;
            tmp.obj_proto_mask = ((uint8_t *)&d2)[k];
        }
        if (((uint8_t *)&d3)[k]) {
            tmp.obj_ext_off = (uint16_t)k;
            tmp.obj_ext_mask = ((uint8_t *)&d3)[k];
        }
        if (((uint8_t *)&d4)[k]) {
            tmp.obj_fast_arr_off = (uint16_t)k;
            tmp.obj_fast_arr_mask = ((uint8_t *)&d4)[k];
        }
        if (((uint8_t *)&d5)[k]) {
            tmp.obj_free_mark_off = (uint16_t)k;
            tmp.obj_free_mark_mask = ((uint8_t *)&d5)[k];
        }
        if (((uint8_t *)&d6)[k]) {
            tmp.obj_htmldda_off = (uint16_t)k;
            tmp.obj_htmldda_mask = ((uint8_t *)&d6)[k];
        }
        if (((uint8_t *)&d7)[k]) {
            tmp.obj_ctor_off = (uint16_t)k;
            tmp.obj_ctor_mask = ((uint8_t *)&d7)[k];
        }
        if (((uint8_t *)&d8)[k]) {
            tmp.obj_tflags32_off = (uint16_t)k;
            tmp.obj_tflags32_mask = ((uint8_t *)&d8)[k];
        }
        if (((uint8_t *)&d9)[k]) {
            tmp.obj_tflags64_off = (uint16_t)k;
            tmp.obj_tflags64_mask = ((uint8_t *)&d9)[k];
        }
        if (((uint8_t *)&d10)[k]) {
            tmp.obj_tcap64_off = (uint16_t)k;
            tmp.obj_tcap64_mask = ((uint8_t *)&d10)[k];
        }
        if (((uint8_t *)&d11)[k]) {
            tmp.obj_tflags_other_off = (uint16_t)k;
            tmp.obj_tflags_other_mask = ((uint8_t *)&d11)[k];
        }
        if (((uint8_t *)&d12)[k]) {
            tmp.obj_tflags8_off = (uint16_t)k;
            tmp.obj_tflags8_mask = ((uint8_t *)&d12)[k];
        }
        if (((uint8_t *)&d13)[k]) {
            uint8_t m1 = ((uint8_t *)&d13)[k];
            tmp.obj_tflags1_off = (uint16_t)k;
            tmp.obj_tflags1_mask = m1;
            tmp.obj_tflags1_bit = (uint8_t)__builtin_ctz((unsigned)m1);
        }
    }
    {
        JSRuntime dr;
        memset(&dr, 0, sizeof(dr));
        dr.gc_phase = (JSGCPhaseEnum)0xFF;
        for (size_t k = 0; k < sizeof(dr); k++) {
            if (((uint8_t *)&dr)[k]) {
                tmp.rt_gc_phase_off = (uint16_t)k;
                tmp.rt_gc_phase_mask = ((uint8_t *)&dr)[k];
                break;
            }
        }
    }
    JSVarRef dv, dv2;
    memset(&dv, 0, sizeof(dv));
    dv.is_detached = 1;
    memset(&dv2, 0, sizeof(dv2));
    dv2.is_coro = 1;
    for (size_t k = 0; k < sizeof(dv); k++) {
        if (((uint8_t *)&dv)[k]) {
            tmp.vr_detached_off = (uint16_t)k;
            tmp.vr_detached_mask = ((uint8_t *)&dv)[k];
        }
        if (((uint8_t *)&dv2)[k]) {
            tmp.vr_coro_off = (uint16_t)k;
            tmp.vr_coro_mask = ((uint8_t *)&dv2)[k];
        }
    }
    JSFunctionBytecode fb1, fb2;
    memset(&fb1, 0, sizeof(fb1));
    fb1.is_strict_mode = 1;
    memset(&fb2, 0, sizeof(fb2));
    fb2.is_derived_class_constructor = 1;
    for (size_t k = 0; k < sizeof(fb1); k++) {
        if (((uint8_t *)&fb1)[k]) {
            tmp.fb_strict_off = (uint16_t)k;
            tmp.fb_strict_mask = ((uint8_t *)&fb1)[k];
        }
        if (((uint8_t *)&fb2)[k]) {
            tmp.fb_derived_off = (uint16_t)k;
            tmp.fb_derived_mask = ((uint8_t *)&fb2)[k];
        }
    }
    JSContext dc;
    memset(&dc, 0, sizeof(dc));
    dc.std_array_prototype = 1;
    for (size_t k = 0; k < sizeof(dc); k++) {
        if (((uint8_t *)&dc)[k]) {
            tmp.ctx_sap_off = (uint16_t)k;
            tmp.ctx_sap_mask = ((uint8_t *)&dc)[k];
            break;
        }
    }
    {
        JSString sat, skm, skn, sks;
        memset(&sat, 0, sizeof(sat));
        sat.atom_type = 3;
        memset(&skm, 0, sizeof(skm));
        skm.kind = 3;
        memset(&skn, 0, sizeof(skn));
        skn.kind = JS_STRING_KIND_NORMAL;
        memset(&sks, 0, sizeof(sks));
        sks.kind = JS_STRING_KIND_SLICE;
        for (size_t k = 0; k < sizeof(sat); k++) {
            if (((uint8_t *)&sat)[k]) {
                tmp.str_ak_off = (uint16_t)k;
                tmp.str_atom_mask = ((uint8_t *)&sat)[k];
                tmp.str_kind_mask = ((uint8_t *)&skm)[k];
                tmp.str_kind_normal = ((uint8_t *)&skn)[k];
                tmp.str_kind_slice = ((uint8_t *)&sks)[k];
                break;
            }
        }
    }
    {
        size_t cid_off = offsetof(JSObject, class_id);
        size_t w_off = cid_off & ~(size_t)3u;
        if (w_off + 4u <= sizeof(JSObject) && cid_off + 2u <= w_off + 4u &&
            tmp.obj_proto_off >= w_off && tmp.obj_proto_off < w_off + 4u &&
            tmp.obj_exotic_off >= w_off && tmp.obj_exotic_off < w_off + 4u &&
            tmp.obj_tflags_other_off >= w_off && tmp.obj_tflags_other_off < w_off + 4u) {
            JSObject dm, dv;
            memset(&dm, 0, sizeof(dm));
            dm.is_prototype = 1;
            dm.is_exotic = 1;
            dm.turbo_obj_flags = (uint8_t)(0x7fu & ~32u);
            dm.class_id = 0xFFFFu;
            memset(&dv, 0, sizeof(dv));
            dv.class_id = JS_CLASS_OBJECT;
            memcpy(&tmp.obj_plain_hdr32_mask, ((const uint8_t *)&dm) + w_off, 4);
            memcpy(&tmp.obj_plain_hdr32_val, ((const uint8_t *)&dv) + w_off, 4);
            tmp.obj_hdr32_off = (uint16_t)w_off;
            tmp.obj_hdr32_ok = 1;
            if (tmp.obj_fast_arr_off >= w_off && tmp.obj_fast_arr_off < w_off + 4u &&
                tmp.obj_ext_off >= w_off && tmp.obj_ext_off < w_off + 4u) {
                JSObject dam, dav;
                memset(&dam, 0, sizeof(dam));
                dam.is_prototype = 1;
                dam.turbo_obj_flags = (uint8_t)(0x7fu & ~32u);
                dam.fast_array = 1;
                dam.extensible = 1;
                dam.class_id = 0xFFFFu;
                memset(&dav, 0, sizeof(dav));
                dav.fast_array = 1;
                dav.extensible = 1;
                dav.class_id = JS_CLASS_ARRAY;
                memcpy(&tmp.obj_arr_hdr32_mask, ((const uint8_t *)&dam) + w_off, 4);
                memcpy(&tmp.obj_arr_hdr32_val, ((const uint8_t *)&dav) + w_off, 4);
                tmp.obj_arr_hdr32_ok = 1;
            }
        }
    }
    tmp.ready = 1;
    *pL = tmp;
    __atomic_store_n(&pL->ready, 1, __ATOMIC_RELEASE);
}

static inline const TJitBitfieldLayout *tjit_bf_layout(void)
{
    static TJitBitfieldLayout L;
    if (unlikely(!__atomic_load_n(&L.ready, __ATOMIC_ACQUIRE)))
        tjit_bf_layout_init(&L);
    return &L;
}

#endif /* QUICKJS_TURBO_TJIT_INTERNAL_H */
static __maybe_unused JSValue js_promise_constructor(JSContext *ctx, JSValueConst new_target,
                                                     int argc, JSValueConst *argv);
static __maybe_unused int tjit_asm_new_promise(TJitState *st, JSValue *call_argv, int argc);
static __maybe_unused JSValue js_map_constructor(JSContext *ctx, JSValueConst new_target, int argc,
                                                 JSValueConst *argv, int magic);
static __maybe_unused JSValue qjs_map_new_empty_fast(JSContext *ctx, JSValueConst new_target,
                                                     int class_id, bool is_weak);
static __maybe_unused int tjit_asm_new_map_set(TJitState *st, JSValue *call_argv, int argc);
static __maybe_unused int tjit_is_callable_obj(JSContext *ctx, JSObject *p);
static inline int tjit_array_iter_intact(JSContext *ctx, TJitRuntime *jrt);
static inline int tjit_set_iter_intact(JSContext *ctx, TJitRuntime *jrt);
static inline int tjit_try_fast_get_prim_proto_prop(JSContext *ctx, JSValueConst recv, JSAtom atom,
                                                    JSValue *out_val);
static __maybe_unused int tjit_invoke_cfunc_unwrapped(JSContext *ctx, TJitState *st, JSValue fn_val,
                                                      JSObject *fn, JSValueConst tval, int argc,
                                                      JSValue *argv, JSValue *pret);
static __maybe_unused int tjit_try_fast_array_from_iter(JSContext *ctx, JSValueConst this_val,
                                                        int argc, JSValueConst *argv,
                                                        JSValue *pret);
