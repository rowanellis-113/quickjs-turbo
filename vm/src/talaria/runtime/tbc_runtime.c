/*
 * Talaria TBC v1 Dual-Tier Execution Engine & Loader for QuickJS-Turbo (.qbc AOT)
 *
 * Executes offline-compiled Talaria Typed Register Bytecode (TBC v1) embedded inside
 * QuickJS-Turbo QBC v2/v3/v4 images with zero external C compiler dependencies:
 *   - Tier-A (Universal Portable / TVM Jitless): Zero-Frame computed-goto typed register VM
 *   - Tier-B (TJIT Native on x86-64): Microsecond in-process W^X machine-code lowering
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__wasi__) && !defined(_REENTRANT)
#define TLR_SINGLE_THREAD_TLS 1
#else
#include <pthread.h>
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

#include "quickjs.h"
#include "tbc_format.h"

#if !defined(_WIN32) && (defined(__GNUC__) || defined(__clang__))
#define TLR_HIDDEN __attribute__((visibility("hidden")))
#else
#define TLR_HIDDEN
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define TLR_LIKELY(x) (x)
#define TLR_UNLIKELY(x) (x)
#define TLR_UNUSED
#define TLR_ALWAYS_INLINE __forceinline
#define TLR_NOINLINE __declspec(noinline)
#define TLR_THREAD __declspec(thread)
#define TLR_ALIGN64 __declspec(align(64))
#elif defined(_MSC_VER) && defined(__clang__)
#define TLR_LIKELY(x) __builtin_expect(!!(x), 1)
#define TLR_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define TLR_UNUSED __attribute__((unused))
#define TLR_ALWAYS_INLINE inline __attribute__((always_inline))
#define TLR_NOINLINE __attribute__((noinline))
#define TLR_THREAD __declspec(thread)
#define TLR_ALIGN64 __declspec(align(64))
#elif defined(__GNUC__) || defined(__clang__)
#define TLR_LIKELY(x) __builtin_expect(!!(x), 1)
#define TLR_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define TLR_UNUSED __attribute__((unused))
#define TLR_ALWAYS_INLINE inline __attribute__((always_inline))
#define TLR_NOINLINE __attribute__((noinline))
#define TLR_THREAD __thread
#define TLR_ALIGN64 __attribute__((aligned(64)))
#else
#define TLR_LIKELY(x) (x)
#define TLR_UNLIKELY(x) (x)
#define TLR_UNUSED
#define TLR_ALWAYS_INLINE inline
#define TLR_NOINLINE
#define TLR_THREAD _Thread_local
#define TLR_ALIGN64 _Alignas(64)
#endif

#ifdef _WIN32
#define TLR_INC64(p) InterlockedIncrement64((volatile LONG64 *)(p))
#define TLR_LOAD64(p) ((uint64_t)InterlockedCompareExchange64((volatile LONG64 *)(p), 0, 0))
#define TLR_LOAD32(p) ((int)InterlockedCompareExchange((volatile LONG *)(p), 0, 0))
#define TLR_STORE32(p, v) ((void)InterlockedExchange((volatile LONG *)(p), (LONG)(v)))
#define TLR_CAS32(p, o, n) (InterlockedCompareExchange((volatile LONG *)(p), (n), (o)) == (o))
#define TLR_LOCK_EXCH(p) InterlockedExchange((volatile LONG *)(p), 1)
#define TLR_LOCK_REL(p) InterlockedExchange((volatile LONG *)(p), 0)
#else
#define TLR_INC64(p) __atomic_fetch_add((p), 1ULL, __ATOMIC_RELAXED)
#define TLR_LOAD64(p) __atomic_load_n((p), __ATOMIC_RELAXED)
#define TLR_LOAD32(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define TLR_STORE32(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define TLR_CAS32(p, o, n) __sync_bool_compare_and_swap((p), (o), (n))
#define TLR_LOCK_EXCH(p) __atomic_exchange_n((p), 1, __ATOMIC_ACQUIRE)
#define TLR_LOCK_REL(p) __atomic_store_n((p), 0, __ATOMIC_RELEASE)
#endif

/* Cross-TU Talaria Bridge symbols inside libqjs */
typedef int (*TlrZeroFrameKernelFn)(JSContext *ctx, void *b_ptr, void *func_obj_ptr,
                                    JSValue this_val, int argc, const JSValue *argv,
                                    const uint16_t *cap_map, JSValue *out_ret);
typedef struct TlrZeroFrameDesc {
    TlrZeroFrameKernelFn fn;
    uint16_t num_captures;
    const char *const *capture_names;
    uint16_t *cap_map;
} TlrZeroFrameDesc;
typedef struct TlrZeroFrameTable {
    const TlrZeroFrameDesc *descs;
    uint32_t count;
    int (*ensure_ctx)(JSContext *ctx);
    void (*free_rt)(JSRuntime *rt);
} TlrZeroFrameTable;

TLR_HIDDEN void JS_TalariaRegisterTableRT(JSRuntime *rt, const TlrZeroFrameTable *table);
TLR_HIDDEN int JS_TalariaPollInterrupt(JSContext *ctx);
TLR_HIDDEN JSValue JS_TalariaGetGlobalVarObj(JSContext *ctx);
TLR_HIDDEN int JS_TalariaDefaultArrayIterOk(JSContext *ctx);
TLR_HIDDEN int32_t JS_TalariaGetComparatorId(const void *bc_ptr);
TLR_HIDDEN uint32_t JS_TalariaGetStringHeaderSize(void);
TLR_HIDDEN JSValue JS_TalariaNewShapedObject(JSContext *ctx, JSValue *p_tmpl, int count,
                                             const JSAtom *atoms, const JSValue *values);
TLR_HIDDEN JSValue JS_TalariaNewShapedObjectProto(JSContext *ctx, JSValue *p_tmpl,
                                                  JSValue proto_val, int count, const JSAtom *atoms,
                                                  const JSValue *values);
TLR_HIDDEN JSValue JS_TalariaNewSubArray(JSContext *ctx, JSValue *p_tmpl, JSValueConst ctor_val,
                                         JSValueConst proto_val, JSAtom push_atom);
TLR_HIDDEN int JS_TalariaMapGet(JSContext *ctx, JSValueConst obj, JSValueConst key, JSValue *out);
TLR_HIDDEN int JS_TalariaCollectionHas(JSContext *ctx, JSValueConst obj, JSValueConst key,
                                       int is_set, int *out_has);
TLR_HIDDEN int JS_TalariaCollectionAddSet(JSContext *ctx, JSValueConst obj, JSValueConst key,
                                          JSValueConst val, int is_set, JSValue *out_norm_key,
                                          JSValue *out_old_val);
TLR_HIDDEN void JS_TalariaCollectionUndo(JSContext *ctx, JSValueConst obj, JSValue norm_key,
                                         JSValue old_val, int action);
TLR_HIDDEN JSValue JS_TalariaNumberToStringRadix(JSContext *ctx, double d, int radix,
                                                 int check_only);
TLR_HIDDEN JSAtom JS_TalariaSymbolToAtom(JSRuntime *rt, JSValueConst sym);
TLR_HIDDEN uint16_t JS_TalariaGetKernelId(const void *bc_ptr);
TLR_HIDDEN uint16_t JS_TalariaGetAnyKernelId(const void *bc_ptr);
TLR_HIDDEN int JS_TalariaRegisterTbcBlob(JSContext *ctx, const uint8_t *buf, size_t len,
                                         uint16_t *out_kid_base, uint16_t *out_cid_base);

/* Verified 64-bit & 32-bit (WASM32 / ARM32 / x86) QuickJS-Turbo internal ABI offsets */
#define QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION (13)
#if INTPTR_MAX == INT64_MAX
#define QJS_ABI_OFF_JSArrayBuffer_immutable (9)
#define QJS_ABI_OFF_JSObject_flags (16)
#define QJS_ABI_OFF_JSObject_class_id (18)
#define QJS_ABI_OFF_JSObject_shape (24)
#define QJS_ABI_OFF_JSObject_prop (32)
#define QJS_ABI_OFF_JSObject_u_array_u1 (48)
#define QJS_ABI_OFF_JSObject_u_array_buffer (48)
#define QJS_ABI_OFF_JSObject_u_func_function_bytecode (48)
#define QJS_ABI_OFF_JSObject_u_typed_array (48)
#define QJS_ABI_OFF_JSObject_u_array_u (56)
#define QJS_ABI_OFF_JSObject_u_array_u_values (56)
#define QJS_ABI_OFF_JSObject_u_func_var_refs (56)
#define QJS_ABI_OFF_JSObject_u_func_home_object (64)
#define QJS_ABI_OFF_JSObject_u_array_count (64)
#define QJS_ABI_OFF_JSFunctionBytecode_byte_code_buf (24)
#define QJS_ABI_OFF_JSFunctionBytecode_byte_code_len (32)
#define QJS_ABI_OFF_JSFunctionBytecode_closure_var (48)
#define QJS_ABI_OFF_JSFunctionBytecode_closure_var_count (66)
#define QJS_ABI_OFF_JSShape_prop_hash_mask (24)
#define QJS_ABI_OFF_JSShape_prop_count (32)
#define QJS_ABI_OFF_JSShape_proto (48)
#define QJS_ABI_OFF_JSShape_hash_table (56)
#define QJS_ABI_OFF_JSTypedArray_buffer (24)
#define QJS_ABI_OFF_JSVarRef_is_const (18)
#define QJS_ABI_OFF_JSVarRef_pvalue (24)
#define QJS_ABI_SIZE_JSString (24)
#else
#define QJS_ABI_OFF_JSArrayBuffer_immutable (9)
#define QJS_ABI_OFF_JSObject_flags (8)
#define QJS_ABI_OFF_JSObject_class_id (10)
#define QJS_ABI_OFF_JSObject_shape (12)
#define QJS_ABI_OFF_JSObject_prop (16)
#define QJS_ABI_OFF_JSObject_u_array_u1 (24)
#define QJS_ABI_OFF_JSObject_u_array_buffer (24)
#define QJS_ABI_OFF_JSObject_u_func_function_bytecode (24)
#define QJS_ABI_OFF_JSObject_u_typed_array (24)
#define QJS_ABI_OFF_JSObject_u_array_u (28)
#define QJS_ABI_OFF_JSObject_u_array_u_values (28)
#define QJS_ABI_OFF_JSObject_u_func_var_refs (28)
#define QJS_ABI_OFF_JSObject_u_func_home_object (32)
#define QJS_ABI_OFF_JSObject_u_array_count (32)
#define QJS_ABI_OFF_JSFunctionBytecode_byte_code_buf (12)
#define QJS_ABI_OFF_JSFunctionBytecode_byte_code_len (16)
#define QJS_ABI_OFF_JSFunctionBytecode_closure_var (28)
#define QJS_ABI_OFF_JSFunctionBytecode_closure_var_count (42)
#define QJS_ABI_OFF_JSShape_prop_hash_mask (16)
#define QJS_ABI_OFF_JSShape_prop_count (24)
#define QJS_ABI_OFF_JSShape_proto (36)
#define QJS_ABI_OFF_JSShape_hash_table (40)
#define QJS_ABI_OFF_JSTypedArray_buffer (12)
#define QJS_ABI_OFF_JSVarRef_is_const (10)
#define QJS_ABI_OFF_JSVarRef_pvalue (12)
#define QJS_ABI_SIZE_JSString (16)
#endif

#define TLR_CLS_OBJECT 1u
#define TLR_CLS_ARRAY 2u
#define TLR_CLS_UINT8C_ARRAY 22u
#define TLR_CLS_INT8_ARRAY 23u
#define TLR_CLS_UINT8_ARRAY 24u
#define TLR_CLS_INT16_ARRAY 25u
#define TLR_CLS_UINT16_ARRAY 26u
#define TLR_CLS_INT32_ARRAY 27u
#define TLR_CLS_UINT32_ARRAY 28u
#define TLR_CLS_FLOAT32_ARRAY 32u
#define TLR_CLS_FLOAT64_ARRAY 33u
#define TLR_SEQ_FASTARRAY_RO 100u
#define TLR_SEQ_FASTARRAY_RW 101u
#define TLR_SEQ_SLOWARRAY_RW 102u
#define TLR_SEQ_FASTARRAY_DIRECT 103u
#define TLR_SEQ_FASTARRAY_JSVAL 104u
#define TLR_SEQ_STRING 105u
#define TLR_SEQ_LOCAL_ARR 106u
#define TLR_SEQ_NEW_ARR 107u
#define TLR_SEQ_SLOWARRAY_RO 108u
#define TLR_SEQ_SLOWARRAY_JSVAL 109u
#define TLR_DIRECT_CAP_UNPROBED 0xFFFFFFFEu
#define TLR_TAG_STRING_ROPE (-6)

static uint64_t __tbc_aot_hits = 0;
static uint64_t __tbc_deopt_hits = 0;
static uint64_t __tbc_body_deopts = 0;
static uint64_t __tbc_prof_unbinds = 0;
static int __tbc_any_registered = 0;
static uint32_t __tlr_str_hdr_sz = QJS_ABI_SIZE_JSString;

#if INTPTR_MAX == INT64_MAX
#define TLR_ARENA_DOUBLES (1 << 20)
#define TLR_ARENA_BYTES (4 << 20)
#define TLR_ROSEQ_ARENA_CAP 4096
#define TLR_STR_ARENA_CAP 131072
#define TLR_KEPT_ARENA_CAP 65536
#define TLR_UNDO_CAP (1 << 17)
#define TLR_REG_ARENA_QWORDS (1 << 17)
#else
#define TLR_ARENA_DOUBLES (1 << 17)
#define TLR_ARENA_BYTES (1 << 19)
#define TLR_ROSEQ_ARENA_CAP 1024
#define TLR_STR_ARENA_CAP 16384
#define TLR_KEPT_ARENA_CAP 16384
#define TLR_UNDO_CAP 16384
#define TLR_REG_ARENA_QWORDS 32768
#endif

typedef struct {
    JSValue *slot;
    JSValue old_val;
    void *seq_ident;
    uint32_t idx;
    uint8_t owns_rc;
} TlrUndoEntry;

enum {
    TLR_PIC_NONE = 0,
    TLR_PIC_OWN = 1,
    TLR_PIC_PROTO1_DATA = 2,
    TLR_PIC_PRIV_GETTER = 3,
    TLR_PIC_PROTO_GETTER = 4,
};

#define TLR_PIC_MAX_HOPS 6u

typedef struct {
    const void *shape;
    uint32_t slot;
    JSAtom target_atom;
    uint8_t kind;
    uint8_t getter_hops;
    uint16_t proto_slot;
    const void *proto_ptr;
    const void *proto_shape;
    const void *proto_shapes[TLR_PIC_MAX_HOPS];
    const void *getter_ptr;
    /* Secondary entry (2-way polymorphic IC for derived class hierarchies) */
    const void *shape2;
    uint32_t slot2;
    JSAtom target_atom2;
    uint8_t kind2;
    uint8_t getter_hops2;
    uint16_t proto_slot2;
    const void *proto_ptr2;
    const void *proto_shape2;
    const void *proto_shapes2[TLR_PIC_MAX_HOPS];
    const void *getter_ptr2;
    uint8_t repl_idx;
} TlrPropIC;

_Static_assert(offsetof(TlrPropIC, getter_ptr) < 128,
               "TlrPropIC primary fields must fit within x86_64 signed disp8");

typedef struct {
    uint32_t kind;
    void *raw_ptr;
    JSValue *js_vals;
    JSValue obj;
    void *obj_identity;
    uint32_t init_len, cur_len, cap, dirty_min, dirty_max;
    double *vals;
    uint8_t *state;
    uint8_t *ta_snap;
    uint32_t ta_snap_bytes;
    uint64_t saved_bits[4];
    uint32_t direct_cap;
    int32_t init_prop0_len;
    JSValue *jstage;
    uint32_t jstage_cap;
    bool heap_backed;
    bool ta_snap_heap;
} TlrSeqDesc;

typedef struct {
    JSValue obj;
    const uint8_t *raw;
    const char *lazy_utf8;
    uint32_t len;
    uint32_t lazy_blen;
    uint8_t is_wide;
} TlrStrDesc;

typedef struct {
    JSValue obj;
    JSAtom atom;
    TlrPropIC *ic;
    JSValue bval;
} TlrPropWrite;

typedef struct {
    JSValue obj;
    JSValue norm_key;
    JSValue old_val;
    uint8_t action;
} TlrColUndo;

typedef struct TbcRtRegistry TbcRtRegistry;
typedef struct TlrFrameState TlrFrameState;

struct TlrFrameState {
    size_t saved_f64_top, saved_u8_top, saved_undo_top, saved_str_top, saved_roseq_top,
        saved_kept_top;
    TbcRtRegistry *saved_rt;
    JSContext *saved_ctx;
    JSAtom saved_len_atom;
    uint64_t prop_write_bloom;
    int seq_count;
    bool has_rw_jsarray;
    bool undo_has_rc;
    bool ext_called;
    uint8_t disallow_js_call;
    uint32_t ext_call_count;
    uint32_t js_call_count;
    TlrSeqDesc seqs[32];
    int prop_write_count;
    TlrPropWrite prop_writes[64];
    int col_undo_count;
    int col_undo_cap;
    TlrColUndo *col_undos;
    int seqs_ext_cap;
    TlrSeqDesc *seqs_ext;
    size_t local_arr_roseq_end;
};

typedef struct {
    const void *shape;
    uint32_t recv_pcnt;
    JSAtom atom;
    uint8_t hops;
    uint16_t proto_slot;
    const void *proto_shapes[TLR_PIC_MAX_HOPS];
    const void *getter_ptr;
} TlrPolyGetterIC;

static TLR_ALWAYS_INLINE TlrSeqDesc *tlr_frame_seq_at(TlrFrameState *fs, int idx)
{
    return TLR_LIKELY(idx < 32) ? &fs->seqs[idx] : &fs->seqs_ext[idx - 32];
}

static TLR_NOINLINE TlrSeqDesc *tlr_frame_alloc_seq_slow(TlrFrameState *fs)
{
    int ext_idx = fs->seq_count - 32;
    if (ext_idx >= fs->seqs_ext_cap) {
        int ncap = fs->seqs_ext_cap ? fs->seqs_ext_cap * 2 : 64;
        if (TLR_UNLIKELY(ncap > 8192))
            return NULL;
        TlrSeqDesc *ns = (TlrSeqDesc *)realloc(fs->seqs_ext, (size_t)ncap * sizeof(TlrSeqDesc));
        if (!ns)
            return NULL;
        fs->seqs_ext = ns;
        fs->seqs_ext_cap = ncap;
    }
    fs->seq_count++;
    return &fs->seqs_ext[ext_idx];
}

static TLR_ALWAYS_INLINE TlrSeqDesc *tlr_frame_alloc_seq(TlrFrameState *fs)
{
    if (TLR_LIKELY(fs->seq_count < 32))
        return &fs->seqs[fs->seq_count++];
    return tlr_frame_alloc_seq_slow(fs);
}

typedef struct {
    double f64_arena[TLR_ARENA_DOUBLES];
    uint8_t u8_arena[TLR_ARENA_BYTES];
    JSValue kept_arena[TLR_KEPT_ARENA_CAP];
    TlrUndoEntry undo_arena[TLR_UNDO_CAP];
    TlrSeqDesc roseq_arena[TLR_ROSEQ_ARENA_CAP];
    TlrStrDesc str_arena[TLR_STR_ARENA_CAP];
    TlrFrameState fs_pool[32];
    uint64_t reg_arena[TLR_REG_ARENA_QWORDS];
    JSValue *kept_ext;
    size_t kept_ext_cap;
    size_t f64_top, u8_top, kept_top, undo_top, roseq_top, str_top, reg_top;
    uint32_t fs_depth;
    int jit_mode;
    int interp_only;
    TbcRtRegistry *cur_rt;
    JSAtom cur_len_atom;
    TlrPolyGetterIC poly_getter_ic[64];
} TlrThreadState;

static TLR_ALIGN64 TLR_THREAD TlrThreadState *__tlr_ts = NULL;

#define __tlr_f64_arena (__tlr_ts->f64_arena)
#define __tlr_u8_arena (__tlr_ts->u8_arena)
#define __tlr_kept_arena (__tlr_ts->kept_arena)
#define __tlr_undo_arena (__tlr_ts->undo_arena)
#define __tlr_roseq_arena (__tlr_ts->roseq_arena)
#define __tlr_str_arena (__tlr_ts->str_arena)
#define __tlr_fs_pool (__tlr_ts->fs_pool)
#define __tlr_f64_top (__tlr_ts->f64_top)
#define __tlr_u8_top (__tlr_ts->u8_top)
#define __tlr_kept_top (__tlr_ts->kept_top)
#define __tlr_undo_top (__tlr_ts->undo_top)
#define __tlr_roseq_top (__tlr_ts->roseq_top)
#define __tlr_str_top (__tlr_ts->str_top)
#define __tlr_fs_depth (__tlr_ts->fs_depth)
#define __tlr_jit_mode (__tlr_ts->jit_mode)

/* ---------- TBC v1 Loaded Metadata Structures ---------- */

typedef union TbcAnyVal {
    int32_t i32;
    double f64;
    TlrSeqDesc *seq;
    TlrStrDesc *str;
    JSValue val;
} TbcAnyVal;

typedef struct {
    uint8_t ty;
    uint16_t dst_reg;
} TbcParamDesc;

typedef struct {
    uint8_t ty;
    uint16_t atom_idx;
} TbcAggFieldDesc;

typedef struct {
    uint16_t obj_reg;
    uint16_t atom_idx;
    uint8_t val_ty;
    uint16_t pic_idx;
} TbcSroaDesc;

typedef struct TbcExecFrame TbcExecFrame;
#if defined(TBC_FORCE_MS_ABI_TEST) && (defined(__GNUC__) || defined(__clang__))
#define TBC_JIT_CALLCONV __attribute__((ms_abi))
#else
#define TBC_JIT_CALLCONV
#endif
typedef int(TBC_JIT_CALLCONV *TbcJitEntryFn)(TbcExecFrame *ef);

typedef struct TbcWorker {
    uint8_t flags; /* bit0: hasCallSelf */
    uint8_t ret_ty;
    uint8_t n_params;
    uint8_t n_mut_caps;
    uint8_t n_agg_fields;
    uint8_t agg_is_tuple;
    uint16_t n_i32;
    uint16_t n_f64;
    uint16_t n_seq;
    uint16_t n_str;
    uint16_t n_val;
    uint16_t n_pic;
    uint16_t n_sroa;
    uint32_t code_len;
    uint32_t frame_qwords;
    TbcParamDesc *params;
    uint8_t *mut_cap_tys;
    TbcAggFieldDesc *agg_fields;
    TbcSroaDesc *sroa_descs;
    TlrPropIC *pics;
    JSValue *shape_tmpls;
    JSValue ret_agg_tmpl;
    uint16_t n_shape_ic;
    uint8_t has_loop;
    uint8_t has_set_prop;
    uint8_t has_call_cmp;
    uint8_t has_sub_arr;
    struct {
        const void *rsh;
        const void *target_proto;
        const void *getter_ptr;
        const void *proto_shapes[TLR_PIC_MAX_HOPS];
        uint16_t pic_idx;
        uint16_t proto_slot;
        uint8_t hops;
    } pg_cache[16];
    uint8_t sroa_safe_leaf;
    uint32_t ok_calls;
    uint64_t *code;
    TbcJitEntryFn jit_fn;
    void *jit_mem;
    size_t jit_map_len;
    bool jit_attempted;
} TbcWorker;

typedef struct {
    uint8_t src_kind;
    uint8_t unbox_ty;
    uint8_t p_flags;
    uint8_t def_kind;
    uint16_t src_idx;
    uint16_t ext_flags;
    int32_t def_val;
} TbcShellParam;

typedef struct {
    uint32_t worker_idx;
    uint16_t body_weight;
    uint16_t entry_weight;
    uint8_t flags; /* bit0: hasCallComparator, bit1: usesThis */
    uint8_t n_shell_params;
    uint8_t n_captures;
    uint8_t n_mut_caps;
    char **cap_names;
    uint16_t *cap_map;
    uint16_t *mut_cap_slots;
    TbcShellParam *shell_params;
    /* Per-kernel profitability counters */
    uint32_t prof_calls;
    uint64_t prof_work;
    uint64_t prof_iters;
} TbcKernel;

typedef struct {
    int32_t worker_idx;
    uint8_t arity;
    uint8_t p0_ty;
    uint8_t p1_ty;
    uint8_t ret_ty;
} TbcCmpEntry;

typedef struct TbcJitSlab {
    struct TbcJitSlab *next;
    void *mem;
    size_t cap;
    size_t used;
} TbcJitSlab;

typedef struct TbcArenaChunk {
    struct TbcArenaChunk *next;
    size_t cap;
    size_t used;
    uint8_t data[];
} TbcArenaChunk;

typedef struct {
    const char *str;
    uint16_t len;
} TbcAtomSlice;

typedef struct {
    uint16_t atom_idx;
    uint16_t clen;
    uint8_t is_brand;
    uint8_t resolved;
    JSAtom class_atom;
    JSAtom field_atom;
} TbcPrivAtomSpec;

typedef struct TbcImage {
    uint16_t kid_base;
    uint16_t cid_base;
    uint8_t atoms_ready;
    uint32_t n_atoms;
    uint32_t n_strs;
    uint32_t n_f64;
    uint32_t n_workers;
    uint32_t n_kernels;
    uint32_t n_cmps;
    uint32_t n_priv_specs;
    uint32_t n_priv_unresolved;
    uint32_t jit_exec_depth;
    TbcArenaChunk *arena;
    TbcAtomSlice *atom_slices;
    JSAtom *atoms;
    TbcPrivAtomSpec *priv_specs;
    TlrStrDesc *cstrs;
    double *f64_pool;
    TbcCmpEntry *cmps;
    TbcWorker *workers;
    TbcKernel *kernels;
    TbcJitSlab *jit_slabs;
} TbcImage;

typedef struct {
    TbcImage *img;
    uint32_t local_kidx;
} TbcKernelRef;

struct TbcRtRegistry {
    JSRuntime *rt;
    JSContext *ctx;
    const void *arr_proto_ptr;
    const void *arr_proto_shape;
    const void *clean_ap_shape;
    const void *clean_op_shape;
    const void *arr_push_ptr;
    JSAtom arr_push_atom;
    const void *arr_join_ptr;
    JSAtom arr_join_atom;
    JSAtom proto_atom;
    TlrPropIC arr_push_ic;
    TlrPropIC arr_join_ic;
    const void *ta_proto_shape;
    JSValue global_obj;
    JSValue global_var_obj;
    JSAtom ctor_atom;
    JSAtom name_atom;
    JSAtom len_atom;
    TlrZeroFrameTable zf_table;
    TlrZeroFrameDesc *descs;
    TbcKernelRef *krefs;
    uint32_t kern_count;
    uint32_t kern_cap;
    TbcImage **images;
    uint32_t img_count;
    uint32_t img_cap;
    uint16_t next_cid_base;
    uint32_t prof_unbound_cnt;
    const void *prof_unbound_bc[128];
    uint16_t prof_unbound_kid[128];
};

struct TbcExecFrame {
    JSContext *ctx;
    TlrFrameState *fsp;
    uint32_t *iters_acc;
    TbcImage *img;
    TbcWorker *w;
    const double *f64_pool;
    int32_t *ri;
    double *rf;
    TlrSeqDesc **rs;
    TlrStrDesc **rst;
    JSValue *rv;
    TlrPropIC *pics;
    TbcAnyVal *sroa_vals;
    uint8_t *sroa_st;
    TbcAnyVal *out_ret;
    TbcAnyVal *out_agg;
    TbcAnyVal *out_caps;
    uint32_t rec_depth;
    TlrThreadState *ts;
};

/* ---------- Global Per-JSRuntime Registry Table ---------- */

static TbcRtRegistry **g_tbc_regs = NULL;
static uint32_t g_tbc_reg_cap = 0;
static uint32_t g_tbc_reg_live = 0;
#ifdef _WIN32
static volatile LONG g_tbc_lock = 0;
#else
static int g_tbc_lock = 0;
#endif

static inline void tbc_lock(void)
{
    while (TLR_LOCK_EXCH(&g_tbc_lock) != 0) {}
}

static inline void tbc_unlock(void)
{
    TLR_LOCK_REL(&g_tbc_lock);
}

static inline void tbc_record_prof_unbound_kid(TbcRtRegistry *reg, const void *bc, uint16_t kid1)
{
    if (!reg || !bc || kid1 == 0u)
        return;
    for (uint32_t i = 0; i < reg->prof_unbound_cnt && i < 128u; i++) {
        if (reg->prof_unbound_bc[i] == bc) {
            reg->prof_unbound_kid[i] = kid1;
            return;
        }
    }
    uint32_t sl =
        (reg->prof_unbound_cnt < 128u) ? reg->prof_unbound_cnt++ : (reg->prof_unbound_cnt++ & 127u);
    reg->prof_unbound_bc[sl] = bc;
    reg->prof_unbound_kid[sl] = kid1;
}

static inline uint16_t tbc_lookup_prof_unbound_kid(const TbcRtRegistry *reg, const void *bc)
{
    if (!reg || !bc)
        return 0u;
    uint32_t lim = reg->prof_unbound_cnt < 128u ? reg->prof_unbound_cnt : 128u;
    for (uint32_t i = 0; i < lim; i++) {
        if (reg->prof_unbound_bc[i] == bc)
            return reg->prof_unbound_kid[i];
    }
    return 0u;
}

static inline bool tbc_require_hits_cached(void)
{
    static int s_req = -1;
    int v = TLR_LOAD32(&s_req);
    if (TLR_UNLIKELY(v < 0)) {
        v = (getenv("TALARIA_REQUIRE_HITS") != NULL) ? 1 : 0;
        TLR_STORE32(&s_req, v);
    }
    return v != 0;
}

static TbcRtRegistry *tbc_find_reg(JSRuntime *rt)
{
    TbcRtRegistry *found = NULL;
    tbc_lock();
    for (uint32_t i = 0; i < g_tbc_reg_cap; i++) {
        if (g_tbc_regs[i] && g_tbc_regs[i]->rt == rt) {
            found = g_tbc_regs[i];
            break;
        }
    }
    tbc_unlock();
    return found;
}

/* ---------- Static ASCII & Empty String Descriptors ---------- */

static const uint8_t __tlr_ascii_ro_bytes[256] = {
    0u,   0u, 1u,   0u, 2u,   0u, 3u,   0u, 4u,   0u, 5u,   0u, 6u,   0u, 7u,   0u, 8u,   0u,
    9u,   0u, 10u,  0u, 11u,  0u, 12u,  0u, 13u,  0u, 14u,  0u, 15u,  0u, 16u,  0u, 17u,  0u,
    18u,  0u, 19u,  0u, 20u,  0u, 21u,  0u, 22u,  0u, 23u,  0u, 24u,  0u, 25u,  0u, 26u,  0u,
    27u,  0u, 28u,  0u, 29u,  0u, 30u,  0u, 31u,  0u, 32u,  0u, 33u,  0u, 34u,  0u, 35u,  0u,
    36u,  0u, 37u,  0u, 38u,  0u, 39u,  0u, 40u,  0u, 41u,  0u, 42u,  0u, 43u,  0u, 44u,  0u,
    45u,  0u, 46u,  0u, 47u,  0u, 48u,  0u, 49u,  0u, 50u,  0u, 51u,  0u, 52u,  0u, 53u,  0u,
    54u,  0u, 55u,  0u, 56u,  0u, 57u,  0u, 58u,  0u, 59u,  0u, 60u,  0u, 61u,  0u, 62u,  0u,
    63u,  0u, 64u,  0u, 65u,  0u, 66u,  0u, 67u,  0u, 68u,  0u, 69u,  0u, 70u,  0u, 71u,  0u,
    72u,  0u, 73u,  0u, 74u,  0u, 75u,  0u, 76u,  0u, 77u,  0u, 78u,  0u, 79u,  0u, 80u,  0u,
    81u,  0u, 82u,  0u, 83u,  0u, 84u,  0u, 85u,  0u, 86u,  0u, 87u,  0u, 88u,  0u, 89u,  0u,
    90u,  0u, 91u,  0u, 92u,  0u, 93u,  0u, 94u,  0u, 95u,  0u, 96u,  0u, 97u,  0u, 98u,  0u,
    99u,  0u, 100u, 0u, 101u, 0u, 102u, 0u, 103u, 0u, 104u, 0u, 105u, 0u, 106u, 0u, 107u, 0u,
    108u, 0u, 109u, 0u, 110u, 0u, 111u, 0u, 112u, 0u, 113u, 0u, 114u, 0u, 115u, 0u, 116u, 0u,
    117u, 0u, 118u, 0u, 119u, 0u, 120u, 0u, 121u, 0u, 122u, 0u, 123u, 0u, 124u, 0u, 125u, 0u,
    126u, 0u, 127u, 0u};
#if defined(JS_NAN_BOXING) && JS_NAN_BOXING
#define TLR_STATIC_JS_UNDEF JS_MKVAL(JS_TAG_UNDEFINED, 0)
#else
#define TLR_STATIC_JS_UNDEF {{.uint64 = 0}, JS_TAG_UNDEFINED}
#endif
static TlrStrDesc __tlr_empty_str = {TLR_STATIC_JS_UNDEF, (const uint8_t *)"", "", 0u, 0u, 0u};
static TlrStrDesc __tlr_true_str = {
    TLR_STATIC_JS_UNDEF, (const uint8_t *)"true", "true", 4u, 4u, 0u};
static TlrStrDesc __tlr_false_str = {
    TLR_STATIC_JS_UNDEF, (const uint8_t *)"false", "false", 5u, 5u, 0u};
static TlrStrDesc __tlr_null_str = {
    TLR_STATIC_JS_UNDEF, (const uint8_t *)"null", "null", 4u, 4u, 0u};
static TlrStrDesc __tlr_undef_word_str = {
    TLR_STATIC_JS_UNDEF, (const uint8_t *)"undefined", "undefined", 9u, 9u, 0u};
static TlrStrDesc __tlr_undef_sentinel_str = {
    TLR_STATIC_JS_UNDEF, (const uint8_t *)"", NULL, 0u, 0xFFFFFFFFu, 0xFFu};
static TlrStrDesc __tlr_ascii_chars[128];
static int __tlr_ascii_inited = 0;

static void tlr_init_ascii_once(void)
{
    if (TLR_LIKELY(TLR_LOAD32(&__tlr_ascii_inited) == 2))
        return;
    if (TLR_CAS32(&__tlr_ascii_inited, 0, 1)) {
        for (int i = 0; i < 128; i++) {
            __tlr_ascii_chars[i].obj = JS_UNDEFINED;
            __tlr_ascii_chars[i].raw = &__tlr_ascii_ro_bytes[i * 2];
            __tlr_ascii_chars[i].lazy_utf8 = (const char *)&__tlr_ascii_ro_bytes[i * 2];
            __tlr_ascii_chars[i].len = 1u;
            __tlr_ascii_chars[i].lazy_blen = 1u;
            __tlr_ascii_chars[i].is_wide = 0u;
        }
        TLR_STORE32(&__tlr_ascii_inited, 2);
    } else {
        while (TLR_LOAD32(&__tlr_ascii_inited) != 2) {}
    }
}

/* ---------- Thread-Local Arena & Runtime Prototype Cache ---------- */

#if INTPTR_MAX == INT64_MAX
static TlrThreadState __tlr_main_ts;
static int __tlr_main_claimed = 0;
#endif
#ifdef _WIN32
static DWORD __tlr_fls_idx = FLS_OUT_OF_INDEXES;
static INIT_ONCE __tlr_win_once = INIT_ONCE_STATIC_INIT;
static VOID NTAPI tlr_fls_free(PVOID p)
{
    free(p);
}
static BOOL CALLBACK tlr_win_once_cb(PINIT_ONCE o, PVOID p, PVOID *c)
{
    (void)o;
    (void)p;
    (void)c;
    __tlr_fls_idx = FlsAlloc(tlr_fls_free);
    return TRUE;
}
#elif defined(TLR_SINGLE_THREAD_TLS)
static void tlr_single_ts_free(void)
{
    if (__tlr_ts) {
        free(__tlr_ts->kept_ext);
        free(__tlr_ts);
        __tlr_ts = NULL;
    }
}
#else
static pthread_key_t __tlr_pkey;
static pthread_once_t __tlr_ponce = PTHREAD_ONCE_INIT;
static void tlr_pkey_init(void)
{
    pthread_key_create(&__tlr_pkey, free);
}
#endif

static TlrThreadState *tlr_get_ts(void)
{
    if (TLR_LIKELY(__tlr_ts != NULL))
        return __tlr_ts;
    tlr_init_ascii_once();
#if INTPTR_MAX == INT64_MAX
    if (TLR_CAS32(&__tlr_main_claimed, 0, 1)) {
        __tlr_ts = &__tlr_main_ts;
    } else
#endif
    {
        __tlr_ts = (TlrThreadState *)calloc(1, sizeof(TlrThreadState));
#ifdef _WIN32
        InitOnceExecuteOnce(&__tlr_win_once, tlr_win_once_cb, NULL, NULL);
        if (__tlr_ts && __tlr_fls_idx != FLS_OUT_OF_INDEXES)
            FlsSetValue(__tlr_fls_idx, __tlr_ts);
#elif defined(TLR_SINGLE_THREAD_TLS)
        if (__tlr_ts)
            atexit(tlr_single_ts_free);
#else
        pthread_once(&__tlr_ponce, tlr_pkey_init);
        if (__tlr_ts)
            pthread_setspecific(__tlr_pkey, __tlr_ts);
#endif
    }
    if (__tlr_ts) {
        const char *je = getenv("QJS_BASELINE_JIT");
        __tlr_ts->jit_mode = (!je || strcmp(je, "0") != 0) ? 1 : 0;
        const char *io = getenv("TALARIA_TBC_INTERP_ONLY");
        __tlr_ts->interp_only = (io && io[0] == '1') ? 1 : 0;
    }
    return __tlr_ts;
}

static bool tbc_ensure_ctx_reg(JSContext *ctx, TbcRtRegistry *reg)
{
    if ((sizeof(void *) != 8 && sizeof(void *) != 4) || !ctx)
        return false;
    uint32_t hsz = JS_TalariaGetStringHeaderSize();
    if (TLR_UNLIKELY(__tlr_str_hdr_sz != hsz))
        __tlr_str_hdr_sz = hsz;
    TlrThreadState *ts = tlr_get_ts();
    if (TLR_UNLIKELY(!ts))
        return false;
    if (!reg) {
        reg = tbc_find_reg(JS_GetRuntime(ctx));
        if (!reg)
            return false;
    }
    if (TLR_LIKELY(ts->cur_rt == reg && reg->ctx == ctx))
        return true;

    reg->ctx = ctx;
    reg->arr_proto_ptr = NULL;
    reg->arr_proto_shape = NULL;
    reg->clean_ap_shape = NULL;
    reg->clean_op_shape = NULL;
    reg->arr_push_ptr = NULL;
    reg->arr_push_ic.shape = NULL;
    reg->arr_push_ic.slot = 0u;
    reg->arr_join_ptr = NULL;
    reg->arr_join_ic.shape = NULL;
    reg->arr_join_ic.slot = 0u;
    (void)JS_TalariaDefaultArrayIterOk(ctx);
    if (reg->arr_push_atom == JS_ATOM_NULL)
        reg->arr_push_atom = JS_NewAtom(ctx, "push");
    if (reg->arr_join_atom == JS_ATOM_NULL)
        reg->arr_join_atom = JS_NewAtom(ctx, "join");
    if (reg->proto_atom == JS_ATOM_NULL)
        reg->proto_atom = JS_NewAtom(ctx, "prototype");
    if (reg->ctor_atom == JS_ATOM_NULL)
        reg->ctor_atom = JS_NewAtom(ctx, "constructor");
    if (reg->name_atom == JS_ATOM_NULL)
        reg->name_atom = JS_NewAtom(ctx, "name");
    reg->ta_proto_shape = NULL;

    JSValue g = JS_GetGlobalObject(ctx);
    reg->global_obj = JS_IsObject(g) ? JS_MKPTR(JS_TAG_OBJECT, JS_VALUE_GET_PTR(g)) : JS_NULL;
    JSValue gv = JS_TalariaGetGlobalVarObj(ctx);
    reg->global_var_obj =
        JS_IsObject(gv) ? JS_MKPTR(JS_TAG_OBJECT, JS_VALUE_GET_PTR(gv)) : reg->global_obj;
    JSValue ac = JS_GetPropertyStr(ctx, g, "Array");
    if (TLR_UNLIKELY(JS_IsException(ac))) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, g);
        reg->ctx = NULL;
        return false;
    }
    if (JS_IsObject(ac)) {
        JSValue ap = JS_GetPropertyStr(ctx, ac, "prototype");
        if (TLR_UNLIKELY(JS_IsException(ap))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            JS_FreeValue(ctx, ac);
            JS_FreeValue(ctx, g);
            reg->ctx = NULL;
            return false;
        }
        if (JS_IsObject(ap)) {
            reg->arr_proto_ptr = JS_VALUE_GET_PTR(ap);
            reg->arr_proto_shape = *(const void *const *)((const uint8_t *)reg->arr_proto_ptr +
                                                          QJS_ABI_OFF_JSObject_shape);
            JSValue pfn = JS_GetPropertyStr(ctx, ap, "push");
            if (!JS_IsException(pfn)) {
                if (JS_IsObject(pfn))
                    reg->arr_push_ptr = JS_VALUE_GET_PTR(pfn);
                JS_FreeValue(ctx, pfn);
            } else {
                JS_FreeValue(ctx, JS_GetException(ctx));
            }
            JSValue jfn = JS_GetPropertyStr(ctx, ap, "join");
            if (!JS_IsException(jfn)) {
                if (JS_IsObject(jfn))
                    reg->arr_join_ptr = JS_VALUE_GET_PTR(jfn);
                JS_FreeValue(ctx, jfn);
            } else {
                JS_FreeValue(ctx, JS_GetException(ctx));
            }
        }
        JS_FreeValue(ctx, ap);
    }
    JS_FreeValue(ctx, ac);

    JSValue uc = JS_GetPropertyStr(ctx, g, "Uint8Array");
    if (TLR_UNLIKELY(JS_IsException(uc))) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, g);
        reg->ctx = NULL;
        return false;
    }
    if (JS_IsObject(uc)) {
        JSValue up = JS_GetPropertyStr(ctx, uc, "prototype");
        if (TLR_UNLIKELY(JS_IsException(up))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            JS_FreeValue(ctx, uc);
            JS_FreeValue(ctx, g);
            reg->ctx = NULL;
            return false;
        }
        if (JS_IsObject(up)) {
            const uint8_t *upsh = *(const uint8_t *const *)((const uint8_t *)JS_VALUE_GET_PTR(up) +
                                                            QJS_ABI_OFF_JSObject_shape);
            const void *tabp = *(const void *const *)(upsh + QJS_ABI_OFF_JSShape_proto);
            if (tabp)
                reg->ta_proto_shape =
                    *(const void *const *)((const uint8_t *)tabp + QJS_ABI_OFF_JSObject_shape);
        }
        JS_FreeValue(ctx, up);
    }
    JS_FreeValue(ctx, uc);
    JS_FreeValue(ctx, g);

    if (reg->len_atom == JS_ATOM_NULL)
        reg->len_atom = JS_NewAtom(ctx, "length");
    const char *je = getenv("QJS_BASELINE_JIT");
    ts->jit_mode = (!je || strcmp(je, "0") != 0) ? 1 : 0;
    const char *io = getenv("TALARIA_TBC_INTERP_ONLY");
    ts->interp_only = (io && io[0] == '1') ? 1 : 0;
    memset(ts->poly_getter_ic, 0, sizeof(ts->poly_getter_ic));
    ts->cur_rt = reg;
    ts->cur_len_atom = reg->len_atom;
    return true;
}

static int tbc_ensure_ctx_cb(JSContext *ctx)
{
    return tbc_ensure_ctx_reg(ctx, NULL) ? 1 : 0;
}

/* ---------- Talaria Zero-Frame Primitives (Identical Semantics to C-AOT) ---------- */

static TLR_ALWAYS_INLINE int32_t tlr_clz32(uint32_t u)
{
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long idx = 0;
    _BitScanReverse(&idx, u);
    return (int32_t)(31u - idx);
#else
    return (int32_t)__builtin_clz(u);
#endif
}

static TLR_ALWAYS_INLINE bool tlr_is_plain_obj_tag(int tag)
{
    return tag == JS_TAG_OBJECT || tag == JS_TAG_NULL || tag == JS_TAG_UNDEFINED;
}

static TLR_ALWAYS_INLINE void tlr_frame_begin(TlrFrameState *fs)
{
    TlrThreadState *ts = __tlr_ts;
    fs->saved_f64_top = ts->f64_top;
    fs->saved_u8_top = ts->u8_top;
    fs->saved_undo_top = ts->undo_top;
    fs->saved_str_top = ts->str_top;
    fs->saved_roseq_top = ts->roseq_top;
    fs->saved_kept_top = ts->kept_top;
    fs->prop_write_bloom = 0ULL;
    fs->seq_count = 0;
    fs->has_rw_jsarray = false;
    fs->undo_has_rc = false;
    fs->ext_called = false;
    fs->disallow_js_call = 0u;
    fs->ext_call_count = 0u;
    fs->js_call_count = 0u;
    fs->prop_write_count = 0;
    fs->col_undo_count = 0;
    fs->col_undo_cap = 0;
    fs->col_undos = NULL;
    fs->seqs_ext_cap = 0;
    fs->seqs_ext = NULL;
    fs->local_arr_roseq_end = ts->roseq_top;
    fs->saved_rt = ts->cur_rt;
    fs->saved_ctx = fs->saved_rt ? fs->saved_rt->ctx : NULL;
    fs->saved_len_atom = ts->cur_len_atom;
}

static inline bool tlr_frame_keep_val(TlrFrameState *fs, JSValue v)
{
    (void)fs;
    if (TLR_LIKELY(__tlr_kept_top < TLR_KEPT_ARENA_CAP)) {
        __tlr_kept_arena[__tlr_kept_top++] = v;
        return true;
    }
    size_t eix = __tlr_kept_top - TLR_KEPT_ARENA_CAP;
    if (TLR_UNLIKELY(eix >= __tlr_ts->kept_ext_cap)) {
        size_t ncap = __tlr_ts->kept_ext_cap ? __tlr_ts->kept_ext_cap * 2u : 8192u;
        if (TLR_UNLIKELY(ncap > (4u << 20)))
            return false;
        JSValue *ne = (JSValue *)realloc(__tlr_ts->kept_ext, ncap * sizeof(JSValue));
        if (!ne)
            return false;
        __tlr_ts->kept_ext = ne;
        __tlr_ts->kept_ext_cap = ncap;
    }
    __tlr_ts->kept_ext[eix] = v;
    __tlr_kept_top++;
    return true;
}

static inline void tlr_pop_kept_vals(JSContext *ctx, size_t saved_top)
{
    while (__tlr_kept_top > saved_top) {
        --__tlr_kept_top;
        JSValue kv = (__tlr_kept_top < TLR_KEPT_ARENA_CAP)
                         ? __tlr_kept_arena[__tlr_kept_top]
                         : __tlr_ts->kept_ext[__tlr_kept_top - TLR_KEPT_ARENA_CAP];
        JS_FreeValue(ctx, kv);
    }
    if (__tlr_kept_top == 0u && TLR_UNLIKELY(__tlr_ts->kept_ext != NULL)) {
        free(__tlr_ts->kept_ext);
        __tlr_ts->kept_ext = NULL;
        __tlr_ts->kept_ext_cap = 0u;
    }
}

static JSValue tlr_materialize_slice_str(JSContext *ctx, const TlrStrDesc *d)
{
    if (!d->is_wide) {
        bool ascii = true;
        for (uint32_t i = 0; i < d->len; i++) {
            if (d->raw[i] >= 0x80u) {
                ascii = false;
                break;
            }
        }
        if (TLR_LIKELY(ascii))
            return JS_NewStringLen(ctx, (const char *)d->raw, d->len);
        char *buf = (char *)malloc((size_t)d->len * 2u + 1u);
        if (!buf)
            return JS_EXCEPTION;
        size_t o = 0;
        for (uint32_t i = 0; i < d->len; i++) {
            uint8_t c = d->raw[i];
            if (c < 0x80u) {
                buf[o++] = (char)c;
            } else {
                buf[o++] = (char)(0xC0u | (c >> 6));
                buf[o++] = (char)(0x80u | (c & 0x3Fu));
            }
        }
        JSValue sv = JS_NewStringLen(ctx, buf, o);
        free(buf);
        return sv;
    }
    const uint16_t *w = (const uint16_t *)d->raw;
    char *buf = (char *)malloc((size_t)d->len * 3u + 1u);
    if (!buf)
        return JS_EXCEPTION;
    size_t o = 0;
    for (uint32_t i = 0; i < d->len; i++) {
        uint32_t c = w[i];
        if (c < 0x80u) {
            buf[o++] = (char)c;
        } else if (c < 0x800u) {
            buf[o++] = (char)(0xC0u | (c >> 6));
            buf[o++] = (char)(0x80u | (c & 0x3Fu));
        } else if (c >= 0xD800u && c <= 0xDBFFu && i + 1u < d->len && w[i + 1u] >= 0xDC00u &&
                   w[i + 1u] <= 0xDFFFu) {
            uint32_t cp = 0x10000u + (((c - 0xD800u) << 10) | (w[++i] - 0xDC00u));
            buf[o++] = (char)(0xF0u | (cp >> 18));
            buf[o++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            buf[o++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            buf[o++] = (char)(0x80u | (cp & 0x3Fu));
        } else {
            buf[o++] = (char)(0xE0u | (c >> 12));
            buf[o++] = (char)(0x80u | ((c >> 6) & 0x3Fu));
            buf[o++] = (char)(0x80u | (c & 0x3Fu));
        }
    }
    JSValue sv = JS_NewStringLen(ctx, buf, o);
    free(buf);
    return sv;
}

static TLR_ALWAYS_INLINE JSValue tlr_dup_str_desc(JSContext *ctx, TlrFrameState *fs, TlrStrDesc *d)
{
    if (!d)
        return JS_NULL;
    if (TLR_UNLIKELY(d == &__tlr_undef_sentinel_str))
        return JS_UNDEFINED;
    if (TLR_LIKELY(!JS_IsUndefined(d->obj)))
        return JS_DupValue(ctx, d->obj);
    if (d->lazy_utf8)
        return JS_NewStringLen(ctx, d->lazy_utf8, d->lazy_blen);
    JSValue sv = tlr_materialize_slice_str(ctx, d);
    if (d->lazy_blen != 0xFFFFFFFFu &&
        TLR_LIKELY(!JS_IsException(sv) && tlr_frame_keep_val(fs, sv))) {
        d->obj = sv;
        return JS_DupValue(ctx, sv);
    }
    return sv;
}

static inline void tlr_probe_direct_cap_lazy(TlrSeqDesc *s)
{
    const uint8_t *p = (const uint8_t *)s->obj_identity;
    const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);
    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
    const uint8_t *sp0 = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
    JSValue *props = *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop);
    if ((p[QJS_ABI_OFF_JSObject_flags] & 0x02u) && pcnt > 0 &&
        ((*(const uint32_t *)sp0 >> 26) & 0x32u) == 0x02u &&
        JS_VALUE_GET_TAG(props[0]) == JS_TAG_INT) {
        s->direct_cap = *(const uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_u1);
        s->init_prop0_len = JS_VALUE_GET_INT(props[0]);
    } else {
        s->direct_cap = 0xFFFFFFFFu;
        s->init_prop0_len = (int32_t)s->init_len;
    }
}

static TLR_ALWAYS_INLINE void tlr_frame_unwind_arenas(JSContext *ctx, TlrFrameState *fs,
                                                      bool pop_undo)
{
    TlrThreadState *ts = __tlr_ts;
    if (pop_undo) {
        if (TLR_UNLIKELY(fs->undo_has_rc)) {
            while (ts->undo_top > fs->saved_undo_top) {
                ts->undo_top--;
                if (ts->undo_arena[ts->undo_top].owns_rc)
                    JS_FreeValue(ctx, ts->undo_arena[ts->undo_top].old_val);
            }
        } else {
            ts->undo_top = fs->saved_undo_top;
        }
    }
    if (TLR_UNLIKELY(ts->kept_top > fs->saved_kept_top))
        tlr_pop_kept_vals(ctx, fs->saved_kept_top);
    ts->f64_top = fs->saved_f64_top;
    ts->u8_top = fs->saved_u8_top;
    ts->str_top = fs->saved_str_top;
    ts->roseq_top = fs->saved_roseq_top;
    if (TLR_UNLIKELY(fs->saved_rt && ts->cur_rt != fs->saved_rt)) {
        ts->cur_rt = fs->saved_rt;
        fs->saved_rt->ctx = fs->saved_ctx;
        ts->cur_len_atom = fs->saved_len_atom;
    } else if (fs->saved_rt) {
        fs->saved_rt->ctx = fs->saved_ctx;
        ts->cur_len_atom = fs->saved_len_atom;
    }
    ts->fs_depth--;
}

static inline void tlr_frame_abort(JSContext *ctx, TlrFrameState *fs)
{
    while (__tlr_undo_top > fs->saved_undo_top) {
        __tlr_undo_top--;
        TlrUndoEntry *ue = &__tlr_undo_arena[__tlr_undo_top];
        if (ue->owns_rc)
            JS_FreeValue(ctx, *ue->slot);
        *ue->slot = ue->old_val;
    }
    for (int i = 0; i < fs->seq_count; i++) {
        TlrSeqDesc *s = tlr_frame_seq_at(fs, i);
        if (s->ta_snap && s->raw_ptr && s->ta_snap_bytes > 0u) {
            memcpy(s->raw_ptr, s->ta_snap, s->ta_snap_bytes);
            if (s->ta_snap_heap)
                free(s->ta_snap);
        }
        if (s->kind == TLR_SEQ_FASTARRAY_DIRECT && s->cur_len != s->init_len) {
            uint8_t *p = (uint8_t *)s->obj_identity;
            *(uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count) = s->init_len;
            (*(JSValue **)(p + QJS_ABI_OFF_JSObject_prop))[0] = JS_NewInt32(ctx, s->init_prop0_len);
        }
        if (s->jstage) {
            uint32_t nst = (s->kind == TLR_SEQ_NEW_ARR || s->kind == TLR_SEQ_SLOWARRAY_JSVAL)
                               ? s->jstage_cap
                               : ((s->cur_len > s->init_len) ? (s->cur_len - s->init_len) : 0u);
            for (uint32_t k = 0; k < nst; k++) {
                if (JS_VALUE_GET_TAG(s->jstage[k]) != JS_TAG_UNINITIALIZED)
                    JS_FreeValue(ctx, s->jstage[k]);
            }
            free(s->jstage);
            s->jstage = NULL;
            s->jstage_cap = 0u;
        }
        if (s->heap_backed) {
            free(s->vals);
            free(s->state);
        }
    }
    for (int i = fs->col_undo_count - 1; i >= 0; i--) {
        TlrColUndo *cu = &fs->col_undos[i];
        JS_TalariaCollectionUndo(ctx, cu->obj, cu->norm_key, cu->old_val, (int)cu->action);
        JS_FreeValue(ctx, cu->obj);
    }
    if (fs->col_undos) {
        free(fs->col_undos);
        fs->col_undos = NULL;
        fs->col_undo_count = 0;
        fs->col_undo_cap = 0;
    }
    if (TLR_UNLIKELY(fs->seqs_ext != NULL)) {
        free(fs->seqs_ext);
        fs->seqs_ext = NULL;
        fs->seqs_ext_cap = 0;
    }
    for (int i = 0; i < fs->prop_write_count; i++) {
        JS_FreeValue(ctx, fs->prop_writes[i].bval);
        JS_FreeValue(ctx, fs->prop_writes[i].obj);
    }
    tlr_frame_unwind_arenas(ctx, fs, false);
}

static inline bool tlr_record_col_undo(JSContext *ctx, TlrFrameState *fs, JSValue obj,
                                       JSValue norm_key, JSValue old_val, int action)
{
    if (action == 0)
        return true;
    if (TLR_UNLIKELY(fs->col_undo_count >= fs->col_undo_cap)) {
        int ncap = fs->col_undo_cap ? fs->col_undo_cap * 2 : 16;
        if (TLR_UNLIKELY(ncap > (1 << 20))) {
            JS_TalariaCollectionUndo(ctx, obj, norm_key, old_val, action);
            return false;
        }
        TlrColUndo *nu = (TlrColUndo *)realloc(fs->col_undos, (size_t)ncap * sizeof(TlrColUndo));
        if (!nu) {
            JS_TalariaCollectionUndo(ctx, obj, norm_key, old_val, action);
            return false;
        }
        fs->col_undos = nu;
        fs->col_undo_cap = ncap;
    }
    fs->col_undos[fs->col_undo_count++] =
        (TlrColUndo){JS_DupValue(ctx, obj), norm_key, old_val, (uint8_t)action};
    return true;
}

static inline void tlr_commit_col_undos(JSContext *ctx, TlrFrameState *fs)
{
    for (int i = 0; i < fs->col_undo_count; i++) {
        TlrColUndo *cu = &fs->col_undos[i];
        JS_FreeValue(ctx, cu->norm_key);
        if (cu->action == 2u)
            JS_FreeValue(ctx, cu->old_val);
        JS_FreeValue(ctx, cu->obj);
    }
    if (fs->col_undos) {
        free(fs->col_undos);
        fs->col_undos = NULL;
        fs->col_undo_count = 0;
        fs->col_undo_cap = 0;
    }
}

static TLR_ALWAYS_INLINE JSValue tlr_box_num(JSContext *ctx, double d)
{
    if (d >= -2147483648.0 && d <= 2147483647.0) {
        int32_t i = (int32_t)d;
        if ((double)i == d && !(i == 0 && signbit(d)))
            return JS_NewInt32(ctx, i);
    }
    return JS_NewFloat64(ctx, d);
}

static inline bool tlr_ic_verify_own_writable(JSValue obj, JSAtom atom, TlrPropIC *ic)
{
    const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(obj);
    if (TLR_UNLIKELY(p[QJS_ABI_OFF_JSObject_flags] & 0x08u))
        return false;
    const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);
    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
    const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
    if (TLR_LIKELY(sh == ic->shape && ic->slot < pcnt)) {
        const uint8_t *sp = sp_base + ((size_t)ic->slot << 3);
        if (TLR_LIKELY(*(const JSAtom *)(sp + 4) == atom &&
                       ((*(const uint32_t *)sp >> 26) & 0x32u) == 0x02u))
            return true;
    }
    for (uint32_t k = 0; k < pcnt; k++) {
        const uint8_t *sp = sp_base + ((size_t)k << 3);
        if (*(const JSAtom *)(sp + 4) == atom) {
            if (((*(const uint32_t *)sp >> 26) & 0x32u) == 0x02u) {
                ic->shape = sh;
                ic->slot = k;
                ic->target_atom = atom;
                ic->kind = TLR_PIC_OWN;
                return true;
            }
            return false;
        }
    }
    return false;
}

static inline bool tlr_ic_try_set_prop(JSContext *ctx, JSValue obj, JSAtom atom, TlrPropIC *ic,
                                       JSValue boxed_val)
{
    if (!tlr_ic_verify_own_writable(obj, atom, ic))
        return false;
    const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(obj);
    JSValue *props = *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop);
    JSValue oldv = props[ic->slot];
    props[ic->slot] = boxed_val;
    if (TLR_UNLIKELY(JS_VALUE_HAS_REF_COUNT(oldv)))
        JS_FreeValue(ctx, oldv);
    return true;
}

static inline bool tlr_frame_commit(JSContext *ctx, TlrFrameState *fs)
{
    TlrThreadState *ts = __tlr_ts;
    if (TLR_LIKELY(fs->seq_count == 0 && fs->prop_write_count == 0 && fs->col_undo_count == 0)) {
        tlr_frame_unwind_arenas(ctx, fs, true);
        return true;
    }
    if (fs->col_undo_count > 0)
        tlr_commit_col_undos(ctx, fs);
    bool ok = true;
    for (int i = 0; i < fs->seq_count; i++) {
        TlrSeqDesc *s = tlr_frame_seq_at(fs, i);
        if (s->ta_snap && s->ta_snap_heap) {
            free(s->ta_snap);
            s->ta_snap = NULL;
        }
        if (ok && (s->dirty_min <= s->dirty_max ||
                   (s->kind == TLR_SEQ_FASTARRAY_RW &&
                    (s->cur_len < s->init_len ||
                     (s->init_len == 0u && (int32_t)s->cur_len < s->init_prop0_len))))) {
            if (s->kind == TLR_SEQ_FASTARRAY_RW) {
                if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED)
                    tlr_probe_direct_cap_lazy(s);
                uint8_t *pm = (uint8_t *)s->obj_identity;
                bool still_fast =
                    ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u) &&
                    (*(const uint16_t *)(pm + QJS_ABI_OFF_JSObject_class_id) == TLR_CLS_ARRAY);
                JSValue *vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);
                uint32_t cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);
                uint32_t cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);
                JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
                bool can_app = still_fast && (s->direct_cap != 0xFFFFFFFFu);
                for (uint32_t k = s->dirty_min;
                     s->dirty_min <= s->dirty_max && k <= s->dirty_max && k < s->cur_len; k++) {
                    if (s->state[k] == 2) {
                        JSValue bv = tlr_box_num(ctx, s->vals[k]);
                        if (TLR_LIKELY(still_fast && k < cur_cnt)) {
                            JSValue oldv = vals_ptr[k];
                            vals_ptr[k] = bv;
                            if (TLR_UNLIKELY(JS_VALUE_HAS_REF_COUNT(oldv)))
                                JS_FreeValue(ctx, oldv);
                        } else if (TLR_LIKELY(can_app && k == cur_cnt && k < cur_cap &&
                                              k < 0x7FFFFFFFu &&
                                              JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT)) {
                            vals_ptr[k] = bv;
                            cur_cnt = k + 1u;
                            *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = cur_cnt;
                            if ((int32_t)cur_cnt > JS_VALUE_GET_INT(props0[0]))
                                props0[0] = JS_NewInt32(ctx, (int32_t)cur_cnt);
                        } else {
                            if (TLR_UNLIKELY(JS_SetPropertyUint32(ctx, s->obj, k, bv) < 0)) {
                                ok = false;
                                break;
                            }
                            still_fast = ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u);
                            can_app = still_fast && (s->direct_cap != 0xFFFFFFFFu);
                            vals_ptr =
                                *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);
                            cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);
                            cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);
                            props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
                        }
                    }
                }
                if (ok && still_fast && JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT) {
                    if (s->cur_len < cur_cnt) {
                        for (uint32_t k = s->cur_len; k < cur_cnt; k++)
                            JS_FreeValue(ctx, vals_ptr[k]);
                        *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = s->cur_len;
                        props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len);
                    } else if (s->init_len == 0u &&
                               (int32_t)s->cur_len != JS_VALUE_GET_INT(props0[0])) {
                        props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len);
                    }
                } else if (ok && s->cur_len < s->init_len) {
                    if (JS_SetProperty(ctx, s->obj, ts->cur_len_atom,
                                       JS_NewInt32(ctx, (int32_t)s->cur_len)) < 0)
                        ok = false;
                }
            } else if (s->kind == TLR_SEQ_SLOWARRAY_RW) {
                for (uint32_t k = s->dirty_min; k <= s->dirty_max; k++) {
                    if (s->state[k] == 2 &&
                        TLR_UNLIKELY(JS_SetPropertyUint32(ctx, s->obj, k,
                                                          tlr_box_num(ctx, s->vals[k])) < 0)) {
                        ok = false;
                        break;
                    }
                }
            }
        }
        if (s->jstage && s->kind == TLR_SEQ_NEW_ARR) {
            uint32_t lim = s->cur_len < s->jstage_cap ? s->cur_len : s->jstage_cap;
            uint8_t *pm = (uint8_t *)s->obj_identity;
            bool still_fast =
                ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u) &&
                (*(const uint16_t *)(pm + QJS_ABI_OFF_JSObject_class_id) == TLR_CLS_ARRAY);
            JSValue *vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);
            uint32_t cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);
            uint32_t cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);
            JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
            for (uint32_t k = 0; k < s->jstage_cap; k++) {
                JSValue jv = s->jstage[k];
                s->jstage[k] = JS_UNINITIALIZED;
                if (JS_VALUE_GET_TAG(jv) == JS_TAG_UNINITIALIZED)
                    continue;
                if (!ok || k >= lim) {
                    JS_FreeValue(ctx, jv);
                    continue;
                }
                if (TLR_LIKELY(still_fast && k == cur_cnt && k < cur_cap && k < 0x7FFFFFFFu &&
                               JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT)) {
                    vals_ptr[k] = jv;
                    cur_cnt = k + 1u;
                    *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = cur_cnt;
                    props0[0] = JS_NewInt32(ctx, (int32_t)cur_cnt);
                } else if (TLR_UNLIKELY(JS_DefinePropertyValueUint32(ctx, s->obj, k, jv,
                                                                     JS_PROP_C_W_E) < 0)) {
                    ok = false;
                } else {
                    still_fast = ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u);
                    vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);
                    cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);
                    cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);
                    props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
                }
            }
            if (ok) {
                if ((pm[QJS_ABI_OFF_JSObject_flags] & 0x10u) != 0u) {
                    if (JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT &&
                        (int32_t)s->cur_len != JS_VALUE_GET_INT(props0[0]))
                        props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len);
                } else if (JS_SetProperty(ctx, s->obj, ts->cur_len_atom,
                                          JS_NewInt32(ctx, (int32_t)s->cur_len)) < 0) {
                    ok = false;
                }
            }
            free(s->jstage);
            s->jstage = NULL;
            s->jstage_cap = 0u;
        } else if (s->jstage && s->kind == TLR_SEQ_SLOWARRAY_JSVAL) {
            for (uint32_t k = 0; k < s->jstage_cap; k++) {
                JSValue jv = s->jstage[k];
                uint8_t st = s->state ? s->state[k] : 0u;
                s->jstage[k] = JS_UNINITIALIZED;
                if (JS_VALUE_GET_TAG(jv) == JS_TAG_UNINITIALIZED)
                    continue;
                if (!ok || st != 1u) {
                    JS_FreeValue(ctx, jv);
                    continue;
                }
                if (TLR_UNLIKELY(JS_SetPropertyUint32(ctx, s->obj, k, jv) < 0))
                    ok = false;
            }
            if (ok && s->cur_len > s->init_len) {
                if (JS_SetProperty(ctx, s->obj, ts->cur_len_atom,
                                   JS_NewInt32(ctx, (int32_t)s->cur_len)) < 0)
                    ok = false;
            }
            free(s->jstage);
            s->jstage = NULL;
            s->jstage_cap = 0u;
        } else if (s->jstage) {
            uint32_t nst = (s->cur_len > s->init_len) ? (s->cur_len - s->init_len) : 0u;
            if (ok && nst > 0u) {
                if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED)
                    tlr_probe_direct_cap_lazy(s);
                uint8_t *pm = (uint8_t *)s->obj_identity;
                bool still_fast =
                    ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u) &&
                    (*(const uint16_t *)(pm + QJS_ABI_OFF_JSObject_class_id) == TLR_CLS_ARRAY);
                JSValue *vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);
                uint32_t cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);
                uint32_t cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);
                JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
                bool can_app = still_fast && (s->direct_cap != 0xFFFFFFFFu);
                for (uint32_t k = 0; k < nst; k++) {
                    uint32_t u = s->init_len + k;
                    JSValue jv = s->jstage[k];
                    s->jstage[k] = JS_UNDEFINED;
                    if (!ok) {
                        JS_FreeValue(ctx, jv);
                        continue;
                    }
                    if (TLR_LIKELY(can_app && u == cur_cnt && u < cur_cap && u < 0x7FFFFFFFu &&
                                   JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT)) {
                        vals_ptr[u] = jv;
                        cur_cnt = u + 1u;
                        *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = cur_cnt;
                        if ((int32_t)cur_cnt > JS_VALUE_GET_INT(props0[0]))
                            props0[0] = JS_NewInt32(ctx, (int32_t)cur_cnt);
                    } else {
                        if (TLR_UNLIKELY(JS_DefinePropertyValueUint32(ctx, s->obj, u, jv,
                                                                      JS_PROP_C_W_E) < 0)) {
                            ok = false;
                        } else {
                            still_fast = ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u);
                            can_app = still_fast && (s->direct_cap != 0xFFFFFFFFu);
                            vals_ptr =
                                *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);
                            cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);
                            cur_cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);
                            props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
                        }
                    }
                }
            } else {
                for (uint32_t k = 0; k < nst; k++)
                    JS_FreeValue(ctx, s->jstage[k]);
            }
            free(s->jstage);
            s->jstage = NULL;
            s->jstage_cap = 0u;
        }
        if (ok && s->kind == TLR_SEQ_FASTARRAY_JSVAL && s->cur_len < s->init_len) {
            uint8_t *pm = (uint8_t *)s->obj_identity;
            JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
            if (TLR_LIKELY(
                    ((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u) &&
                    (*(const uint16_t *)(pm + QJS_ABI_OFF_JSObject_class_id) == TLR_CLS_ARRAY) &&
                    JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT)) {
                JSValue *vals_ptr = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);
                uint32_t cur_cnt = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);
                for (uint32_t k = s->cur_len; k < cur_cnt; k++)
                    JS_FreeValue(ctx, vals_ptr[k]);
                if (s->cur_len < cur_cnt) {
                    *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = s->cur_len;
                    props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len);
                }
            } else if (JS_SetProperty(ctx, s->obj, ts->cur_len_atom,
                                      JS_NewInt32(ctx, (int32_t)s->cur_len)) < 0) {
                ok = false;
            }
        }
        if (s->heap_backed) {
            free(s->vals);
            free(s->state);
            s->heap_backed = false;
        }
    }
    if (TLR_UNLIKELY(fs->seqs_ext != NULL)) {
        free(fs->seqs_ext);
        fs->seqs_ext = NULL;
        fs->seqs_ext_cap = 0;
    }
    for (int i = 0; i < fs->prop_write_count; i++) {
        TlrPropWrite *pw = &fs->prop_writes[i];
        if (!ok) {
            JS_FreeValue(ctx, pw->bval);
            JS_FreeValue(ctx, pw->obj);
            continue;
        }
        if (TLR_LIKELY(tlr_ic_try_set_prop(ctx, pw->obj, pw->atom, pw->ic, pw->bval))) {
            JS_FreeValue(ctx, pw->obj);
            continue;
        }
        if (TLR_UNLIKELY(JS_SetProperty(ctx, pw->obj, pw->atom, pw->bval) < 0))
            ok = false;
        JS_FreeValue(ctx, pw->obj);
    }
    tlr_frame_unwind_arenas(ctx, fs, true);
    return ok;
}

static TLR_ALWAYS_INLINE bool tlr_read_capture(const void *func_obj_ptr, uint16_t vref_idx,
                                               int require_mutable, JSValue *out)
{
    const uint8_t *const *vrefs =
        *(const uint8_t *const *const *)((const uint8_t *)func_obj_ptr +
                                         QJS_ABI_OFF_JSObject_u_func_var_refs);
    if (TLR_UNLIKELY(!vrefs))
        return false;
    const uint8_t *vr = vrefs[vref_idx];
    if (TLR_UNLIKELY(!vr || (require_mutable && vr[QJS_ABI_OFF_JSVarRef_is_const])))
        return false;
    JSValue v = **(const JSValue *const *)(vr + QJS_ABI_OFF_JSVarRef_pvalue);
    if (TLR_UNLIKELY(JS_VALUE_GET_TAG(v) == JS_TAG_UNINITIALIZED))
        return false;
    *out = v;
    return true;
}

static TLR_ALWAYS_INLINE void tlr_write_capture(JSContext *ctx, const void *func_obj_ptr,
                                                uint16_t vref_idx, JSValue owned_newv)
{
    uint8_t *const *vrefs = *(uint8_t *const *const *)((const uint8_t *)func_obj_ptr +
                                                       QJS_ABI_OFF_JSObject_u_func_var_refs);
    JSValue *pval = *(JSValue **)(vrefs[vref_idx] + QJS_ABI_OFF_JSVarRef_pvalue);
    JSValue oldv = *pval;
    *pval = owned_newv;
    if (TLR_UNLIKELY(JS_VALUE_HAS_REF_COUNT(oldv)))
        JS_FreeValue(ctx, oldv);
}

static inline bool tlr_transactional_write_capture(JSContext *ctx, TlrFrameState *fs,
                                                   const void *func_obj_ptr, uint16_t vref_idx,
                                                   JSValue owned_newv)
{
    uint8_t *const *vrefs = *(uint8_t *const *const *)((const uint8_t *)func_obj_ptr +
                                                       QJS_ABI_OFF_JSObject_u_func_var_refs);
    if (TLR_UNLIKELY(!vrefs || !vrefs[vref_idx] ||
                     vrefs[vref_idx][QJS_ABI_OFF_JSVarRef_is_const])) {
        JS_FreeValue(ctx, owned_newv);
        return false;
    }
    JSValue *pval = *(JSValue **)(vrefs[vref_idx] + QJS_ABI_OFF_JSVarRef_pvalue);
    JSValue oldv = *pval;
    TlrThreadState *ts = __tlr_ts;
    size_t scan_lim =
        (ts->undo_top > fs->saved_undo_top + 8u) ? (ts->undo_top - 8u) : fs->saved_undo_top;
    for (size_t k = ts->undo_top; k > scan_lim; k--) {
        TlrUndoEntry *ue = &ts->undo_arena[k - 1u];
        if (ue->slot == pval) {
            if (JS_VALUE_HAS_REF_COUNT(oldv))
                JS_FreeValue(ctx, oldv);
            *pval = owned_newv;
            if (JS_VALUE_HAS_REF_COUNT(owned_newv)) {
                ue->owns_rc = 1u;
                fs->undo_has_rc = true;
            }
            return true;
        }
    }
    if (TLR_UNLIKELY(ts->undo_top >= TLR_UNDO_CAP)) {
        JS_FreeValue(ctx, owned_newv);
        return false;
    }
    uint8_t orc = (JS_VALUE_HAS_REF_COUNT(oldv) || JS_VALUE_HAS_REF_COUNT(owned_newv)) ? 1u : 0u;
    if (orc)
        fs->undo_has_rc = true;
    ts->undo_arena[ts->undo_top++] =
        (TlrUndoEntry){pval, oldv, (void *)(uintptr_t)1u, 0xFFFFFFFFu, orc};
    *pval = owned_newv;
    return true;
}

static TLR_ALWAYS_INLINE bool tlr_prof_should_unbind(bool has_loop_or_rec, bool is_pub_obj_kern,
                                                     bool has_rw_arr, bool has_prop_commit,
                                                     bool has_commit_cost, uint32_t *pcalls,
                                                     uint64_t *pwork, uint64_t *piters,
                                                     uint32_t iters, uint32_t body_weight,
                                                     uint32_t entry_weight)
{
    *pwork += (uint64_t)entry_weight + (uint64_t)iters * (uint64_t)body_weight;
    *piters += (uint64_t)iters;
    uint32_t win = __tlr_jit_mode ? (has_loop_or_rec ? 8u : 2u) : (has_loop_or_rec ? 12u : 4u);
    uint32_t c = ++(*pcalls);
    if (c == win) {
        uint64_t min_work =
            __tlr_jit_mode ? 96ULL : ((!has_commit_cost && !is_pub_obj_kern) ? 16ULL : 48ULL);
        if (*pwork < (uint64_t)c * min_work)
            return true;
        if (has_prop_commit && *piters < (uint64_t)c * (__tlr_jit_mode ? 20ULL : 12ULL))
            return true;
        if (__tlr_jit_mode && has_rw_arr && *piters < (uint64_t)c * 64ULL &&
            *pwork < (uint64_t)c * 256ULL)
            return true;
        if (__tlr_jit_mode && has_commit_cost && *piters < (uint64_t)c * 16ULL &&
            *pwork < (uint64_t)c * 384ULL)
            return true;
        if (is_pub_obj_kern &&
            (__tlr_jit_mode ? (*piters < (uint64_t)c * 24ULL)
                            : (*piters < (uint64_t)c * 4ULL && *pwork < (uint64_t)c * 160ULL)))
            return true;
    }
    return false;
}

static bool tlr_can_defer_set_prop(JSValue obj, JSAtom atom, TlrPropIC *ic)
{
    if (TLR_LIKELY(tlr_ic_verify_own_writable(obj, atom, ic)))
        return true;
    const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(obj);
    if ((p[QJS_ABI_OFF_JSObject_flags] & 0x0Au) != 0x02u)
        return false;
    for (int hop = 0; hop < 16 && p; hop++) {
        if (p[QJS_ABI_OFF_JSObject_flags] & 0x08u)
            return false;
        const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);
        uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
        uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
        const uint8_t *sp0 = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
        for (uint32_t k = 0; k < pcnt; k++) {
            if (*(const JSAtom *)(sp0 + ((size_t)k << 3) + 4) == atom)
                return false;
        }
        p = *(const uint8_t *const *)(sh + QJS_ABI_OFF_JSShape_proto);
    }
    return p == NULL;
}

static inline int tlr_frame_defer_set_prop_val(JSContext *ctx, TlrFrameState *fs, JSValue obj,
                                               JSAtom atom, TlrPropIC *ic, JSValue owned_bval)
{
    if (TLR_UNLIKELY(JS_IsException(owned_bval)))
        return -1;
    void *optr = JS_VALUE_GET_PTR(obj);
    if (TLR_UNLIKELY(!tlr_can_defer_set_prop(obj, atom, ic))) {
        JS_FreeValue(ctx, owned_bval);
        return 0;
    }
    for (int i = 0; i < fs->prop_write_count; i++) {
        if (JS_VALUE_GET_PTR(fs->prop_writes[i].obj) == optr && fs->prop_writes[i].atom == atom) {
            JSValue disp = fs->prop_writes[i].bval;
            fs->prop_writes[i].bval = owned_bval;
            if (JS_VALUE_HAS_REF_COUNT(disp) && !tlr_frame_keep_val(fs, disp))
                JS_FreeValue(ctx, disp);
            return 1;
        }
    }
    if (TLR_UNLIKELY(fs->prop_write_count >= 64)) {
        JS_FreeValue(ctx, owned_bval);
        return 0;
    }
    fs->prop_write_bloom |= (1ULL << ((uint32_t)atom & 63u));
    fs->prop_writes[fs->prop_write_count++] =
        (TlrPropWrite){JS_DupValue(ctx, obj), atom, ic, owned_bval};
    return 1;
}

static inline int tlr_fast_set_prop_val_ex(JSContext *ctx, TlrFrameState *fs, JSValue obj,
                                           JSAtom atom, TlrPropIC *ic, bool own_only,
                                           JSValue owned_bval)
{
    if (TLR_UNLIKELY(JS_IsException(owned_bval)))
        return -1;
    if (TLR_UNLIKELY(!own_only &&
                     (fs->prop_write_bloom & (1ULL << ((uint32_t)atom & 63u))) != 0ULL))
        return tlr_frame_defer_set_prop_val(ctx, fs, obj, atom, ic, owned_bval);
    if (TLR_LIKELY(tlr_ic_verify_own_writable(obj, atom, ic))) {
        const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(obj);
        JSValue *props = *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop);
        JSValue *slot_p = &props[ic->slot];
        JSValue oldv = *slot_p;
        TlrThreadState *ts = __tlr_ts;
        if (ts->undo_top > fs->saved_undo_top && ts->undo_arena[ts->undo_top - 1u].slot == slot_p) {
            if (JS_VALUE_HAS_REF_COUNT(oldv))
                JS_FreeValue(ctx, oldv);
            *slot_p = owned_bval;
            if (JS_VALUE_HAS_REF_COUNT(owned_bval)) {
                ts->undo_arena[ts->undo_top - 1u].owns_rc = 1u;
                fs->undo_has_rc = true;
            }
            return 1;
        }
        if (TLR_LIKELY(ts->undo_top < TLR_UNDO_CAP)) {
            uint8_t orc =
                (JS_VALUE_HAS_REF_COUNT(oldv) || JS_VALUE_HAS_REF_COUNT(owned_bval)) ? 1u : 0u;
            if (orc)
                fs->undo_has_rc = true;
            ts->undo_arena[ts->undo_top++] = (TlrUndoEntry){slot_p, oldv, NULL, 0xFFFFFFFFu, orc};
            *slot_p = owned_bval;
            return 1;
        }
    }
    if (own_only) {
        JS_FreeValue(ctx, owned_bval);
        return 0;
    }
    return tlr_frame_defer_set_prop_val(ctx, fs, obj, atom, ic, owned_bval);
}

static inline int tlr_fast_set_prop_val(JSContext *ctx, TlrFrameState *fs, JSValue obj, JSAtom atom,
                                        TlrPropIC *ic, JSValue owned_bval)
{
    return tlr_fast_set_prop_val_ex(ctx, fs, obj, atom, ic, false, owned_bval);
}

/* Decode trivial ES2022 private-field getter `get foo() { return this.#foo; }`:
 * QuickJS bytecode is 5..8 bytes:
 *   0x08 (OP_push_this), optional [0xcf (OP_put_loc0), 0xcb (OP_get_loc0)] or [0xd3 (OP_set_loc0)],
 *   var_ref load (0xe3..0xe6 OP_get_var_ref0..3, 0x5d+u16 OP_get_var_ref, or 0x64+u16 OP_get_var_ref_check),
 *   0x43 (OP_get_private_field), 0x28 (OP_return).
 * Returns borrowed private JSAtom (>0) if matched, else JS_ATOM_NULL. */
static TLR_NOINLINE JSAtom tlr_decode_trivial_priv_getter_atom(JSContext *ctx, const uint8_t *gfn)
{
    if (!gfn || *(const uint16_t *)(gfn + QJS_ABI_OFF_JSObject_class_id) !=
                    QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION)
        return JS_ATOM_NULL;
    const uint8_t *bc =
        *(const uint8_t *const *)(gfn + QJS_ABI_OFF_JSObject_u_func_function_bytecode);
    if (!bc)
        return JS_ATOM_NULL;
    const uint8_t *buf =
        *(const uint8_t *const *)(bc + QJS_ABI_OFF_JSFunctionBytecode_byte_code_buf);
    int blen = *(const int *)(bc + QJS_ABI_OFF_JSFunctionBytecode_byte_code_len);
    uint16_t cv_cnt = *(const uint16_t *)(bc + QJS_ABI_OFF_JSFunctionBytecode_closure_var_count);
    if (!buf || blen < 4 || blen > 11 || buf[0] != 0x08u)
        return JS_ATOM_NULL;
    int pos = 1;
    if (pos + 1 < blen && buf[pos] == 0xCFu && buf[pos + 1] == 0xCBu)
        pos += 2;
    else if (pos < blen && buf[pos] == 0xD3u)
        pos += 1;
    /* Trivial public own-field getter: OP_push_this [stack_check] OP_get_field <u32 atom> OP_return */
    if (pos + 6 == blen && buf[pos] == 0x40u && buf[pos + 5] == 0x28u) {
        JSAtom fa = (JSAtom)((uint32_t)buf[pos + 1] | ((uint32_t)buf[pos + 2] << 8) |
                             ((uint32_t)buf[pos + 3] << 16) | ((uint32_t)buf[pos + 4] << 24));
        return fa;
    }
    if (cv_cnt == 0u)
        return JS_ATOM_NULL;
    uint16_t vref_idx = 0xFFFFu;
    uint8_t vop = buf[pos];
    if (vop >= 0xE3u && vop <= 0xE6u) {
        vref_idx = (uint16_t)(vop - 0xE3u);
        pos += 1;
    } else if ((vop == 0x5Du || vop == 0x64u) && pos + 2 < blen) {
        vref_idx = (uint16_t)buf[pos + 1] | ((uint16_t)buf[pos + 2] << 8);
        pos += 3;
    } else {
        return JS_ATOM_NULL;
    }
    if (pos + 2 != blen || buf[pos] != 0x43u || buf[pos + 1] != 0x28u || vref_idx >= cv_cnt)
        return JS_ATOM_NULL;
    JSValue sym;
    if (!tlr_read_capture(gfn, vref_idx, 0, &sym) || JS_VALUE_GET_TAG(sym) != JS_TAG_SYMBOL)
        return JS_ATOM_NULL;
    JSAtom pa = JS_ValueToAtom(ctx, sym);
    if (pa == JS_ATOM_NULL) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return JS_ATOM_NULL;
    }
    /* Release the ref added by JS_ValueToAtom; the JSVarRef inside gfn keeps the atom alive! */
    JS_FreeAtom(ctx, pa);
    return pa;
}

static bool tbc_ensure_image_atoms(JSContext *ctx, TbcImage *img);
static TLR_NOINLINE void tbc_resolve_priv_atoms(JSContext *ctx, const TbcRtRegistry *reg,
                                                TbcImage *img, const void *func_obj_ptr);
static int tbc_exec_worker(JSContext *ctx, TlrFrameState *fsp, uint32_t *iters_acc, TbcImage *img,
                           TbcWorker *w, const TbcAnyVal *args, TbcAnyVal *out_ret,
                           TbcAnyVal *out_agg, TbcAnyVal *out_caps, uint32_t rec_depth);
static inline JSValue tbc_box_owned_any(JSContext *ctx, TlrFrameState *fsp, uint8_t ty,
                                        TbcAnyVal v);

static TLR_NOINLINE bool tbc_ensure_kernel_cap_map(JSContext *ctx, TbcKernel *ck, const void *fbc)
{
    if (ck->n_captures == 0u)
        return true;
    if (!ck->cap_map || !fbc)
        return false;
    if (ck->cap_map[0] != 65535u)
        return true;
    const uint8_t *bc = (const uint8_t *)fbc;
    uint16_t cv_cnt = *(const uint16_t *)(bc + QJS_ABI_OFF_JSFunctionBytecode_closure_var_count);
    const uint8_t *cvs = *(const uint8_t *const *)(bc + QJS_ABI_OFF_JSFunctionBytecode_closure_var);
    if (cv_cnt == 0u || !cvs)
        return false;
    for (uint8_t k = 0; k < ck->n_captures; k++) {
        JSAtom ca = JS_NewAtom(ctx, ck->cap_names[k]);
        if (ca == JS_ATOM_NULL)
            return false;
        int found = -1;
        for (uint16_t i = 0; i < cv_cnt; i++) {
            if (*(const JSAtom *)(cvs + (size_t)i * 8u + 4u) == ca) {
                found = (int)i;
                break;
            }
        }
        JS_FreeAtom(ctx, ca);
        if (found < 0)
            return false;
        ck->cap_map[k] = (uint16_t)found;
    }
    return true;
}

static TLR_NOINLINE int tlr_invoke_proto_getter_fast(JSContext *ctx, TlrFrameState *fs, JSValue obj,
                                                     const uint8_t *gfn, JSValue *out)
{
    if (!gfn)
        return 0;
    if (*(const uint16_t *)(gfn + QJS_ABI_OFF_JSObject_class_id) ==
        QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION) {
        const void *fbc =
            *(const void *const *)(gfn + QJS_ABI_OFF_JSObject_u_func_function_bytecode);
        uint16_t kid1 = JS_TalariaGetKernelId(fbc);
        TbcRtRegistry *reg = __tlr_ts ? __tlr_ts->cur_rt : NULL;
        if (kid1 == 0u && reg)
            kid1 = tbc_lookup_prof_unbound_kid(reg, fbc);
        if (kid1 != 0u && reg && (uint32_t)(kid1 - 1u) < reg->kern_count) {
            TbcImage *cimg = reg->krefs[kid1 - 1u].img;
            TbcKernel *ck = &cimg->kernels[reg->krefs[kid1 - 1u].local_kidx];
            TbcWorker *cw = &cimg->workers[ck->worker_idx];
            if (ck->n_mut_caps == 0u && ck->n_shell_params <= 16u && !cw->has_set_prop &&
                cw->ret_ty != TBC_TY_AGG &&
                (cimg->atoms_ready || tbc_ensure_image_atoms(ctx, cimg))) {
                if (TLR_UNLIKELY(cimg->n_priv_unresolved > 0u))
                    tbc_resolve_priv_atoms(ctx, reg, cimg, gfn);
                if (tbc_ensure_kernel_cap_map(ctx, ck, fbc)) {
                    TbcAnyVal cargs[16];
                    bool ok = true;
                    for (uint8_t ix = 0; ix < ck->n_shell_params; ix++) {
                        const TbcShellParam *sp = &ck->shell_params[ix];
                        memset(&cargs[ix], 0, sizeof(TbcAnyVal));
                        if (sp->src_kind == TBC_PSRC_ARG_PRESENT ||
                            sp->src_kind == TBC_PSRC_ARG_NON_NULLISH) {
                            cargs[ix].i32 = 0;
                        } else if (sp->src_kind == TBC_PSRC_THIS) {
                            if (sp->unbox_ty == TBC_TY_PLAIN_OBJ || sp->unbox_ty == TBC_TY_BOXED) {
                                cargs[ix].val = obj;
                            } else {
                                ok = false;
                                break;
                            }
                        } else if (sp->src_kind == TBC_PSRC_CAPTURE) {
                            JSValue capv;
                            if (!tlr_read_capture(gfn, ck->cap_map[sp->src_idx], 0, &capv)) {
                                ok = false;
                                break;
                            }
                            if (sp->unbox_ty == TBC_TY_PLAIN_OBJ || sp->unbox_ty == TBC_TY_BOXED) {
                                if (sp->unbox_ty == TBC_TY_PLAIN_OBJ &&
                                    !tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(capv))) {
                                    ok = false;
                                    break;
                                }
                                cargs[ix].val = capv;
                            } else {
                                ok = false;
                                break;
                            }
                        } else {
                            ok = false;
                            break;
                        }
                    }
                    if (ok) {
                        uint32_t giters = 0u;
                        TbcAnyVal cret;
                        memset(&cret, 0, sizeof(cret));
                        int crc = tbc_exec_worker(ctx, fs, &giters, cimg, cw, cargs, &cret, NULL,
                                                  NULL, 1u);
                        if (TLR_UNLIKELY(crc > 0))
                            return -1;
                        if (TLR_LIKELY(crc == 0)) {
                            JSValue bv = (cw->ret_ty == TBC_TY_VOID)
                                             ? JS_UNDEFINED
                                             : tbc_box_owned_any(ctx, fs, cw->ret_ty, cret);
                            if (TLR_UNLIKELY(JS_IsException(bv)))
                                return -1;
                            if (JS_VALUE_HAS_REF_COUNT(bv) &&
                                TLR_UNLIKELY(!tlr_frame_keep_val(fs, bv))) {
                                JS_FreeValue(ctx, bv);
                                return 0;
                            }
                            if (__tlr_jit_mode)
                                fs->js_call_count++;
                            *out = bv;
                            return 1;
                        }
                    }
                }
            }
        }
    }
    if (fs->disallow_js_call || fs->prop_write_count != 0 || __tlr_undo_top != fs->saved_undo_top ||
        fs->has_rw_jsarray || fs->col_undo_count != 0)
        return 0;
    fs->js_call_count++;
    JSValue gval = JS_MKPTR(JS_TAG_OBJECT, (void *)gfn);
    JSValue gv = JS_Call(ctx, gval, obj, 0, NULL);
    if (fs->saved_rt) {
        __tlr_ts->cur_rt = fs->saved_rt;
        fs->saved_rt->ctx = fs->saved_ctx;
        __tlr_ts->cur_len_atom = fs->saved_len_atom;
    }
    if (TLR_UNLIKELY(JS_IsException(gv)))
        return -1;
    if (JS_VALUE_HAS_REF_COUNT(gv) && TLR_UNLIKELY(!tlr_frame_keep_val(fs, gv))) {
        JS_FreeValue(ctx, gv);
        return 0;
    }
    *out = gv;
    return 1;
}

static TLR_ALWAYS_INLINE bool tlr_verify_pic_proto_chain(const uint8_t *sh, uint8_t hops,
                                                         uint16_t proto_slot,
                                                         const void *const *proto_shapes,
                                                         const void *getter_ptr)
{
    if (TLR_UNLIKELY(hops == 0u || hops > TLR_PIC_MAX_HOPS || !getter_ptr))
        return false;
    const uint8_t *cur_sh = sh;
    for (uint8_t h = 0; h < hops; h++) {
        const uint8_t *pr = *(const uint8_t *const *)(cur_sh + QJS_ABI_OFF_JSShape_proto);
        if (TLR_UNLIKELY(!pr || (pr[QJS_ABI_OFF_JSObject_flags] & 0x08u)))
            return false;
        const uint8_t *psh = *(const uint8_t *const *)(pr + QJS_ABI_OFF_JSObject_shape);
        if (TLR_UNLIKELY((const void *)psh != proto_shapes[h]))
            return false;
        if (h + 1u == hops) {
            const JSValue *pprops = *(const JSValue *const *)(pr + QJS_ABI_OFF_JSObject_prop);
            if (TLR_UNLIKELY(*(const void *const *)&pprops[proto_slot] != getter_ptr))
                return false;
        }
        cur_sh = psh;
    }
    return true;
}

static TLR_ALWAYS_INLINE bool
tlr_check_pic_entry(const uint8_t *p, const uint8_t *sh, uint32_t pcnt, const uint8_t *sp_base,
                    JSAtom req_atom, uint8_t kind, uint32_t slot, JSAtom target_atom, uint8_t hops,
                    uint16_t proto_slot, const void *proto_ptr, const void *proto_shape,
                    const void *const *proto_shapes, const void *getter_ptr, JSValue *out)
{
    if (kind == TLR_PIC_OWN) {
        if (TLR_LIKELY(slot < pcnt && target_atom == req_atom)) {
            const uint8_t *sp = sp_base + ((size_t)slot << 3);
            if (TLR_LIKELY(*(const JSAtom *)(sp + 4) == target_atom &&
                           ((*(const uint32_t *)sp >> 26) & 0x30u) == 0u)) {
                *out = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[slot];
                return true;
            }
        }
        return false;
    }
    if (kind == TLR_PIC_PRIV_GETTER) {
        if (TLR_UNLIKELY(slot >= pcnt || hops == 0u || hops > TLR_PIC_MAX_HOPS))
            return false;
        const uint8_t *sp = sp_base + ((size_t)slot << 3);
        if (TLR_UNLIKELY(*(const JSAtom *)(sp + 4) != target_atom ||
                         ((*(const uint32_t *)sp >> 26) & 0x30u) != 0u))
            return false;
        const uint8_t *cur_sh = sh;
        for (uint8_t h = 0; h < hops; h++) {
            const uint8_t *pr = *(const uint8_t *const *)(cur_sh + QJS_ABI_OFF_JSShape_proto);
            if (TLR_UNLIKELY(!pr || (pr[QJS_ABI_OFF_JSObject_flags] & 0x08u)))
                return false;
            const uint8_t *psh = *(const uint8_t *const *)(pr + QJS_ABI_OFF_JSObject_shape);
            if (TLR_UNLIKELY((const void *)psh != proto_shapes[h]))
                return false;
            if (h + 1u == hops) {
                const JSValue *pprops = *(const JSValue *const *)(pr + QJS_ABI_OFF_JSObject_prop);
                if (TLR_UNLIKELY(*(const void *const *)&pprops[proto_slot] != getter_ptr))
                    return false;
            }
            cur_sh = psh;
        }
        *out = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[slot];
        return true;
    }
    if (kind == TLR_PIC_PROTO1_DATA && proto_ptr != NULL) {
        const uint8_t *pr = *(const uint8_t *const *)(sh + QJS_ABI_OFF_JSShape_proto);
        if (TLR_LIKELY((const void *)pr == proto_ptr &&
                       !(pr[QJS_ABI_OFF_JSObject_flags] & 0x08u))) {
            const uint8_t *psh = *(const uint8_t *const *)(pr + QJS_ABI_OFF_JSObject_shape);
            if (TLR_LIKELY((const void *)psh == proto_shape)) {
                uint32_t p_pcnt = (uint32_t)*(const int *)(psh + QJS_ABI_OFF_JSShape_prop_count);
                uint32_t p_mask = *(const uint32_t *)(psh + QJS_ABI_OFF_JSShape_prop_hash_mask);
                const uint8_t *psp = psh + QJS_ABI_OFF_JSShape_hash_table +
                                     ((size_t)(p_mask + 1u) << 2) + ((size_t)proto_slot << 3);
                if (TLR_LIKELY(proto_slot < p_pcnt && *(const JSAtom *)(psp + 4) == req_atom &&
                               ((*(const uint32_t *)psp >> 26) & 0x30u) == 0u)) {
                    *out = (*(const JSValue *const *)(pr + QJS_ABI_OFF_JSObject_prop))[proto_slot];
                    return true;
                }
            }
        }
    }
    return false;
}

static inline void tlr_swap_pic_entries(TlrPropIC *ic)
{
    const void *t_sh = ic->shape;
    ic->shape = ic->shape2;
    ic->shape2 = t_sh;
    uint32_t t_sl = ic->slot;
    ic->slot = ic->slot2;
    ic->slot2 = t_sl;
    JSAtom t_at = ic->target_atom;
    ic->target_atom = ic->target_atom2;
    ic->target_atom2 = t_at;
    uint8_t t_kd = ic->kind;
    ic->kind = ic->kind2;
    ic->kind2 = t_kd;
    uint8_t t_hp = ic->getter_hops;
    ic->getter_hops = ic->getter_hops2;
    ic->getter_hops2 = t_hp;
    uint16_t t_ps = ic->proto_slot;
    ic->proto_slot = ic->proto_slot2;
    ic->proto_slot2 = t_ps;
    const void *t_pp = ic->proto_ptr;
    ic->proto_ptr = ic->proto_ptr2;
    ic->proto_ptr2 = t_pp;
    const void *t_psh = ic->proto_shape;
    ic->proto_shape = ic->proto_shape2;
    ic->proto_shape2 = t_psh;
    for (uint32_t i = 0; i < TLR_PIC_MAX_HOPS; i++) {
        const void *tp = ic->proto_shapes[i];
        ic->proto_shapes[i] = ic->proto_shapes2[i];
        ic->proto_shapes2[i] = tp;
    }
    const void *t_gp = ic->getter_ptr;
    ic->getter_ptr = ic->getter_ptr2;
    ic->getter_ptr2 = t_gp;
}

static inline void tlr_store_pic_entry(TlrPropIC *ic, const void *sh, uint8_t kind, uint32_t slot,
                                       JSAtom target_atom, uint8_t hops, uint16_t proto_slot,
                                       const void *proto_ptr, const void *proto_shape,
                                       const void *const *pshapes, const void *getter_ptr)
{
    if (ic->shape != NULL && ic->shape != sh) {
        ic->shape2 = ic->shape;
        ic->slot2 = ic->slot;
        ic->target_atom2 = ic->target_atom;
        ic->kind2 = ic->kind;
        ic->getter_hops2 = ic->getter_hops;
        ic->proto_slot2 = ic->proto_slot;
        ic->proto_ptr2 = ic->proto_ptr;
        ic->proto_shape2 = ic->proto_shape;
        for (uint32_t i = 0; i < TLR_PIC_MAX_HOPS; i++)
            ic->proto_shapes2[i] = ic->proto_shapes[i];
        ic->getter_ptr2 = ic->getter_ptr;
    }
    if (true) {
        ic->shape = sh;
        ic->slot = slot;
        ic->target_atom = target_atom;
        ic->kind = kind;
        ic->getter_hops = hops;
        ic->proto_slot = proto_slot;
        ic->proto_ptr = proto_ptr;
        ic->proto_shape = proto_shape;
        for (uint32_t i = 0; i < TLR_PIC_MAX_HOPS; i++)
            ic->proto_shapes[i] = pshapes ? pshapes[i] : NULL;
        ic->getter_ptr = getter_ptr;
        ic->repl_idx = 1u;
    } else {
        ic->shape2 = sh;
        ic->slot2 = slot;
        ic->target_atom2 = target_atom;
        ic->kind2 = kind;
        ic->getter_hops2 = hops;
        ic->proto_slot2 = proto_slot;
        ic->proto_ptr2 = proto_ptr;
        ic->proto_shape2 = proto_shape;
        for (uint32_t i = 0; i < TLR_PIC_MAX_HOPS; i++)
            ic->proto_shapes2[i] = pshapes ? pshapes[i] : NULL;
        ic->getter_ptr2 = getter_ptr;
        ic->repl_idx = 0u;
    }
}

static inline int tlr_frame_get_prop_ic_flags(JSContext *ctx, TlrFrameState *fs, JSValue obj,
                                              JSAtom atom, TlrPropIC *ic, uint16_t prop_flags,
                                              JSValue *out)
{
    bool own_only = (prop_flags & TBC_PROP_OWN_ONLY) != 0u;
    bool must_exist = own_only || ((prop_flags & TBC_PROP_MUST_EXIST) != 0u);
    void *obj_ptr = JS_VALUE_GET_PTR(obj);
    if (TLR_UNLIKELY(fs->prop_write_count > 0 &&
                     (fs->prop_write_bloom & (1ULL << ((uint32_t)atom & 63u))) != 0ULL)) {
        for (int i = fs->prop_write_count - 1; i >= 0; i--) {
            if (JS_VALUE_GET_PTR(fs->prop_writes[i].obj) == obj_ptr &&
                fs->prop_writes[i].atom == atom) {
                *out = fs->prop_writes[i].bval;
                return 1;
            }
        }
    }
    const uint8_t *p = (const uint8_t *)obj_ptr;
    if (TLR_LIKELY(!(p[QJS_ABI_OFF_JSObject_flags] & 0x08u))) {
        const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);
        uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
        uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
        const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
        if (ic->kind == TLR_PIC_OWN &&
            TLR_LIKELY(tlr_check_pic_entry(p, sh, pcnt, sp_base, atom, TLR_PIC_OWN, ic->slot,
                                           ic->target_atom, 0u, 0u, NULL, NULL, NULL, NULL, out))) {
            return 1;
        }
        if (ic->kind2 == TLR_PIC_OWN &&
            TLR_LIKELY(tlr_check_pic_entry(p, sh, pcnt, sp_base, atom, TLR_PIC_OWN, ic->slot2,
                                           ic->target_atom2, 0u, 0u, NULL, NULL, NULL, NULL,
                                           out))) {
            return 1;
        }
        if (TLR_LIKELY(!own_only && sh == ic->shape && ic->kind != TLR_PIC_OWN)) {
            if (ic->kind == TLR_PIC_PROTO_GETTER) {
                if (TLR_LIKELY(ic->target_atom == atom &&
                               tlr_verify_pic_proto_chain(sh, ic->getter_hops, ic->proto_slot,
                                                          ic->proto_shapes, ic->getter_ptr))) {
                    int grc = tlr_invoke_proto_getter_fast(ctx, fs, obj,
                                                           (const uint8_t *)ic->getter_ptr, out);
                    if (grc != 0)
                        return grc;
                }
            } else if (TLR_LIKELY(tlr_check_pic_entry(
                           p, sh, pcnt, sp_base, atom, ic->kind, ic->slot, ic->target_atom,
                           ic->getter_hops, ic->proto_slot, ic->proto_ptr, ic->proto_shape,
                           ic->proto_shapes, ic->getter_ptr, out))) {
                return 1;
            }
        } else if (!own_only && sh == ic->shape2 && ic->kind2 != TLR_PIC_OWN) {
            if (ic->kind2 == TLR_PIC_PROTO_GETTER) {
                if (TLR_LIKELY(ic->target_atom2 == atom &&
                               tlr_verify_pic_proto_chain(sh, ic->getter_hops2, ic->proto_slot2,
                                                          ic->proto_shapes2, ic->getter_ptr2))) {
                    tlr_swap_pic_entries(ic);
                    int grc = tlr_invoke_proto_getter_fast(ctx, fs, obj,
                                                           (const uint8_t *)ic->getter_ptr, out);
                    if (grc != 0)
                        return grc;
                }
            } else if (TLR_LIKELY(tlr_check_pic_entry(
                           p, sh, pcnt, sp_base, atom, ic->kind2, ic->slot2, ic->target_atom2,
                           ic->getter_hops2, ic->proto_slot2, ic->proto_ptr2, ic->proto_shape2,
                           ic->proto_shapes2, ic->getter_ptr2, out))) {
                tlr_swap_pic_entries(ic);
                return 1;
            }
        }
        uint32_t pg_idx = (uint32_t)((((uintptr_t)sh >> 4) ^ ((uintptr_t)sh >> 11) ^
                                      ((uintptr_t)atom * 2654435761u)) &
                                     63u);
        TlrPolyGetterIC *pg = &__tlr_ts->poly_getter_ic[pg_idx];
        if (!own_only && pg->shape == sh && pg->recv_pcnt == pcnt && pg->atom == atom &&
            TLR_LIKELY(tlr_verify_pic_proto_chain(sh, pg->hops, pg->proto_slot, pg->proto_shapes,
                                                  pg->getter_ptr))) {
            int grc =
                tlr_invoke_proto_getter_fast(ctx, fs, obj, (const uint8_t *)pg->getter_ptr, out);
            if (grc != 0)
                return grc;
        }
        bool own_found = false;
        for (uint32_t k = 0; k < pcnt; k++) {
            const uint8_t *sp = sp_base + ((size_t)k << 3);
            if (*(const JSAtom *)(sp + 4) == atom) {
                own_found = true;
                if (((*(const uint32_t *)sp >> 26) & 0x30u) == 0u) {
                    tlr_store_pic_entry(ic, sh, TLR_PIC_OWN, k, atom, 0u, 0u, NULL, NULL, NULL,
                                        NULL);
                    *out = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[k];
                    return 1;
                }
                break;
            }
        }
        if (own_only)
            return 0;
        if (!own_found) {
            const void *pshapes[TLR_PIC_MAX_HOPS] = {NULL, NULL, NULL, NULL, NULL, NULL};
            const uint8_t *cur_sh = sh;
            for (uint8_t hop = 1u; hop <= TLR_PIC_MAX_HOPS; hop++) {
                const uint8_t *pr = *(const uint8_t *const *)(cur_sh + QJS_ABI_OFF_JSShape_proto);
                if (!pr || (pr[QJS_ABI_OFF_JSObject_flags] & 0x08u))
                    break;
                const uint8_t *psh = *(const uint8_t *const *)(pr + QJS_ABI_OFF_JSObject_shape);
                pshapes[hop - 1u] = psh;
                uint32_t p_pcnt = (uint32_t)*(const int *)(psh + QJS_ABI_OFF_JSShape_prop_count);
                uint32_t p_mask = *(const uint32_t *)(psh + QJS_ABI_OFF_JSShape_prop_hash_mask);
                const uint8_t *psp_base =
                    psh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(p_mask + 1u) << 2);
                bool proto_found = false;
                for (uint32_t pk = 0; pk < p_pcnt; pk++) {
                    const uint8_t *psp = psp_base + ((size_t)pk << 3);
                    if (*(const JSAtom *)(psp + 4) == atom) {
                        proto_found = true;
                        uint32_t ptype = (*(const uint32_t *)psp >> 26) & 0x30u;
                        if (ptype == 0u && hop == 1u) {
                            tlr_store_pic_entry(ic, sh, TLR_PIC_PROTO1_DATA, 0xFFFFFFFFu, atom, 1u,
                                                (uint16_t)pk, pr, psh, pshapes, NULL);
                            *out = (*(const JSValue *const *)(pr + QJS_ABI_OFF_JSObject_prop))[pk];
                            return 1;
                        }
                        if (ptype == 0x10u && pk <= 0xFFFFu) {
                            const JSValue *pprops =
                                *(const JSValue *const *)(pr + QJS_ABI_OFF_JSObject_prop);
                            const uint8_t *gfn = *(const uint8_t *const *)&pprops[pk];
                            JSAtom priv_atom = tlr_decode_trivial_priv_getter_atom(ctx, gfn);
                            if (priv_atom != JS_ATOM_NULL) {
                                for (uint32_t ok = 0; ok < pcnt; ok++) {
                                    const uint8_t *osp = sp_base + ((size_t)ok << 3);
                                    if (*(const JSAtom *)(osp + 4) == priv_atom &&
                                        ((*(const uint32_t *)osp >> 26) & 0x30u) == 0u) {
                                        tlr_store_pic_entry(ic, sh, TLR_PIC_PRIV_GETTER, ok,
                                                            priv_atom, hop, (uint16_t)pk, pr, psh,
                                                            pshapes, gfn);
                                        *out = (*(
                                            const JSValue *const *)(p +
                                                                    QJS_ABI_OFF_JSObject_prop))[ok];
                                        return 1;
                                    }
                                }
                            }
                            if (gfn) {
                                int grc = tlr_invoke_proto_getter_fast(ctx, fs, obj, gfn, out);
                                if (grc < 0)
                                    return -1;
                                if (grc > 0) {
                                    if (priv_atom == JS_ATOM_NULL) {
                                        priv_atom = tlr_decode_trivial_priv_getter_atom(ctx, gfn);
                                        if (priv_atom != JS_ATOM_NULL) {
                                            for (uint32_t ok = 0; ok < pcnt; ok++) {
                                                const uint8_t *osp = sp_base + ((size_t)ok << 3);
                                                if (*(const JSAtom *)(osp + 4) == priv_atom &&
                                                    ((*(const uint32_t *)osp >> 26) & 0x30u) ==
                                                        0u) {
                                                    tlr_store_pic_entry(
                                                        ic, sh, TLR_PIC_PRIV_GETTER, ok, priv_atom,
                                                        hop, (uint16_t)pk, pr, psh, pshapes, gfn);
                                                    return 1;
                                                }
                                            }
                                        }
                                    }
                                    tlr_store_pic_entry(ic, sh, TLR_PIC_PROTO_GETTER, 0xFFFFFFFFu,
                                                        atom, hop, (uint16_t)pk, pr, psh, pshapes,
                                                        gfn);
                                    pg->shape = sh;
                                    pg->recv_pcnt = pcnt;
                                    pg->atom = atom;
                                    pg->hops = hop;
                                    pg->proto_slot = (uint16_t)pk;
                                    for (uint32_t hi = 0; hi < TLR_PIC_MAX_HOPS; hi++)
                                        pg->proto_shapes[hi] = pshapes[hi];
                                    pg->getter_ptr = gfn;
                                    return 1;
                                }
                            }
                        }
                        break;
                    }
                }
                if (proto_found)
                    break;
                cur_sh = psh;
            }
        }
    } else if (own_only) {
        return 0;
    }
    if (TLR_UNLIKELY(fs->disallow_js_call))
        return 0;
    if (TLR_UNLIKELY(must_exist)) {
        int has = JS_HasProperty(ctx, obj, atom);
        if (has <= 0)
            return (has < 0) ? -1 : 0;
    }
    JSValue slowv = JS_GetProperty(ctx, obj, atom);
    if (TLR_UNLIKELY(JS_IsException(slowv)))
        return -1;
    if (JS_VALUE_HAS_REF_COUNT(slowv) && TLR_UNLIKELY(!tlr_frame_keep_val(fs, slowv))) {
        JS_FreeValue(ctx, slowv);
        *out = JS_UNDEFINED;
        return 0;
    }
    *out = slowv;
    return 2;
}

static inline TLR_UNUSED int tlr_frame_get_prop_ic_ex(JSContext *ctx, TlrFrameState *fs,
                                                      JSValue obj, JSAtom atom, TlrPropIC *ic,
                                                      bool must_exist, JSValue *out)
{
    return tlr_frame_get_prop_ic_flags(ctx, fs, obj, atom, ic,
                                       must_exist ? TBC_PROP_MUST_EXIST : 0u, out);
}

static inline int tlr_frame_get_prop_ic(JSContext *ctx, TlrFrameState *fs, JSValue obj, JSAtom atom,
                                        TlrPropIC *ic, JSValue *out)
{
    return tlr_frame_get_prop_ic_flags(ctx, fs, obj, atom, ic, 0u, out);
}

static TLR_ALWAYS_INLINE int32_t tlr_f64_to_i32(double d)
{
    if (TLR_LIKELY(d >= -2147483648.0 && d <= 2147483647.0))
        return (int32_t)d;
    if (TLR_LIKELY(d >= -9007199254740992.0 && d <= 9007199254740992.0))
        return (int32_t)(uint64_t)(int64_t)d;
    if (!isfinite(d) || d == 0.0)
        return 0;
    double m = fmod(trunc(d), 4294967296.0);
    if (m < 0.0)
        m += 4294967296.0;
    return (int32_t)(uint32_t)m;
}

static inline uint8_t tlr_f64_to_u8c(double d)
{
    if (!(d > 0.0))
        return 0;
    if (d >= 255.0)
        return 255;
    double f = floor(d), diff = d - f;
    if (diff < 0.5)
        return (uint8_t)f;
    if (diff > 0.5)
        return (uint8_t)(f + 1.0);
    uint8_t u = (uint8_t)f;
    return (u & 1u) ? (uint8_t)(u + 1u) : u;
}

static inline double tlr_js_round(double d)
{
    if (!isfinite(d) || d == 0.0)
        return d;
    double f = floor(d);
    if (d - f < 0.5)
        return (f == 0.0 && d < 0.0) ? -0.0 : f;
    double r = f + 1.0;
    return (r == 0.0 && d < 0.0) ? -0.0 : r;
}

static inline double tlr_js_fmod(double x, double y)
{
    if (isnan(x) || isnan(y) || isinf(x) || y == 0.0)
        return NAN;
    if (isinf(y))
        return x;
    return fmod(x, y);
}

static TLR_ALWAYS_INLINE bool tlr_try_unbox_i32_bit(JSValueConst v, int32_t *out)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (TLR_LIKELY(tag == JS_TAG_INT)) {
        *out = JS_VALUE_GET_INT(v);
        return true;
    }
    if (JS_TAG_IS_FLOAT64(tag)) {
        double d = JS_VALUE_GET_FLOAT64(v);
        if (d >= -2147483648.0 && d <= 4294967295.0) {
            int64_t i64 = (int64_t)d;
            if ((double)i64 == d) {
                *out = (int32_t)(uint32_t)(uint64_t)i64;
                return true;
            }
        }
        return false;
    }
    if (tag == JS_TAG_BOOL) {
        *out = JS_VALUE_GET_BOOL(v);
        return true;
    }
    return false;
}

static TLR_ALWAYS_INLINE bool tlr_try_unbox_i32(JSValueConst v, int32_t *out)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (TLR_LIKELY(tag == JS_TAG_INT)) {
        *out = JS_VALUE_GET_INT(v);
        return true;
    }
    if (JS_TAG_IS_FLOAT64(tag)) {
        double d = JS_VALUE_GET_FLOAT64(v);
        if (d >= -2147483648.0 && d <= 2147483647.0) {
            int32_t i = (int32_t)d;
            if ((double)i == d && !(i == 0 && signbit(d))) {
                *out = i;
                return true;
            }
        }
    }
    return false;
}

static TLR_ALWAYS_INLINE bool tlr_try_unbox_i32_or_bool(JSValueConst v, int32_t *out)
{
    if (JS_VALUE_GET_TAG(v) == JS_TAG_BOOL) {
        *out = JS_VALUE_GET_BOOL(v);
        return true;
    }
    return tlr_try_unbox_i32(v, out);
}

static TLR_ALWAYS_INLINE bool tlr_try_unbox_f64(JSValueConst v, double *out)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (tag == JS_TAG_INT) {
        *out = (double)JS_VALUE_GET_INT(v);
        return true;
    }
    if (JS_TAG_IS_FLOAT64(tag)) {
        *out = JS_VALUE_GET_FLOAT64(v);
        return true;
    }
    return false;
}

static TLR_ALWAYS_INLINE bool tlr_try_unbox_f64_or_bool(JSValueConst v, double *out)
{
    if (JS_VALUE_GET_TAG(v) == JS_TAG_BOOL) {
        *out = (double)JS_VALUE_GET_BOOL(v);
        return true;
    }
    return tlr_try_unbox_f64(v, out);
}

static inline bool tlr_extract_jsstring_raw(JSValueConst flat, const uint8_t **out_raw,
                                            uint32_t *out_len, uint8_t *out_wide)
{
    const uint8_t *sp = (const uint8_t *)JS_VALUE_GET_PTR(flat);
    uint32_t w0 = *(const uint32_t *)sp;
    *out_len = w0 & 0x7fffffffU;
    *out_wide = (uint8_t)(w0 >> 31);
    uint32_t kind = (sp[7] >> 4) & 0x3U;
    uint32_t hsz = __tlr_str_hdr_sz;
    if (kind == 0u) {
        *out_raw = sp + hsz;
        return true;
    }
    if (kind == 1u) {
        const uint8_t *par = *(const uint8_t *const *)(sp + hsz);
        uint32_t st = *(const uint32_t *)(sp + hsz + sizeof(void *));
        *out_raw = par + hsz + st;
        return true;
    }
    if (kind == 2u) {
        *out_raw = *(const uint8_t *const *)(sp + hsz);
        return true;
    }
    return false;
}

static TlrStrDesc *tlr_bind_str(JSContext *ctx, TlrFrameState *fs, JSValueConst v)
{
    int tag = JS_VALUE_GET_TAG(v);
    JSValue flat = v;
    if (tag == TLR_TAG_STRING_ROPE) {
        flat = JS_ToString(ctx, v);
        if (TLR_UNLIKELY(JS_IsException(flat))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return NULL;
        }
        if (TLR_UNLIKELY(!tlr_frame_keep_val(fs, flat))) {
            JS_FreeValue(ctx, flat);
            return NULL;
        }
        tag = JS_VALUE_GET_TAG(flat);
    }
    if (TLR_UNLIKELY(tag != JS_TAG_STRING))
        return NULL;
    const uint8_t *raw = NULL;
    uint32_t len = 0u;
    uint8_t is_wide = 0u;
    if (TLR_UNLIKELY(!tlr_extract_jsstring_raw(flat, &raw, &len, &is_wide)))
        return NULL;
    if (len == 1u && !is_wide && raw[0] < 128u)
        return &__tlr_ascii_chars[raw[0]];
    if (TLR_UNLIKELY(__tlr_str_top >= TLR_STR_ARENA_CAP))
        return NULL;
    TlrStrDesc *d = &__tlr_str_arena[__tlr_str_top++];
    d->obj = flat;
    d->raw = raw;
    d->lazy_utf8 = NULL;
    d->len = len;
    d->lazy_blen = 0u;
    d->is_wide = is_wide;
    return d;
}

static TLR_ALWAYS_INLINE int tlr_str_eq(const TlrStrDesc *a, const TlrStrDesc *b)
{
    if (a == b)
        return 1;
    if (!a || !b || a->len != b->len || TLR_UNLIKELY(((a->is_wide | b->is_wide) & 0x80u) != 0u))
        return 0;
    if (!JS_IsUndefined(a->obj) && JS_VALUE_GET_PTR(a->obj) == JS_VALUE_GET_PTR(b->obj))
        return 1;
    if (a->len == 0u)
        return 1;
    if (TLR_LIKELY(a->is_wide == b->is_wide))
        return memcmp(a->raw, b->raw, a->is_wide ? ((size_t)a->len << 1) : (size_t)a->len) == 0 ? 1
                                                                                                : 0;
    const uint8_t *n8 = a->is_wide ? b->raw : a->raw;
    const uint16_t *w16 = (const uint16_t *)(a->is_wide ? a->raw : b->raw);
    for (uint32_t i = 0; i < a->len; i++) {
        if ((uint16_t)n8[i] != w16[i])
            return 0;
    }
    return 1;
}

static inline int tlr_str_cmp(const TlrStrDesc *a, const TlrStrDesc *b)
{
    if (a == b || (!JS_IsUndefined(a->obj) && JS_VALUE_GET_PTR(a->obj) == JS_VALUE_GET_PTR(b->obj)))
        return 0;
    uint32_t min_len = a->len < b->len ? a->len : b->len;
    if (!a->is_wide && !b->is_wide) {
        int c = min_len ? memcmp(a->raw, b->raw, min_len) : 0;
        if (c != 0)
            return c;
    } else {
        for (uint32_t i = 0; i < min_len; i++) {
            uint16_t ca = a->is_wide ? ((const uint16_t *)a->raw)[i] : (uint16_t)a->raw[i];
            uint16_t cb = b->is_wide ? ((const uint16_t *)b->raw)[i] : (uint16_t)b->raw[i];
            if (ca != cb)
                return ca < cb ? -1 : 1;
        }
    }
    return (a->len < b->len) ? -1 : (a->len > b->len ? 1 : 0);
}

static TLR_ALWAYS_INLINE bool tlr_str_char_code_at(const TlrStrDesc *s, int32_t idx, int32_t *out)
{
    if (TLR_UNLIKELY((uint32_t)idx >= s->len))
        return false;
    *out = s->is_wide ? (int32_t)((const uint16_t *)s->raw)[(uint32_t)idx]
                      : (int32_t)s->raw[(uint32_t)idx];
    return true;
}

static inline bool tlr_str_char_code_at_fidx(const TlrStrDesc *s, double fidx, int32_t *out)
{
    if (TLR_UNLIKELY(!(fidx >= 0.0 && fidx <= 2147483647.0)))
        return false;
    int32_t ix = (int32_t)fidx;
    if (TLR_UNLIKELY((double)ix != fidx))
        return false;
    return tlr_str_char_code_at(s, ix, out);
}

static TLR_ALWAYS_INLINE int32_t tlr_extract_cmp_id(JSValueConst fn_val)
{
    if (TLR_UNLIKELY(JS_VALUE_GET_TAG(fn_val) != JS_TAG_OBJECT))
        return 0;
    const uint8_t *p = (const uint8_t *)JS_VALUE_GET_PTR(fn_val);
    if (TLR_UNLIKELY(*(const uint16_t *)(p + QJS_ABI_OFF_JSObject_class_id) !=
                     QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION))
        return 0;
    return JS_TalariaGetComparatorId(
        *(const void *const *)(p + QJS_ABI_OFF_JSObject_u_func_function_bytecode));
}

static inline TlrStrDesc *tlr_new_str_view(const uint8_t *raw, uint32_t len, uint8_t is_wide)
{
    if (len == 0u)
        return &__tlr_empty_str;
    if (len == 1u && !is_wide && raw[0] < 128u)
        return &__tlr_ascii_chars[raw[0]];
    if (TLR_UNLIKELY(__tlr_str_top >= TLR_STR_ARENA_CAP))
        return NULL;
    TlrStrDesc *d = &__tlr_str_arena[__tlr_str_top++];
    d->obj = JS_UNDEFINED;
    d->raw = raw;
    d->lazy_utf8 = NULL;
    d->len = len;
    d->lazy_blen = 0u;
    d->is_wide = is_wide;
    return d;
}

static inline bool tlr_str_code_point_at(const TlrStrDesc *s, double fidx, int32_t *out)
{
    double ti = isnan(fidx) ? 0.0 : trunc(fidx);
    if (TLR_UNLIKELY(ti < 0.0 || ti >= (double)s->len))
        return false;
    uint32_t u = (uint32_t)ti;
    if (!s->is_wide) {
        *out = (int32_t)s->raw[u];
        return true;
    }
    const uint16_t *w = (const uint16_t *)s->raw;
    uint32_t c0 = w[u];
    if (c0 >= 0xD800u && c0 <= 0xDBFFu && u + 1u < s->len && w[u + 1u] >= 0xDC00u &&
        w[u + 1u] <= 0xDFFFu)
        *out = (int32_t)(0x10000u + (((c0 - 0xD800u) << 10) | (w[u + 1u] - 0xDC00u)));
    else
        *out = (int32_t)c0;
    return true;
}

static inline TlrStrDesc *tlr_str_char_at(const TlrStrDesc *s, double fidx)
{
    double ti = isnan(fidx) ? 0.0 : trunc(fidx);
    if (ti < 0.0 || ti >= (double)s->len)
        return &__tlr_empty_str;
    uint32_t u = (uint32_t)ti;
    return tlr_new_str_view(s->raw + (s->is_wide ? ((size_t)u << 1) : (size_t)u), 1u, s->is_wide);
}

static inline TlrStrDesc *tlr_str_from_char_code(int32_t code)
{
    uint16_t u = (uint16_t)(uint32_t)code;
    if (u < 128u)
        return &__tlr_ascii_chars[u];
    if (u < 256u) {
        if (TLR_UNLIKELY(__tlr_u8_top + 1u > TLR_ARENA_BYTES))
            return NULL;
        uint8_t *p = &__tlr_u8_arena[__tlr_u8_top++];
        *p = (uint8_t)u;
        return tlr_new_str_view(p, 1u, 0u);
    }
    size_t al = (__tlr_u8_top + 1u) & ~(size_t)1u;
    if (TLR_UNLIKELY(al + 2u > TLR_ARENA_BYTES))
        return NULL;
    uint16_t *p = (uint16_t *)&__tlr_u8_arena[al];
    __tlr_u8_top = al + 2u;
    *p = u;
    return tlr_new_str_view((const uint8_t *)p, 1u, 1u);
}

static inline int32_t tlr_clamp_rel(double d, int32_t len)
{
    if (isnan(d))
        return 0;
    double t = trunc(d);
    if (t < 0.0) {
        double r = (double)len + t;
        return r <= 0.0 ? 0 : (int32_t)r;
    }
    return t >= (double)len ? len : (int32_t)t;
}

static inline TlrStrDesc *tlr_str_elem_at(const TlrStrDesc *s, int32_t idx)
{
    if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->len))
        return NULL;
    uint16_t u =
        s->is_wide ? ((const uint16_t *)s->raw)[(uint32_t)idx] : (uint16_t)s->raw[(uint32_t)idx];
    return tlr_str_from_char_code((int32_t)u);
}

static inline TlrStrDesc *tlr_str_slice(TlrStrDesc *s, double st, int has_end, double en)
{
    int32_t len = (int32_t)s->len, k = tlr_clamp_rel(st, len),
            f = has_end ? tlr_clamp_rel(en, len) : len;
    if (f <= k)
        return &__tlr_empty_str;
    if (k == 0 && f == len)
        return s;
    return tlr_new_str_view(s->raw + (s->is_wide ? ((size_t)k << 1) : (size_t)k), (uint32_t)(f - k),
                            s->is_wide);
}

static inline TlrStrDesc *tlr_str_substring(TlrStrDesc *s, double st, int has_end, double en)
{
    int32_t len = (int32_t)s->len;
    int32_t k = (isnan(st) || st <= 0.0) ? 0 : (st >= (double)len ? len : (int32_t)trunc(st));
    int32_t f =
        !has_end ? len
                 : ((isnan(en) || en <= 0.0) ? 0 : (en >= (double)len ? len : (int32_t)trunc(en)));
    if (k > f) {
        int32_t t = k;
        k = f;
        f = t;
    }
    if (f <= k)
        return &__tlr_empty_str;
    if (k == 0 && f == len)
        return s;
    return tlr_new_str_view(s->raw + (s->is_wide ? ((size_t)k << 1) : (size_t)k), (uint32_t)(f - k),
                            s->is_wide);
}

static inline bool tlr_codeunits_eq_at(const TlrStrDesc *s, uint32_t off, const TlrStrDesc *sub)
{
    if (!s->is_wide && !sub->is_wide)
        return memcmp(s->raw + off, sub->raw, sub->len) == 0;
    for (uint32_t i = 0; i < sub->len; i++) {
        uint16_t a = s->is_wide ? ((const uint16_t *)s->raw)[off + i] : (uint16_t)s->raw[off + i];
        uint16_t b = sub->is_wide ? ((const uint16_t *)sub->raw)[i] : (uint16_t)sub->raw[i];
        if (a != b)
            return false;
    }
    return true;
}

static inline int32_t tlr_str_find(const TlrStrDesc *s, const TlrStrDesc *sub, int has_pos,
                                   double pos, int is_last)
{
    int32_t len = (int32_t)s->len, slen = (int32_t)sub->len;
    if (!is_last) {
        int32_t p = (!has_pos || isnan(pos) || pos <= 0.0)
                        ? 0
                        : (pos >= (double)len ? len : (int32_t)trunc(pos));
        if (slen == 0)
            return p;
        if (slen > len - p)
            return -1;
        if (!s->is_wide && !sub->is_wide) {
            const uint8_t *m = NULL;
            if (slen == 1) {
                m = (const uint8_t *)memchr(s->raw + p, sub->raw[0], (size_t)(len - p));
            } else {
                uint32_t lim = (uint32_t)(len - slen);
                for (uint32_t k = (uint32_t)p; k <= lim;) {
                    const uint8_t *h =
                        (const uint8_t *)memchr(s->raw + k, sub->raw[0], (size_t)(lim - k + 1u));
                    if (!h)
                        break;
                    if (memcmp(h + 1, sub->raw + 1, (size_t)(slen - 1)) == 0) {
                        m = h;
                        break;
                    }
                    k = (uint32_t)(h - s->raw) + 1u;
                }
            }
            return m ? (int32_t)(m - s->raw) : -1;
        }
        for (int32_t i = p; i <= len - slen; i++) {
            if (tlr_codeunits_eq_at(s, (uint32_t)i, sub))
                return i;
        }
        return -1;
    }
    int32_t p = (!has_pos || isnan(pos) || pos >= (double)len)
                    ? len
                    : (pos <= 0.0 ? 0 : (int32_t)trunc(pos));
    int32_t start = len - slen;
    if (p < start)
        start = p;
    if (start < 0)
        return -1;
    if (slen == 0)
        return start;
    for (int32_t i = start; i >= 0; i--) {
        if (tlr_codeunits_eq_at(s, (uint32_t)i, sub))
            return i;
    }
    return -1;
}

static inline int tlr_str_match_sub(const TlrStrDesc *s, const TlrStrDesc *sub, int has_pos,
                                    double pos, int mode)
{
    if (mode == 2)
        return tlr_str_find(s, sub, has_pos, pos, 0) >= 0 ? 1 : 0;
    int32_t len = (int32_t)s->len, slen = (int32_t)sub->len;
    if (mode == 0) {
        int32_t p = (!has_pos || isnan(pos) || pos <= 0.0)
                        ? 0
                        : (pos >= (double)len ? len : (int32_t)trunc(pos));
        return (p + slen <= len && tlr_codeunits_eq_at(s, (uint32_t)p, sub)) ? 1 : 0;
    }
    int32_t ep =
        !has_pos
            ? len
            : ((isnan(pos) || pos <= 0.0) ? 0 : (pos >= (double)len ? len : (int32_t)trunc(pos)));
    return (slen <= ep && tlr_codeunits_eq_at(s, (uint32_t)(ep - slen), sub)) ? 1 : 0;
}

static inline TlrStrDesc *tlr_str_concat(TlrStrDesc *a, TlrStrDesc *b)
{
    if (TLR_UNLIKELY(!a || !b))
        return NULL;
    if (TLR_UNLIKELY(a->is_wide == 0xFFu))
        a = &__tlr_undef_word_str;
    if (TLR_UNLIKELY(b->is_wide == 0xFFu))
        b = &__tlr_undef_word_str;
    if (a->len == 0u)
        return b;
    if (b->len == 0u)
        return a;
    uint64_t tot = (uint64_t)a->len + (uint64_t)b->len;
    if (TLR_UNLIKELY(tot > 0x3FFFFFFFULL))
        return NULL;
    if (TLR_LIKELY(!a->is_wide && !b->is_wide)) {
        if (a->raw + a->len == b->raw && b->raw + b->len == &__tlr_u8_arena[__tlr_u8_top])
            return tlr_new_str_view(a->raw, (uint32_t)tot, 0u);
        if (a->raw + a->len == &__tlr_u8_arena[__tlr_u8_top] &&
            __tlr_u8_top + b->len <= TLR_ARENA_BYTES) {
            memcpy(&__tlr_u8_arena[__tlr_u8_top], b->raw, b->len);
            __tlr_u8_top += b->len;
            return tlr_new_str_view(a->raw, (uint32_t)tot, 0u);
        }
        if (TLR_UNLIKELY(__tlr_u8_top + tot > TLR_ARENA_BYTES))
            return NULL;
        uint8_t *dst = &__tlr_u8_arena[__tlr_u8_top];
        memcpy(dst, a->raw, a->len);
        memcpy(dst + a->len, b->raw, b->len);
        __tlr_u8_top += (size_t)tot;
        return tlr_new_str_view(dst, (uint32_t)tot, 0u);
    }
    size_t al = (__tlr_u8_top + 1u) & ~(size_t)1u, nb = (size_t)tot << 1;
    if (TLR_UNLIKELY(al + nb > TLR_ARENA_BYTES))
        return NULL;
    uint16_t *dst = (uint16_t *)&__tlr_u8_arena[al];
    __tlr_u8_top = al + nb;
    for (uint32_t i = 0; i < a->len; i++)
        dst[i] = a->is_wide ? ((const uint16_t *)a->raw)[i] : (uint16_t)a->raw[i];
    for (uint32_t i = 0; i < b->len; i++)
        dst[a->len + i] = b->is_wide ? ((const uint16_t *)b->raw)[i] : (uint16_t)b->raw[i];
    return tlr_new_str_view((const uint8_t *)dst, (uint32_t)tot, 1u);
}

static inline TlrStrDesc *tlr_str_from_i32(int32_t v)
{
    if (v >= 0 && v <= 9)
        return &__tlr_ascii_chars[48 + v];
    uint8_t tmp[16];
    uint32_t pos = 16u;
    uint32_t u = (v < 0) ? (0u - (uint32_t)v) : (uint32_t)v;
    while (u > 0u) {
        tmp[--pos] = (uint8_t)(48u + (u % 10u));
        u /= 10u;
    }
    if (v < 0)
        tmp[--pos] = (uint8_t)'-';
    uint32_t len = 16u - pos;
    if (TLR_UNLIKELY(__tlr_u8_top + len > TLR_ARENA_BYTES))
        return NULL;
    uint8_t *dst = &__tlr_u8_arena[__tlr_u8_top];
    memcpy(dst, tmp + pos, len);
    __tlr_u8_top += len;
    return tlr_new_str_view(dst, len, 0u);
}

static inline TlrStrDesc *tlr_str_from_f64(JSContext *ctx, TlrFrameState *fs, double d);

static inline TlrStrDesc *tlr_bind_str_or_prim(JSContext *ctx, TlrFrameState *fs, JSValueConst v)
{
    int tag = JS_VALUE_GET_TAG(v);
    if (tag == JS_TAG_STRING || tag == TLR_TAG_STRING_ROPE)
        return tlr_bind_str(ctx, fs, v);
    if (tag == JS_TAG_INT)
        return tlr_str_from_i32(JS_VALUE_GET_INT(v));
    if (JS_TAG_IS_FLOAT64(tag))
        return tlr_str_from_f64(ctx, fs, JS_VALUE_GET_FLOAT64(v));
    if (tag == JS_TAG_BOOL)
        return JS_VALUE_GET_BOOL(v) ? &__tlr_true_str : &__tlr_false_str;
    if (tag == JS_TAG_NULL)
        return &__tlr_null_str;
    return NULL;
}

static inline TlrStrDesc *tlr_str_from_i32_radix(JSContext *ctx, int32_t v, int32_t radix)
{
    if (TLR_UNLIKELY(radix < 2 || radix > 36 ||
                     !JS_IsBool(JS_TalariaNumberToStringRadix(ctx, 0.0, 10, 1)) ||
                     !JS_VALUE_GET_BOOL(JS_TalariaNumberToStringRadix(ctx, 0.0, 10, 1))))
        return NULL;
    if (v >= 0 && v < radix) {
        uint8_t ch = (uint8_t)((v < 10) ? ('0' + v) : ('a' + (v - 10)));
        return &__tlr_ascii_chars[ch];
    }
    uint8_t tmp[40];
    int pos = 40;
    bool neg = (v < 0);
    uint32_t u = neg ? (0u - (uint32_t)v) : (uint32_t)v;
    uint32_t ur = (uint32_t)radix;
    while (u > 0u) {
        uint32_t rem = u % ur;
        u /= ur;
        tmp[--pos] = (uint8_t)((rem < 10u) ? ('0' + rem) : ('a' + (rem - 10u)));
    }
    if (neg)
        tmp[--pos] = (uint8_t)'-';
    uint32_t len = (uint32_t)(40 - pos);
    if (TLR_UNLIKELY(__tlr_u8_top + len > TLR_ARENA_BYTES))
        return NULL;
    uint8_t *dst = &__tlr_u8_arena[__tlr_u8_top];
    memcpy(dst, &tmp[pos], len);
    __tlr_u8_top += len;
    return tlr_new_str_view(dst, len, 0u);
}

static inline TlrStrDesc *tlr_str_from_f64_radix(JSContext *ctx, TlrFrameState *fs, double d,
                                                 int32_t radix)
{
    if (d >= -2147483648.0 && d <= 2147483647.0) {
        int32_t iv = (int32_t)d;
        if ((double)iv == d)
            return tlr_str_from_i32_radix(ctx, iv, radix);
    }
    JSValue sv = JS_TalariaNumberToStringRadix(ctx, d, (int)radix, 0);
    if (TLR_UNLIKELY(JS_VALUE_GET_TAG(sv) == JS_TAG_UNINITIALIZED || JS_IsBool(sv)))
        return NULL;
    if (TLR_UNLIKELY(JS_IsException(sv))) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return NULL;
    }
    if (TLR_UNLIKELY(!tlr_frame_keep_val(fs, sv))) {
        JS_FreeValue(ctx, sv);
        return NULL;
    }
    return tlr_bind_str(ctx, fs, sv);
}

static inline TlrStrDesc *tlr_str_from_f64(JSContext *ctx, TlrFrameState *fs, double d)
{
    if (d >= -2147483648.0 && d <= 2147483647.0) {
        int32_t iv = (int32_t)d;
        if ((double)iv == d)
            return tlr_str_from_i32(iv);
    }
    JSValue sv = JS_ToString(ctx, JS_NewFloat64(ctx, d));
    if (TLR_UNLIKELY(JS_IsException(sv))) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return NULL;
    }
    if (TLR_UNLIKELY(!tlr_frame_keep_val(fs, sv))) {
        JS_FreeValue(ctx, sv);
        return NULL;
    }
    return tlr_bind_str(ctx, fs, sv);
}

static inline bool tlr_alloc_rw_buf(TlrSeqDesc *s, uint32_t ilen)
{
    uint32_t cap = ilen + 512u;
    s->cap = cap;
    s->dirty_min = UINT32_MAX;
    s->dirty_max = 0u;
    if (__tlr_f64_top + cap <= TLR_ARENA_DOUBLES && __tlr_u8_top + cap <= TLR_ARENA_BYTES) {
        s->vals = &__tlr_f64_arena[__tlr_f64_top];
        __tlr_f64_top += cap;
        s->state = &__tlr_u8_arena[__tlr_u8_top];
        __tlr_u8_top += cap;
        if (ilen > 0u)
            memset(s->state, 0, ilen);
        s->heap_backed = false;
        return true;
    }
    s->vals = (double *)malloc(cap * sizeof(double));
    s->state = (uint8_t *)calloc(cap, 1);
    if (!s->vals || !s->state) {
        free(s->vals);
        free(s->state);
        s->vals = NULL;
        s->state = NULL;
        return false;
    }
    s->heap_backed = true;
    return true;
}

static TLR_NOINLINE bool tlr_grow_rw_buf(TlrSeqDesc *s, uint32_t min_idx)
{
    if (TLR_UNLIKELY(min_idx >= (16u << 20)))
        return false;
    uint32_t ncap = s->cap ? s->cap * 2u : 1024u;
    while (ncap <= min_idx)
        ncap *= 2u;
    uint32_t extra = ncap - s->cap;
    if (!s->heap_backed && s->vals + s->cap == &__tlr_f64_arena[__tlr_f64_top] &&
        s->state + s->cap == &__tlr_u8_arena[__tlr_u8_top] &&
        __tlr_f64_top + extra <= TLR_ARENA_DOUBLES && __tlr_u8_top + extra <= TLR_ARENA_BYTES) {
        __tlr_f64_top += extra;
        __tlr_u8_top += extra;
        s->cap = ncap;
        return true;
    }
    if (s->heap_backed) {
        double *nv = (double *)realloc(s->vals, (size_t)ncap * sizeof(double));
        if (!nv)
            return false;
        s->vals = nv;
        uint8_t *ns = (uint8_t *)realloc(s->state, (size_t)ncap);
        if (!ns)
            return false;
        memset(ns + s->cap, 0, extra);
        s->state = ns;
        s->cap = ncap;
        return true;
    }
    double *nv = (double *)malloc((size_t)ncap * sizeof(double));
    uint8_t *ns = (uint8_t *)calloc(ncap, 1);
    if (!nv || !ns) {
        free(nv);
        free(ns);
        return false;
    }
    if (s->cur_len > 0u) {
        memcpy(nv, s->vals, (size_t)s->cur_len * sizeof(double));
        memcpy(ns, s->state, (size_t)s->cur_len);
    }
    s->vals = nv;
    s->state = ns;
    s->cap = ncap;
    s->heap_backed = true;
    return true;
}

static inline bool tlr_shape_has_tagged_int_atom(const uint8_t *sh)
{
    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
    const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
    for (uint32_t k = 0; k < pcnt; k++) {
        JSAtom at = *(const JSAtom *)(sp_base + ((size_t)k << 3) + 4);
        if ((at & 0x80000000u) != 0u)
            return true;
    }
    return false;
}

static inline bool tlr_array_proto_no_indices(TbcRtRegistry *reg)
{
    if (TLR_UNLIKELY(!reg || !reg->arr_proto_ptr))
        return false;
    const uint8_t *ap = (const uint8_t *)reg->arr_proto_ptr;
    if (TLR_UNLIKELY((ap[QJS_ABI_OFF_JSObject_flags] & 0x10u) != 0u &&
                     *(const uint32_t *)(ap + QJS_ABI_OFF_JSObject_u_array_count) != 0u))
        return false;
    const uint8_t *ash = *(const uint8_t *const *)(ap + QJS_ABI_OFF_JSObject_shape);
    const uint8_t *op = *(const uint8_t *const *)(ash + QJS_ABI_OFF_JSShape_proto);
    if (TLR_UNLIKELY(!op || (op[QJS_ABI_OFF_JSObject_flags] & 0x08u) != 0u))
        return false;
    const uint8_t *osh = *(const uint8_t *const *)(op + QJS_ABI_OFF_JSObject_shape);
    if (TLR_UNLIKELY(*(const void *const *)(osh + QJS_ABI_OFF_JSShape_proto) != NULL))
        return false;
    if (TLR_LIKELY(ash == reg->clean_ap_shape && osh == reg->clean_op_shape))
        return true;
    if (TLR_UNLIKELY(tlr_shape_has_tagged_int_atom(ash) || tlr_shape_has_tagged_int_atom(osh)))
        return false;
    reg->clean_ap_shape = ash;
    reg->clean_op_shape = osh;
    return true;
}

static inline bool tlr_arr_proto_join_intact(TbcRtRegistry *reg)
{
    if (TLR_UNLIKELY(!reg || !reg->arr_proto_ptr || !reg->arr_join_ptr ||
                     reg->arr_join_atom == JS_ATOM_NULL))
        return false;
    const uint8_t *p = (const uint8_t *)reg->arr_proto_ptr;
    const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);
    if (TLR_UNLIKELY(sh != reg->arr_proto_shape))
        return false;
    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
    const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
    TlrPropIC *ic = &reg->arr_join_ic;
    if (TLR_LIKELY(ic->shape == sh && ic->slot < pcnt)) {
        const uint8_t *sp = sp_base + ((size_t)ic->slot << 3);
        if (TLR_LIKELY(*(const JSAtom *)(sp + 4) == reg->arr_join_atom &&
                       ((*(const uint32_t *)sp >> 26) & 0x30u) == 0u)) {
            JSValue pv = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[ic->slot];
            return JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_PTR(pv) == reg->arr_join_ptr;
        }
    }
    for (uint32_t k = 0; k < pcnt; k++) {
        const uint8_t *sp = sp_base + ((size_t)k << 3);
        if (*(const JSAtom *)(sp + 4) == reg->arr_join_atom) {
            if (((*(const uint32_t *)sp >> 26) & 0x30u) == 0u) {
                ic->shape = sh;
                ic->slot = k;
                JSValue pv = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[k];
                return JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT &&
                       JS_VALUE_GET_PTR(pv) == reg->arr_join_ptr;
            }
            return false;
        }
    }
    return false;
}

static TLR_ALWAYS_INLINE bool tlr_join_peek_elem(const TlrSeqDesc *s, uint32_t u, JSValue *out_jv,
                                                 bool *out_is_f64, double *out_f64)
{
    *out_is_f64 = false;
    if (s->kind == TLR_SEQ_FASTARRAY_RO || s->kind == TLR_SEQ_FASTARRAY_DIRECT ||
        s->kind == TLR_SEQ_LOCAL_ARR) {
        if (TLR_UNLIKELY(!s->js_vals))
            return false;
        *out_jv = s->js_vals[u];
        return true;
    }
    if (s->kind == TLR_SEQ_FASTARRAY_JSVAL) {
        *out_jv = (u < s->init_len) ? s->js_vals[u] : s->jstage[u - s->init_len];
        return true;
    }
    if (s->kind == TLR_SEQ_NEW_ARR) {
        JSValue sv = (u < s->jstage_cap && s->jstage) ? s->jstage[u] : JS_UNINITIALIZED;
        *out_jv = (JS_VALUE_GET_TAG(sv) == JS_TAG_UNINITIALIZED) ? JS_UNDEFINED : sv;
        return true;
    }
    if (s->kind == TLR_SEQ_FASTARRAY_RW) {
        if (!s->state || s->state[u] == 0u) {
            *out_jv = JS_UNDEFINED;
            return true;
        }
        *out_is_f64 = true;
        *out_f64 = s->vals[u];
        return true;
    }
    return false;
}

static TlrStrDesc *tlr_str_join_seq(JSContext *ctx, TlrFrameState *fs, TbcRtRegistry *reg,
                                    TlrSeqDesc *s, TlrStrDesc *sep)
{
    if (TLR_UNLIKELY(!s || !sep || ((sep->is_wide & 0x80u) != 0u) ||
                     !tlr_arr_proto_join_intact(reg) || !tlr_array_proto_no_indices(reg)))
        return NULL;
    if (s->kind != TLR_SEQ_LOCAL_ARR && s->kind != TLR_SEQ_NEW_ARR &&
        s->kind != TLR_SEQ_FASTARRAY_RO && s->kind != TLR_SEQ_FASTARRAY_DIRECT &&
        s->kind != TLR_SEQ_FASTARRAY_JSVAL && s->kind != TLR_SEQ_FASTARRAY_RW)
        return NULL;
    if (s->kind != TLR_SEQ_LOCAL_ARR && s->kind != TLR_SEQ_NEW_ARR && JS_IsObject(s->obj)) {
        const uint8_t *ap = (const uint8_t *)JS_VALUE_GET_PTR(s->obj);
        const uint8_t *ash = *(const uint8_t *const *)(ap + QJS_ABI_OFF_JSObject_shape);
        int pcnt = *(const int *)(ash + QJS_ABI_OFF_JSShape_prop_count);
        const void *aproto = *(const void *const *)(ash + QJS_ABI_OFF_JSShape_proto);
        if (TLR_UNLIKELY(pcnt != 1 || aproto != reg->arr_proto_ptr))
            return NULL;
    }
    uint32_t n = s->cur_len;
    if (n == 0u)
        return tlr_new_str_view((const uint8_t *)"", 0u, 0u);
    if (n == 1u) {
        JSValue v0 = JS_UNDEFINED;
        bool is_f0 = false;
        double f0 = 0.0;
        if (TLR_UNLIKELY(!tlr_join_peek_elem(s, 0u, &v0, &is_f0, &f0)))
            return NULL;
        if (is_f0)
            return tlr_str_from_f64(ctx, fs, f0);
        int t0 = JS_VALUE_GET_TAG(v0);
        if (t0 == JS_TAG_UNDEFINED || t0 == JS_TAG_NULL || t0 == JS_TAG_UNINITIALIZED)
            return tlr_new_str_view((const uint8_t *)"", 0u, 0u);
        return tlr_bind_str_or_prim(ctx, fs, v0);
    }
    TlrStrDesc *stack_parts[64];
    TlrStrDesc **parts =
        (n <= 64u) ? stack_parts : (TlrStrDesc **)malloc((size_t)n * sizeof(*parts));
    if (TLR_UNLIKELY(!parts))
        return NULL;
    uint64_t tot = (uint64_t)(n - 1u) * (uint64_t)sep->len;
    uint8_t any_wide = sep->is_wide ? 1u : 0u;
    for (uint32_t i = 0; i < n; i++) {
        JSValue vi = JS_UNDEFINED;
        bool is_fi = false;
        double fi = 0.0;
        if (TLR_UNLIKELY(!tlr_join_peek_elem(s, i, &vi, &is_fi, &fi))) {
            if (parts != stack_parts)
                free(parts);
            return NULL;
        }
        TlrStrDesc *pi = NULL;
        if (is_fi) {
            pi = tlr_str_from_f64(ctx, fs, fi);
        } else {
            int ti = JS_VALUE_GET_TAG(vi);
            if (ti == JS_TAG_UNDEFINED || ti == JS_TAG_NULL || ti == JS_TAG_UNINITIALIZED) {
                parts[i] = NULL;
                continue;
            }
            pi = tlr_bind_str_or_prim(ctx, fs, vi);
        }
        if (TLR_UNLIKELY(!pi || ((pi->is_wide & 0x80u) != 0u))) {
            if (parts != stack_parts)
                free(parts);
            return NULL;
        }
        parts[i] = pi;
        tot += pi->len;
        if (pi->is_wide)
            any_wide = 1u;
    }
    if (TLR_UNLIKELY(tot > 0x3FFFFFFFULL)) {
        if (parts != stack_parts)
            free(parts);
        return NULL;
    }
    if (tot == 0u) {
        if (parts != stack_parts)
            free(parts);
        return tlr_new_str_view((const uint8_t *)"", 0u, 0u);
    }
    if (!any_wide && __tlr_u8_top + (size_t)tot <= TLR_ARENA_BYTES) {
        uint8_t *dst = &__tlr_u8_arena[__tlr_u8_top];
        __tlr_u8_top += (size_t)tot;
        size_t off = 0;
        for (uint32_t i = 0; i < n; i++) {
            if (i > 0u && sep->len > 0u) {
                memcpy(dst + off, sep->raw, sep->len);
                off += sep->len;
            }
            TlrStrDesc *pi = parts[i];
            if (pi && pi->len > 0u) {
                memcpy(dst + off, pi->raw, pi->len);
                off += pi->len;
            }
        }
        if (parts != stack_parts)
            free(parts);
        return tlr_new_str_view(dst, (uint32_t)tot, 0u);
    }
    if (!any_wide) {
        uint8_t *hbuf = (uint8_t *)malloc((size_t)tot);
        if (TLR_UNLIKELY(!hbuf)) {
            if (parts != stack_parts)
                free(parts);
            return NULL;
        }
        size_t off = 0;
        for (uint32_t i = 0; i < n; i++) {
            if (i > 0u && sep->len > 0u) {
                memcpy(hbuf + off, sep->raw, sep->len);
                off += sep->len;
            }
            TlrStrDesc *pi = parts[i];
            if (pi && pi->len > 0u) {
                memcpy(hbuf + off, pi->raw, pi->len);
                off += pi->len;
            }
        }
        if (parts != stack_parts)
            free(parts);
        JSValue jv = JS_NewStringLen(ctx, (const char *)hbuf, (size_t)tot);
        free(hbuf);
        if (TLR_UNLIKELY(JS_IsException(jv))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return NULL;
        }
        if (TLR_UNLIKELY(!tlr_frame_keep_val(fs, jv))) {
            JS_FreeValue(ctx, jv);
            return NULL;
        }
        return tlr_bind_str(ctx, fs, jv);
    }
    size_t al = (__tlr_u8_top + 1u) & ~(size_t)1u, nb = (size_t)tot << 1;
    if (TLR_UNLIKELY(al + nb > TLR_ARENA_BYTES)) {
        if (parts != stack_parts)
            free(parts);
        return NULL;
    }
    uint16_t *wdst = (uint16_t *)&__tlr_u8_arena[al];
    __tlr_u8_top = al + nb;
    size_t woff = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (i > 0u && sep->len > 0u) {
            for (uint32_t k = 0; k < sep->len; k++)
                wdst[woff++] =
                    sep->is_wide ? ((const uint16_t *)sep->raw)[k] : (uint16_t)sep->raw[k];
        }
        TlrStrDesc *pi = parts[i];
        if (pi && pi->len > 0u) {
            for (uint32_t k = 0; k < pi->len; k++)
                wdst[woff++] = pi->is_wide ? ((const uint16_t *)pi->raw)[k] : (uint16_t)pi->raw[k];
        }
    }
    if (parts != stack_parts)
        free(parts);
    return tlr_new_str_view((const uint8_t *)wdst, (uint32_t)tot, 1u);
}

static inline bool tlr_arr_proto_push_intact(TbcRtRegistry *reg)
{
    if (TLR_UNLIKELY(!reg->arr_proto_ptr || !reg->arr_push_ptr ||
                     reg->arr_push_atom == JS_ATOM_NULL))
        return false;
    const uint8_t *p = (const uint8_t *)reg->arr_proto_ptr;
    const uint8_t *sh = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);
    if (TLR_UNLIKELY(sh != reg->arr_proto_shape))
        return false;
    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
    const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
    TlrPropIC *ic = &reg->arr_push_ic;
    if (TLR_LIKELY(ic->shape == sh && ic->slot < pcnt)) {
        const uint8_t *sp = sp_base + ((size_t)ic->slot << 3);
        if (TLR_LIKELY(*(const JSAtom *)(sp + 4) == reg->arr_push_atom &&
                       ((*(const uint32_t *)sp >> 26) & 0x30u) == 0u)) {
            JSValue pv = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[ic->slot];
            return JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT &&
                   JS_VALUE_GET_PTR(pv) == reg->arr_push_ptr;
        }
    }
    for (uint32_t k = 0; k < pcnt; k++) {
        const uint8_t *sp = sp_base + ((size_t)k << 3);
        if (*(const JSAtom *)(sp + 4) == reg->arr_push_atom) {
            if (((*(const uint32_t *)sp >> 26) & 0x30u) == 0u) {
                ic->shape = sh;
                ic->slot = k;
                JSValue pv = (*(const JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop))[k];
                return JS_VALUE_GET_TAG(pv) == JS_TAG_OBJECT &&
                       JS_VALUE_GET_PTR(pv) == reg->arr_push_ptr;
            }
            return false;
        }
    }
    return false;
}

static inline bool tlr_attach_ta_snapshot(TlrSeqDesc *s, uint16_t cid, uint32_t cnt)
{
    uint32_t esz = (cid == TLR_CLS_FLOAT64_ARRAY) ? 8u
                   : (cid == TLR_CLS_FLOAT32_ARRAY || cid == TLR_CLS_INT32_ARRAY ||
                      cid == TLR_CLS_UINT32_ARRAY)
                       ? 4u
                   : (cid == TLR_CLS_INT16_ARRAY || cid == TLR_CLS_UINT16_ARRAY) ? 2u
                                                                                 : 1u;
    size_t nbytes = (size_t)cnt * (size_t)esz;
    if (nbytes == 0u || !s->raw_ptr)
        return true;
    if (TLR_UNLIKELY(nbytes > (4u << 20)))
        return false;
    s->ta_snap_bytes = (uint32_t)nbytes;
    if (__tlr_u8_top + nbytes <= TLR_ARENA_BYTES) {
        s->ta_snap = &__tlr_u8_arena[__tlr_u8_top];
        __tlr_u8_top += nbytes;
        s->ta_snap_heap = false;
    } else {
        s->ta_snap = (uint8_t *)malloc(nbytes);
        if (!s->ta_snap)
            return false;
        s->ta_snap_heap = true;
    }
    memcpy(s->ta_snap, s->raw_ptr, nbytes);
    return true;
}

static inline bool tlr_init_jsval_rw_seq(TlrSeqDesc *s, uint32_t cnt)
{
    if (cnt <= 256u)
        s->saved_bits[0] = s->saved_bits[1] = s->saved_bits[2] = s->saved_bits[3] = 0ULL;
    s->state = NULL;
    s->direct_cap = TLR_DIRECT_CAP_UNPROBED;
    s->jstage = NULL;
    s->jstage_cap = 0u;
    s->kind = TLR_SEQ_FASTARRAY_JSVAL;
    return true;
}

static TlrSeqDesc *tlr_bind_seq(JSContext *ctx, TlrFrameState *fs, JSValueConst v, int is_ro,
                                int req_std_iter, int needs_ta_snap, int is_boxed_elem)
{
    int vtag = JS_VALUE_GET_TAG(v);
    if (vtag != JS_TAG_OBJECT) {
        if (is_ro && !req_std_iter && !is_boxed_elem &&
            (vtag == JS_TAG_STRING || vtag == TLR_TAG_STRING_ROPE)) {
            TlrStrDesc *sd = tlr_bind_str(ctx, fs, v);
            if (TLR_UNLIKELY(!sd || __tlr_roseq_top >= TLR_ROSEQ_ARENA_CAP))
                return NULL;
            TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++];
            rs->kind = TLR_SEQ_STRING;
            rs->raw_ptr = (void *)sd;
            rs->js_vals = NULL;
            rs->obj = sd->obj;
            rs->obj_identity = JS_IsUndefined(sd->obj) ? (void *)sd : JS_VALUE_GET_PTR(sd->obj);
            rs->init_len = rs->cur_len = rs->cap = sd->len;
            rs->ta_snap = NULL;
            rs->jstage = NULL;
            rs->jstage_cap = 0u;
            rs->heap_backed = false;
            return rs;
        }
        return NULL;
    }
    void *ident = JS_VALUE_GET_PTR(v);
    const uint8_t *p = (const uint8_t *)ident;
    if (req_std_iter) {
        if (TLR_UNLIKELY((!__tlr_ts->cur_rt || __tlr_ts->cur_rt->ctx != ctx) &&
                         !tbc_ensure_ctx_reg(ctx, NULL)))
            return NULL;
        if (TLR_UNLIKELY(!JS_TalariaDefaultArrayIterOk(ctx)))
            return NULL;
        uint16_t cid0 = *(const uint16_t *)(p + QJS_ABI_OFF_JSObject_class_id);
        const uint8_t *sh0 = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_shape);
        const void *proto0 = *(const void *const *)(sh0 + QJS_ABI_OFF_JSShape_proto);
        int pcnt0 = *(const int *)(sh0 + QJS_ABI_OFF_JSShape_prop_count);
        if (cid0 == TLR_CLS_ARRAY) {
            if (TLR_UNLIKELY(!(p[QJS_ABI_OFF_JSObject_flags] & 0x10u) || pcnt0 != 1 ||
                             proto0 != __tlr_ts->cur_rt->arr_proto_ptr ||
                             !tlr_arr_proto_push_intact(__tlr_ts->cur_rt) ||
                             !JS_TalariaDefaultArrayIterOk(ctx)))
                return NULL;
        } else if (cid0 >= TLR_CLS_UINT8C_ARRAY && cid0 <= TLR_CLS_FLOAT64_ARRAY) {
            if (TLR_UNLIKELY(!proto0 || pcnt0 != 0))
                return NULL;
            const uint8_t *p_sh =
                *(const uint8_t *const *)((const uint8_t *)proto0 + QJS_ABI_OFF_JSObject_shape);
            const void *ta_bp = *(const void *const *)(p_sh + QJS_ABI_OFF_JSShape_proto);
            if (TLR_UNLIKELY(!ta_bp || *(const void *const *)((const uint8_t *)ta_bp +
                                                              QJS_ABI_OFF_JSObject_shape) !=
                                           __tlr_ts->cur_rt->ta_proto_shape))
                return NULL;
        } else {
            return NULL;
        }
    }
    for (size_t ri = fs->saved_roseq_top; ri < fs->local_arr_roseq_end; ri++) {
        if (__tlr_roseq_arena[ri].obj_identity == ident &&
            __tlr_roseq_arena[ri].kind == TLR_SEQ_LOCAL_ARR)
            return &__tlr_roseq_arena[ri];
    }
    for (int i = 0; i < fs->seq_count; i++) {
        TlrSeqDesc *es = tlr_frame_seq_at(fs, i);
        if (es->obj_identity == ident) {
            if (!is_ro && es->kind == TLR_SEQ_FASTARRAY_RO) {
                if (is_boxed_elem) {
                    if (TLR_UNLIKELY((p[QJS_ABI_OFF_JSObject_flags] & 0x12u) != 0x12u ||
                                     !tlr_init_jsval_rw_seq(es, es->init_len)))
                        return NULL;
                    fs->has_rw_jsarray = true;
                } else if (es->init_len > 256u) {
                    es->direct_cap = TLR_DIRECT_CAP_UNPROBED;
                    es->init_prop0_len = (int32_t)es->init_len;
                    if (!tlr_alloc_rw_buf(es, es->init_len))
                        return NULL;
                    fs->has_rw_jsarray = true;
                    es->kind = TLR_SEQ_FASTARRAY_RW;
                } else {
                    es->saved_bits[0] = es->saved_bits[1] = es->saved_bits[2] = es->saved_bits[3] =
                        0ULL;
                    es->direct_cap = TLR_DIRECT_CAP_UNPROBED;
                    es->init_prop0_len = (int32_t)es->init_len;
                    es->kind = TLR_SEQ_FASTARRAY_DIRECT;
                }
            }
            if (!is_ro && needs_ta_snap && es->kind < TLR_SEQ_FASTARRAY_RO && !es->ta_snap &&
                !tlr_attach_ta_snapshot(es, (uint16_t)es->kind, es->init_len))
                return NULL;
            return es;
        }
    }
    uint16_t cid = *(const uint16_t *)(p + QJS_ABI_OFF_JSObject_class_id);
    if ((cid >= TLR_CLS_UINT8C_ARRAY && cid <= TLR_CLS_UINT32_ARRAY) ||
        cid == TLR_CLS_FLOAT32_ARRAY || cid == TLR_CLS_FLOAT64_ARRAY) {
        const uint8_t *ta = *(const uint8_t *const *)(p + QJS_ABI_OFF_JSObject_u_typed_array);
        if (ta) {
            const uint8_t *abo = *(const uint8_t *const *)(ta + QJS_ABI_OFF_JSTypedArray_buffer);
            if (abo) {
                const uint8_t *ab =
                    *(const uint8_t *const *)(abo + QJS_ABI_OFF_JSObject_u_array_buffer);
                if (TLR_UNLIKELY(ab && (ab[QJS_ABI_OFF_JSArrayBuffer_immutable - 1] ||
                                        (!is_ro && ab[QJS_ABI_OFF_JSArrayBuffer_immutable]))))
                    return NULL;
            }
        }
        uint32_t cnt = *(const uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count);
        void *raw = *(void *const *)(p + QJS_ABI_OFF_JSObject_u_array_u);
        if (is_ro && __tlr_roseq_top < TLR_ROSEQ_ARENA_CAP) {
            TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++];
            rs->kind = cid;
            rs->raw_ptr = raw;
            rs->js_vals = NULL;
            rs->obj = v;
            rs->obj_identity = ident;
            rs->init_len = rs->cur_len = rs->cap = cnt;
            rs->ta_snap = NULL;
            rs->jstage = NULL;
            rs->jstage_cap = 0u;
            rs->heap_backed = false;
            return rs;
        }
        TlrSeqDesc *s = tlr_frame_alloc_seq(fs);
        if (TLR_UNLIKELY(!s))
            return NULL;
        s->kind = cid;
        s->raw_ptr = raw;
        s->js_vals = NULL;
        s->obj = v;
        s->obj_identity = ident;
        s->init_len = s->cur_len = s->cap = cnt;
        s->dirty_min = UINT32_MAX;
        s->dirty_max = 0u;
        s->vals = NULL;
        s->state = NULL;
        s->ta_snap = NULL;
        s->ta_snap_bytes = 0u;
        s->jstage = NULL;
        s->jstage_cap = 0u;
        s->heap_backed = false;
        s->ta_snap_heap = false;
        if (!is_ro && needs_ta_snap && !tlr_attach_ta_snapshot(s, cid, cnt)) {
            fs->seq_count--;
            return NULL;
        }
        return s;
    }
    JSValue *arr_props0 =
        (cid == TLR_CLS_ARRAY) ? *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_prop) : NULL;
    uint32_t fast_cnt = (cid == TLR_CLS_ARRAY && (p[QJS_ABI_OFF_JSObject_flags] & 0x10u))
                            ? *(const uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count)
                            : 0u;
    bool is_dense_fast = (cid == TLR_CLS_ARRAY && (p[QJS_ABI_OFF_JSObject_flags] & 0x10u) &&
                          arr_props0 && JS_VALUE_GET_TAG(arr_props0[0]) == JS_TAG_INT &&
                          (uint32_t)JS_VALUE_GET_INT(arr_props0[0]) == fast_cnt);
    if (is_dense_fast) {
        uint32_t cnt = fast_cnt;
        if (TLR_UNLIKELY(cnt > 262144u))
            return NULL;
        JSValue *jvals = *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_u_array_u_values);
        if (is_ro && __tlr_roseq_top < TLR_ROSEQ_ARENA_CAP) {
            TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++];
            rs->kind = TLR_SEQ_FASTARRAY_RO;
            rs->raw_ptr = NULL;
            rs->js_vals = jvals;
            rs->obj = v;
            rs->obj_identity = ident;
            rs->init_len = rs->cur_len = rs->cap = cnt;
            rs->ta_snap = NULL;
            rs->jstage = NULL;
            rs->jstage_cap = 0u;
            rs->heap_backed = false;
            return rs;
        }
        TlrSeqDesc *s = tlr_frame_alloc_seq(fs);
        if (TLR_UNLIKELY(!s))
            return NULL;
        s->raw_ptr = NULL;
        s->js_vals = jvals;
        s->obj = v;
        s->obj_identity = ident;
        s->init_len = s->cur_len = s->cap = cnt;
        s->dirty_min = UINT32_MAX;
        s->dirty_max = 0u;
        s->vals = NULL;
        s->state = NULL;
        s->ta_snap = NULL;
        s->ta_snap_bytes = 0u;
        s->jstage = NULL;
        s->jstage_cap = 0u;
        s->heap_backed = false;
        s->ta_snap_heap = false;
        if (is_ro) {
            s->kind = TLR_SEQ_FASTARRAY_RO;
            return s;
        }
        if (is_boxed_elem) {
            if (TLR_UNLIKELY((p[QJS_ABI_OFF_JSObject_flags] & 0x12u) != 0x12u ||
                             !tlr_init_jsval_rw_seq(s, cnt))) {
                fs->seq_count--;
                return NULL;
            }
            fs->has_rw_jsarray = true;
            return s;
        }
        if (cnt > 256u) {
            s->direct_cap = TLR_DIRECT_CAP_UNPROBED;
            s->init_prop0_len = (int32_t)cnt;
            if (!tlr_alloc_rw_buf(s, cnt)) {
                fs->seq_count--;
                return NULL;
            }
            fs->has_rw_jsarray = true;
            s->kind = TLR_SEQ_FASTARRAY_RW;
            return s;
        }
        s->saved_bits[0] = s->saved_bits[1] = s->saved_bits[2] = s->saved_bits[3] = 0ULL;
        s->direct_cap = TLR_DIRECT_CAP_UNPROBED;
        s->init_prop0_len = (int32_t)cnt;
        s->kind = TLR_SEQ_FASTARRAY_DIRECT;
        return s;
    }
    if (is_ro && !req_std_iter && __tlr_roseq_top < TLR_ROSEQ_ARENA_CAP && JS_IsArray(v) &&
        ((__tlr_ts->cur_rt && __tlr_ts->cur_rt->ctx == ctx) || tbc_ensure_ctx_reg(ctx, NULL)) &&
        tlr_array_proto_no_indices(__tlr_ts->cur_rt)) {
        JSValue lv = JS_GetProperty(ctx, v, __tlr_ts->cur_len_atom);
        if (TLR_UNLIKELY(JS_IsException(lv))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return NULL;
        }
        int32_t ilen = 0;
        bool lok = tlr_try_unbox_i32(lv, &ilen);
        JS_FreeValue(ctx, lv);
        if (TLR_UNLIKELY(!lok || ilen < 0 || ilen > 262144))
            return NULL;
        TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++];
        memset(rs, 0, sizeof(*rs));
        rs->kind = TLR_SEQ_SLOWARRAY_RO;
        rs->obj = v;
        rs->obj_identity = ident;
        rs->init_len = rs->cur_len = rs->cap = (uint32_t)ilen;
        return rs;
    }
    if (TLR_UNLIKELY(!JS_IsArray(v)))
        return NULL;
    if (is_boxed_elem) {
        JSValue blv = JS_GetProperty(ctx, v, __tlr_ts->cur_len_atom);
        if (TLR_UNLIKELY(JS_IsException(blv))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return NULL;
        }
        int32_t bilen = 0;
        bool blok = tlr_try_unbox_i32(blv, &bilen);
        JS_FreeValue(ctx, blv);
        if (TLR_UNLIKELY(!blok || bilen < 0 || bilen > 4096))
            return NULL;
        uint32_t bcap = (uint32_t)bilen > 0u ? (uint32_t)bilen : 4u;
        JSValue *nj = (JSValue *)malloc((size_t)bcap * sizeof(JSValue));
        uint8_t *nst = (uint8_t *)calloc(bcap, 1);
        if (!nj || !nst) {
            free(nj);
            free(nst);
            return NULL;
        }
        TlrSeqDesc *bs = tlr_frame_alloc_seq(fs);
        if (TLR_UNLIKELY(!bs)) {
            free(nj);
            free(nst);
            return NULL;
        }
        for (uint32_t k = 0; k < bcap; k++)
            nj[k] = JS_UNINITIALIZED;
        memset(bs, 0, sizeof(*bs));
        bs->kind = TLR_SEQ_SLOWARRAY_JSVAL;
        bs->obj = v;
        bs->obj_identity = ident;
        bs->init_len = bs->cur_len = (uint32_t)bilen;
        bs->cap = bcap;
        bs->dirty_min = UINT32_MAX;
        bs->jstage = nj;
        bs->jstage_cap = bcap;
        bs->state = nst;
        bs->heap_backed = true;
        fs->has_rw_jsarray = true;
        return bs;
    }
    JSValue lv = JS_GetProperty(ctx, v, __tlr_ts->cur_len_atom);
    if (TLR_UNLIKELY(JS_IsException(lv))) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return NULL;
    }
    int32_t ilen = 0;
    bool lok = tlr_try_unbox_i32(lv, &ilen);
    JS_FreeValue(ctx, lv);
    if (TLR_UNLIKELY(!lok || ilen < 0 || ilen > 262144))
        return NULL;
    TlrSeqDesc *s = tlr_frame_alloc_seq(fs);
    if (TLR_UNLIKELY(!s))
        return NULL;
    s->raw_ptr = NULL;
    s->js_vals = NULL;
    s->obj = v;
    s->obj_identity = ident;
    s->init_len = s->cur_len = (uint32_t)ilen;
    s->ta_snap = NULL;
    s->ta_snap_bytes = 0u;
    s->jstage = NULL;
    s->jstage_cap = 0u;
    s->ta_snap_heap = false;
    if (!tlr_alloc_rw_buf(s, (uint32_t)ilen)) {
        fs->seq_count--;
        return NULL;
    }
    fs->has_rw_jsarray = true;
    s->kind = TLR_SEQ_SLOWARRAY_RW;
    return s;
}

static TLR_ALWAYS_INLINE bool tlr_seq_peek_jsval(const TlrSeqDesc *s, uint32_t u, JSValue *out)
{
    if (s->kind == TLR_SEQ_FASTARRAY_RO || s->kind == TLR_SEQ_FASTARRAY_DIRECT ||
        s->kind == TLR_SEQ_LOCAL_ARR) {
        *out = s->js_vals[u];
        return true;
    }
    if (s->kind == TLR_SEQ_FASTARRAY_JSVAL) {
        *out = (u < s->init_len) ? s->js_vals[u] : s->jstage[u - s->init_len];
        return true;
    }
    if (s->kind == TLR_SEQ_NEW_ARR) {
        JSValue sv = (u < s->jstage_cap) ? s->jstage[u] : JS_UNINITIALIZED;
        *out = (JS_VALUE_GET_TAG(sv) == JS_TAG_UNINITIALIZED) ? JS_UNDEFINED : sv;
        return true;
    }
    return false;
}

static TLR_NOINLINE bool tlr_grow_jstage(TlrSeqDesc *s, uint32_t min_ex)
{
    if (TLR_UNLIKELY(min_ex >= (16u << 20)))
        return false;
    uint32_t ncap = s->jstage_cap ? s->jstage_cap * 2u : 64u;
    while (ncap <= min_ex)
        ncap *= 2u;
    JSValue *nj = (JSValue *)realloc(s->jstage, (size_t)ncap * sizeof(JSValue));
    if (!nj)
        return false;
    for (uint32_t i = s->jstage_cap; i < ncap; i++)
        nj[i] = JS_UNDEFINED;
    s->jstage = nj;
    s->jstage_cap = ncap;
    return true;
}

static TLR_ALWAYS_INLINE bool tlr_seq_get_obj(JSContext *ctx, TlrFrameState *fs,
                                              const TlrSeqDesc *s, int32_t idx, JSValue *out)
{
    if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->cur_len))
        return false;
    JSValue jv;
    if (TLR_LIKELY(tlr_seq_peek_jsval(s, (uint32_t)idx, &jv))) {
        if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(jv))))
            return false;
        *out = jv;
        return true;
    }
    if (s->kind == TLR_SEQ_SLOWARRAY_JSVAL) {
        uint32_t u = (uint32_t)idx;
        if (u < s->jstage_cap && s->state[u] != 0u) {
            jv = s->jstage[u];
        } else {
            jv = JS_GetPropertyUint32(ctx, s->obj, u);
            if (TLR_UNLIKELY(JS_IsException(jv))) {
                JS_FreeValue(ctx, JS_GetException(ctx));
                return false;
            }
            if (u < s->jstage_cap) {
                TlrSeqDesc *ms = (TlrSeqDesc *)s;
                ms->jstage[u] = jv;
                ms->state[u] = 2u;
            } else if (JS_VALUE_HAS_REF_COUNT(jv) && TLR_UNLIKELY(!tlr_frame_keep_val(fs, jv))) {
                JS_FreeValue(ctx, jv);
                return false;
            }
        }
        if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(jv))))
            return false;
        *out = jv;
        return true;
    }
    if (s->kind == TLR_SEQ_SLOWARRAY_RO) {
        jv = JS_GetPropertyUint32(ctx, s->obj, (uint32_t)idx);
        if (TLR_UNLIKELY(JS_IsException(jv))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return false;
        }
        if (JS_VALUE_HAS_REF_COUNT(jv) && TLR_UNLIKELY(!tlr_frame_keep_val(fs, jv))) {
            JS_FreeValue(ctx, jv);
            return false;
        }
        if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(jv))))
            return false;
        *out = jv;
        return true;
    }
    return false;
}

static inline bool tlr_seq_get_str(JSContext *ctx, TlrFrameState *fs, const TlrSeqDesc *s,
                                   int32_t idx, TlrStrDesc **out)
{
    if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->cur_len))
        return false;
    if (s->kind == TLR_SEQ_STRING) {
        TlrStrDesc *ch = tlr_str_elem_at((const TlrStrDesc *)s->raw_ptr, idx);
        if (TLR_UNLIKELY(!ch))
            return false;
        *out = ch;
        return true;
    }
    JSValue jv;
    if (TLR_UNLIKELY(!tlr_seq_peek_jsval(s, (uint32_t)idx, &jv)))
        return false;
    if (JS_VALUE_GET_TAG(jv) == JS_TAG_NULL) {
        *out = NULL;
        return true;
    }
    TlrStrDesc *sd = tlr_bind_str(ctx, fs, jv);
    if (TLR_UNLIKELY(!sd))
        return false;
    *out = sd;
    return true;
}

static inline bool tlr_seq_get_f64_cached(JSContext *ctx, TlrSeqDesc *s, int32_t idx, double *out);
static inline bool tlr_seq_get_any(JSContext *ctx, const TlrSeqDesc *s, int32_t idx, JSValue *out);

static inline bool tlr_seq_get_str_coerce(JSContext *ctx, TlrFrameState *fs, const TlrSeqDesc *s,
                                          int32_t idx, TlrStrDesc **out)
{
    if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->cur_len))
        return false;
    if (s->kind == TLR_SEQ_STRING) {
        TlrStrDesc *ch = tlr_str_elem_at((const TlrStrDesc *)s->raw_ptr, idx);
        if (TLR_UNLIKELY(!ch))
            return false;
        *out = ch;
        return true;
    }
    JSValue jv;
    if (TLR_LIKELY(tlr_seq_peek_jsval(s, (uint32_t)idx, &jv))) {
        if (JS_IsUndefined(jv)) {
            *out = &__tlr_undef_sentinel_str;
            return true;
        }
        if (JS_IsNull(jv)) {
            *out = NULL;
            return true;
        }
        TlrStrDesc *sd = tlr_bind_str_or_prim(ctx, fs, jv);
        if (TLR_UNLIKELY(!sd))
            return false;
        *out = sd;
        return true;
    }
    double dv = 0.0;
    if (tlr_seq_get_f64_cached(ctx, (TlrSeqDesc *)s, idx, &dv)) {
        TlrStrDesc *sd = tlr_str_from_f64(ctx, fs, dv);
        if (TLR_UNLIKELY(!sd))
            return false;
        *out = sd;
        return true;
    }
    if (!tlr_seq_get_any(ctx, s, idx, &jv))
        return false;
    if (JS_IsUndefined(jv)) {
        *out = &__tlr_undef_sentinel_str;
        return true;
    }
    if (JS_IsNull(jv)) {
        *out = NULL;
        return true;
    }
    TlrStrDesc *sd = tlr_bind_str_or_prim(ctx, fs, jv);
    if (TLR_UNLIKELY(!sd))
        return false;
    *out = sd;
    return true;
}

static TLR_ALWAYS_INLINE bool tlr_seq_get_any(JSContext *ctx, const TlrSeqDesc *s, int32_t idx,
                                              JSValue *out)
{
    if (TLR_UNLIKELY(!s || idx < 0))
        return false;
    uint32_t u = (uint32_t)idx;
    if (TLR_UNLIKELY(u >= s->cur_len)) {
        if (s->kind >= TLR_SEQ_FASTARRAY_RO && s->kind != TLR_SEQ_STRING && __tlr_ts &&
            tlr_array_proto_no_indices(__tlr_ts->cur_rt)) {
            *out = JS_UNDEFINED;
            return true;
        }
        return false;
    }
    if (TLR_LIKELY(tlr_seq_peek_jsval(s, u, out)))
        return true;
    if (s->kind == TLR_SEQ_STRING) {
        TlrStrDesc *ch = tlr_str_elem_at((const TlrStrDesc *)s->raw_ptr, idx);
        if (TLR_UNLIKELY(!ch || __tlr_fs_depth == 0u))
            return false;
        TlrFrameState *cfs = &__tlr_fs_pool[__tlr_fs_depth - 1u];
        JSValue sv = tlr_dup_str_desc(ctx, cfs, ch);
        if (TLR_UNLIKELY(JS_IsException(sv))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return false;
        }
        if (JS_VALUE_HAS_REF_COUNT(sv) && TLR_UNLIKELY(!tlr_frame_keep_val(cfs, sv))) {
            JS_FreeValue(ctx, sv);
            return false;
        }
        *out = sv;
        return true;
    }
    if (s->kind == TLR_CLS_FLOAT64_ARRAY) {
        *out = JS_NewFloat64(ctx, ((const double *)s->raw_ptr)[u]);
        return true;
    }
    if (s->kind == TLR_CLS_FLOAT32_ARRAY) {
        *out = JS_NewFloat64(ctx, (double)((const float *)s->raw_ptr)[u]);
        return true;
    }
    if (s->kind == TLR_CLS_INT32_ARRAY) {
        *out = JS_NewInt32(ctx, ((const int32_t *)s->raw_ptr)[u]);
        return true;
    }
    if (s->kind == TLR_CLS_UINT32_ARRAY) {
        *out = tlr_box_num(ctx, (double)((const uint32_t *)s->raw_ptr)[u]);
        return true;
    }
    if (s->kind == TLR_CLS_INT16_ARRAY) {
        *out = JS_NewInt32(ctx, ((const int16_t *)s->raw_ptr)[u]);
        return true;
    }
    if (s->kind == TLR_CLS_UINT16_ARRAY) {
        *out = JS_NewInt32(ctx, ((const uint16_t *)s->raw_ptr)[u]);
        return true;
    }
    if (s->kind == TLR_CLS_INT8_ARRAY) {
        *out = JS_NewInt32(ctx, ((const int8_t *)s->raw_ptr)[u]);
        return true;
    }
    if (s->kind == TLR_CLS_UINT8_ARRAY || s->kind == TLR_CLS_UINT8C_ARRAY) {
        *out = JS_NewInt32(ctx, ((const uint8_t *)s->raw_ptr)[u]);
        return true;
    }
    if (s->kind == TLR_SEQ_SLOWARRAY_JSVAL) {
        if (u < s->jstage_cap && s->state[u] != 0u) {
            *out = s->jstage[u];
            return true;
        }
        JSValue ev = JS_GetPropertyUint32(ctx, s->obj, u);
        if (TLR_UNLIKELY(JS_IsException(ev))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return false;
        }
        if (u < s->jstage_cap) {
            TlrSeqDesc *ms = (TlrSeqDesc *)s;
            ms->jstage[u] = ev;
            ms->state[u] = 2u;
        } else if (JS_VALUE_HAS_REF_COUNT(ev) && __tlr_fs_depth > 0u &&
                   TLR_UNLIKELY(!tlr_frame_keep_val(&__tlr_fs_pool[__tlr_fs_depth - 1u], ev))) {
            JS_FreeValue(ctx, ev);
            return false;
        }
        *out = ev;
        return true;
    }
    if (s->kind == TLR_SEQ_SLOWARRAY_RO) {
        JSValue ev = JS_GetPropertyUint32(ctx, s->obj, u);
        if (TLR_UNLIKELY(JS_IsException(ev))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return false;
        }
        if (JS_VALUE_HAS_REF_COUNT(ev) && __tlr_fs_depth > 0u &&
            TLR_UNLIKELY(!tlr_frame_keep_val(&__tlr_fs_pool[__tlr_fs_depth - 1u], ev))) {
            JS_FreeValue(ctx, ev);
            return false;
        }
        *out = ev;
        return true;
    }
    return false;
}

static TLR_NOINLINE bool tlr_seq_set_f64_slow(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s,
                                              int32_t idx, double val);
static bool tlr_seq_set_any_owned(JSContext *ctx, TlrSeqDesc *s, int32_t idx, JSValue owned_newv)
{
    if (TLR_UNLIKELY(JS_IsException(owned_newv))) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return false;
    }
    if (TLR_UNLIKELY(!s || idx < 0)) {
        JS_FreeValue(ctx, owned_newv);
        return false;
    }
    uint32_t u = (uint32_t)idx;
    if (s->kind == TLR_SEQ_LOCAL_ARR) {
        if (TLR_UNLIKELY(u > s->cur_len || u >= 0x7FFFFFFFu)) {
            JS_FreeValue(ctx, owned_newv);
            return false;
        }
        uint8_t *pm = (uint8_t *)s->obj_identity;
        if (u < s->cur_len && TLR_LIKELY((pm[QJS_ABI_OFF_JSObject_flags] & 0x10u) != 0u)) {
            JSValue oldv = s->js_vals[u];
            s->js_vals[u] = owned_newv;
            JS_FreeValue(ctx, oldv);
            return true;
        }
        if (u == s->cur_len && TLR_LIKELY((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) == 0x12u)) {
            uint32_t cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);
            if (TLR_LIKELY(u < cap)) {
                JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
                if (TLR_LIKELY(JS_VALUE_GET_TAG(props0[0]) == JS_TAG_INT)) {
                    s->js_vals[u] = owned_newv;
                    s->cur_len = u + 1u;
                    *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = s->cur_len;
                    if ((int32_t)s->cur_len > JS_VALUE_GET_INT(props0[0]))
                        props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len);
                    return true;
                }
            }
        }
        if (TLR_UNLIKELY(JS_DefinePropertyValueUint32(ctx, s->obj, u, owned_newv, JS_PROP_C_W_E) <
                         0)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return false;
        }
        if (TLR_UNLIKELY(!(pm[QJS_ABI_OFF_JSObject_flags] & 0x10u)))
            return false;
        s->js_vals = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_u_array_u_values);
        s->cur_len = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count);
        s->cap = *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_u1);
        return true;
    }
    if (s->kind == TLR_SEQ_SLOWARRAY_JSVAL) {
        if (TLR_UNLIKELY(u > s->cur_len || u >= 4096u)) {
            JS_FreeValue(ctx, owned_newv);
            return false;
        }
        if (TLR_UNLIKELY(u >= s->jstage_cap)) {
            uint32_t ncap = s->jstage_cap ? s->jstage_cap * 2u : 16u;
            while (ncap <= u)
                ncap *= 2u;
            JSValue *nj = (JSValue *)realloc(s->jstage, (size_t)ncap * sizeof(JSValue));
            if (!nj) {
                JS_FreeValue(ctx, owned_newv);
                return false;
            }
            s->jstage = nj;
            uint8_t *ns = (uint8_t *)realloc(s->state, (size_t)ncap);
            if (!ns) {
                JS_FreeValue(ctx, owned_newv);
                return false;
            }
            for (uint32_t k = s->jstage_cap; k < ncap; k++) {
                s->jstage[k] = JS_UNINITIALIZED;
                ns[k] = 0u;
            }
            s->state = ns;
            s->jstage_cap = ncap;
        }
        if (JS_VALUE_GET_TAG(s->jstage[u]) != JS_TAG_UNINITIALIZED)
            JS_FreeValue(ctx, s->jstage[u]);
        s->jstage[u] = owned_newv;
        s->state[u] = 1u;
        if (u == s->cur_len)
            s->cur_len = u + 1u;
        return true;
    }
    if (s->kind == TLR_SEQ_NEW_ARR) {
        if (TLR_UNLIKELY(u >= (16u << 20))) {
            JS_FreeValue(ctx, owned_newv);
            return false;
        }
        if (u >= s->jstage_cap) {
            uint32_t old_cap = s->jstage_cap;
            uint32_t ncap = old_cap ? old_cap * 2u : 64u;
            while (ncap <= u)
                ncap *= 2u;
            JSValue *nj = (JSValue *)realloc(s->jstage, (size_t)ncap * sizeof(JSValue));
            if (!nj) {
                JS_FreeValue(ctx, owned_newv);
                return false;
            }
            for (uint32_t k = old_cap; k < ncap; k++)
                nj[k] = JS_UNINITIALIZED;
            s->jstage = nj;
            s->jstage_cap = ncap;
        }
        if (JS_VALUE_GET_TAG(s->jstage[u]) != JS_TAG_UNINITIALIZED)
            JS_FreeValue(ctx, s->jstage[u]);
        s->jstage[u] = owned_newv;
        if (u >= s->cur_len)
            s->cur_len = u + 1u;
        return true;
    }
    if (TLR_LIKELY(s->kind == TLR_SEQ_FASTARRAY_JSVAL)) {
        if (u < s->init_len) {
            bool first = false;
            if (s->init_len <= 256u) {
                uint64_t m = 1ULL << (u & 63u);
                if (!(s->saved_bits[u >> 6] & m)) {
                    s->saved_bits[u >> 6] |= m;
                    first = true;
                }
            } else {
                if (TLR_UNLIKELY(!s->state)) {
                    if (TLR_UNLIKELY(__tlr_u8_top + s->init_len > TLR_ARENA_BYTES)) {
                        JS_FreeValue(ctx, owned_newv);
                        return false;
                    }
                    s->state = &__tlr_u8_arena[__tlr_u8_top];
                    __tlr_u8_top += s->init_len;
                    memset(s->state, 0, s->init_len);
                }
                if (!s->state[u]) {
                    s->state[u] = 1u;
                    first = true;
                }
            }
            if (first) {
                if (TLR_UNLIKELY(__tlr_undo_top >= TLR_UNDO_CAP)) {
                    JS_FreeValue(ctx, owned_newv);
                    return false;
                }
                if (__tlr_fs_depth > 0u)
                    __tlr_fs_pool[__tlr_fs_depth - 1u].undo_has_rc = true;
                __tlr_undo_arena[__tlr_undo_top++] =
                    (TlrUndoEntry){&s->js_vals[u], s->js_vals[u], s->obj_identity, u, 1u};
                s->js_vals[u] = owned_newv;
            } else {
                JS_FreeValue(ctx, s->js_vals[u]);
                s->js_vals[u] = owned_newv;
            }
            return true;
        }
        if (TLR_LIKELY(u <= s->cur_len && u < (16u << 20))) {
            uint32_t ex = u - s->init_len;
            if (TLR_UNLIKELY(ex >= s->jstage_cap && !tlr_grow_jstage(s, ex))) {
                JS_FreeValue(ctx, owned_newv);
                return false;
            }
            if (u < s->cur_len)
                JS_FreeValue(ctx, s->jstage[ex]);
            else
                s->cur_len = u + 1u;
            s->jstage[ex] = owned_newv;
            return true;
        }
        JS_FreeValue(ctx, owned_newv);
        return false;
    }
    if (s->kind < TLR_SEQ_FASTARRAY_RO && u < s->cur_len) {
        double dv;
        bool ok = tlr_try_unbox_f64(owned_newv, &dv);
        JS_FreeValue(ctx, owned_newv);
        return ok && tlr_seq_set_f64_slow(ctx, NULL, s, idx, dv);
    }
    JS_FreeValue(ctx, owned_newv);
    return false;
}

static TLR_ALWAYS_INLINE bool tlr_seq_set_any(JSContext *ctx, TlrSeqDesc *s, int32_t idx,
                                              JSValue newv)
{
    return tlr_seq_set_any_owned(ctx, s, idx, JS_DupValue(ctx, newv));
}

static inline bool tlr_direct_write_jsval(TlrSeqDesc *s, JSValue *js_vals, uint32_t u,
                                          JSValue newv);

static TLR_NOINLINE bool tlr_seq_pop_last(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s,
                                          int32_t expected_idx)
{
    if (TLR_UNLIKELY(!s || s->cur_len == 0u || (uint32_t)expected_idx != s->cur_len - 1u))
        return false;
    uint32_t u = s->cur_len - 1u;
    if (s->kind == TLR_SEQ_LOCAL_ARR) {
        uint8_t *pm = (uint8_t *)s->obj_identity;
        if (TLR_UNLIKELY((pm[QJS_ABI_OFF_JSObject_flags] & 0x12u) != 0x12u ||
                         *(const uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) !=
                             s->cur_len))
            return false;
        JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(props0[0]) != JS_TAG_INT ||
                         (uint32_t)JS_VALUE_GET_INT(props0[0]) != s->cur_len))
            return false;
        JSValue oldv = s->js_vals[u];
        if (JS_VALUE_HAS_REF_COUNT(oldv) && TLR_UNLIKELY(!tlr_frame_keep_val(fs, oldv)))
            return false;
        s->js_vals[u] = JS_UNDEFINED;
        s->cur_len = u;
        *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = u;
        props0[0] = JS_NewInt32(ctx, (int32_t)u);
        return true;
    }
    if (s->kind == TLR_SEQ_NEW_ARR) {
        if (u < s->jstage_cap && JS_VALUE_GET_TAG(s->jstage[u]) != JS_TAG_UNINITIALIZED) {
            JSValue oldv = s->jstage[u];
            if (JS_VALUE_HAS_REF_COUNT(oldv) && TLR_UNLIKELY(!tlr_frame_keep_val(fs, oldv)))
                return false;
            s->jstage[u] = JS_UNINITIALIZED;
        }
        s->cur_len = u;
        return true;
    }
    if (TLR_UNLIKELY(!__tlr_ts || !__tlr_ts->cur_rt ||
                     !tlr_array_proto_no_indices(__tlr_ts->cur_rt)))
        return false;
    if (JS_IsObject(s->obj)) {
        const uint8_t *ap = (const uint8_t *)s->obj_identity;
        const uint8_t *ash = *(const uint8_t *const *)(ap + QJS_ABI_OFF_JSObject_shape);
        if (TLR_UNLIKELY(*(const int *)(ash + QJS_ABI_OFF_JSShape_prop_count) != 1 ||
                         *(const void *const *)(ash + QJS_ABI_OFF_JSShape_proto) !=
                             __tlr_ts->cur_rt->arr_proto_ptr))
            return false;
    }
    if (s->kind == TLR_SEQ_FASTARRAY_JSVAL) {
        if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED)
            tlr_probe_direct_cap_lazy(s);
        if (TLR_UNLIKELY(s->direct_cap == 0xFFFFFFFFu))
            return false;
        if (u >= s->init_len) {
            uint32_t ex = u - s->init_len;
            if (ex < s->jstage_cap) {
                JSValue oldv = s->jstage[ex];
                if (JS_VALUE_HAS_REF_COUNT(oldv) && TLR_UNLIKELY(!tlr_frame_keep_val(fs, oldv)))
                    return false;
                s->jstage[ex] = JS_UNDEFINED;
            }
            s->cur_len = u;
            return true;
        }
        JSValue cur_v = s->js_vals[u];
        if (JS_VALUE_HAS_REF_COUNT(cur_v)) {
            JSValue dup_v = JS_DupValue(ctx, cur_v);
            if (TLR_UNLIKELY(!tlr_frame_keep_val(fs, dup_v))) {
                JS_FreeValue(ctx, dup_v);
                return false;
            }
        }
        if (TLR_UNLIKELY(!tlr_seq_set_any_owned(ctx, s, (int32_t)u, JS_UNDEFINED)))
            return false;
        s->cur_len = u;
        return true;
    }
    if (s->kind == TLR_SEQ_FASTARRAY_DIRECT) {
        if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED)
            tlr_probe_direct_cap_lazy(s);
        if (TLR_UNLIKELY(s->direct_cap == 0xFFFFFFFFu))
            return false;
        if (u < s->init_len && !tlr_direct_write_jsval(s, s->js_vals, u, JS_UNDEFINED))
            return false;
        s->cur_len = u;
        uint8_t *pm = (uint8_t *)s->obj_identity;
        *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = u;
        (*(JSValue **)(pm + QJS_ABI_OFF_JSObject_prop))[0] = JS_NewInt32(ctx, (int32_t)u);
        return true;
    }
    if (s->kind == TLR_SEQ_FASTARRAY_RW) {
        if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED)
            tlr_probe_direct_cap_lazy(s);
        if (TLR_UNLIKELY(s->direct_cap == 0xFFFFFFFFu))
            return false;
        s->cur_len = u;
        return true;
    }
    return false;
}

static inline TlrSeqDesc *tlr_seq_get_subseq(JSContext *ctx, TlrFrameState *fs, const TlrSeqDesc *s,
                                             int32_t idx, int is_ro, int req_iter, int needs_snap,
                                             int is_boxed_elem)
{
    JSValue jv;
    if (TLR_UNLIKELY(!s || (uint32_t)idx >= s->cur_len ||
                     !tlr_seq_peek_jsval(s, (uint32_t)idx, &jv)))
        return NULL;
    return tlr_bind_seq(ctx, fs, jv, is_ro, req_iter, needs_snap, is_boxed_elem);
}

static TLR_NOINLINE bool tlr_seq_get_f64_slow(JSContext *ctx, TlrSeqDesc *s, uint32_t kind,
                                              const void *raw_ptr, const JSValue *js_vals,
                                              uint32_t u, double *out)
{
    switch (kind) {
    case TLR_CLS_FLOAT32_ARRAY:
        *out = (double)((const float *)raw_ptr)[u];
        return true;
    case TLR_CLS_UINT8C_ARRAY:
        *out = (double)((const uint8_t *)raw_ptr)[u];
        return true;
    case TLR_CLS_INT8_ARRAY:
        *out = (double)((const int8_t *)raw_ptr)[u];
        return true;
    case TLR_CLS_INT16_ARRAY:
        *out = (double)((const int16_t *)raw_ptr)[u];
        return true;
    case TLR_CLS_UINT16_ARRAY:
        *out = (double)((const uint16_t *)raw_ptr)[u];
        return true;
    case TLR_SEQ_FASTARRAY_RW: {
        if (TLR_UNLIKELY(u >= s->init_len))
            return false;
        double dv = 0.0;
        if (TLR_UNLIKELY(!tlr_try_unbox_f64(js_vals[u], &dv)))
            return false;
        s->vals[u] = dv;
        s->state[u] = 1;
        *out = dv;
        return true;
    }
    case TLR_SEQ_SLOWARRAY_RW: {
        if (s->state[u] != 0) {
            *out = s->vals[u];
            return true;
        }
        if (TLR_UNLIKELY(u >= s->init_len))
            return false;
        JSValue ev = JS_GetPropertyUint32(ctx, s->obj, u);
        if (TLR_UNLIKELY(JS_IsException(ev))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return false;
        }
        double dv = 0.0;
        bool ok = tlr_try_unbox_f64(ev, &dv);
        JS_FreeValue(ctx, ev);
        if (TLR_UNLIKELY(!ok))
            return false;
        s->vals[u] = dv;
        s->state[u] = 1;
        *out = dv;
        return true;
    }
    default:
        return false;
    }
}

static TLR_ALWAYS_INLINE bool tlr_seq_get_f64_cached(JSContext *ctx, TlrSeqDesc *s, int32_t idx,
                                                     double *out)
{
    if (TLR_UNLIKELY(!s))
        return false;
    uint32_t u = (uint32_t)idx;
    if (TLR_UNLIKELY(u >= s->cur_len))
        return false;
    uint32_t kind = s->kind;
    if (kind == TLR_CLS_FLOAT64_ARRAY) {
        *out = ((const double *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_FLOAT32_ARRAY) {
        *out = (double)((const float *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_INT32_ARRAY) {
        *out = (double)((const int32_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_UINT8_ARRAY) {
        *out = (double)((const uint8_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_UINT32_ARRAY) {
        *out = (double)((const uint32_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_SEQ_FASTARRAY_RO || kind == TLR_SEQ_FASTARRAY_DIRECT ||
        kind == TLR_SEQ_LOCAL_ARR)
        return tlr_try_unbox_f64(s->js_vals[u], out);
    if (kind == TLR_SEQ_FASTARRAY_JSVAL)
        return tlr_try_unbox_f64((u < s->init_len) ? s->js_vals[u] : s->jstage[u - s->init_len],
                                 out);
    if (kind == TLR_SEQ_NEW_ARR) {
        JSValue sv = (u < s->jstage_cap) ? s->jstage[u] : JS_UNINITIALIZED;
        return tlr_try_unbox_f64((JS_VALUE_GET_TAG(sv) == JS_TAG_UNINITIALIZED) ? JS_UNDEFINED : sv,
                                 out);
    }
    if (kind == TLR_SEQ_FASTARRAY_RW && TLR_LIKELY(s->state[u] != 0)) {
        *out = s->vals[u];
        return true;
    }
    return tlr_seq_get_f64_slow(ctx, s, kind, s->raw_ptr, s->js_vals, u, out);
}

static TLR_NOINLINE bool tlr_seq_get_i32_bit_slow(JSContext *ctx, TlrSeqDesc *s, int32_t idx,
                                                  int32_t *out)
{
    uint32_t u = (uint32_t)idx, kind = s->kind;
    if (kind == TLR_CLS_UINT8C_ARRAY) {
        *out = (int32_t)((const uint8_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_INT8_ARRAY) {
        *out = (int32_t)((const int8_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_INT16_ARRAY) {
        *out = (int32_t)((const int16_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_UINT16_ARRAY) {
        *out = (int32_t)((const uint16_t *)s->raw_ptr)[u];
        return true;
    }
    double dv = 0.0;
    if (!tlr_seq_get_f64_cached(ctx, s, idx, &dv))
        return false;
    *out = tlr_f64_to_i32(dv);
    return true;
}

static TLR_NOINLINE bool tlr_seq_get_i32_bit_oob(TlrSeqDesc *s, int32_t idx, int32_t *out)
{
    uint32_t kind = s->kind;
    if ((kind >= TLR_CLS_UINT8C_ARRAY && kind <= TLR_CLS_UINT32_ARRAY) ||
        kind == TLR_CLS_FLOAT32_ARRAY || kind == TLR_CLS_FLOAT64_ARRAY) {
        *out = 0;
        return true;
    }
    if (idx < 0)
        return false;
    if (kind == TLR_SEQ_LOCAL_ARR || kind == TLR_SEQ_NEW_ARR ||
        ((kind == TLR_SEQ_FASTARRAY_RO || kind == TLR_SEQ_FASTARRAY_DIRECT ||
          kind == TLR_SEQ_FASTARRAY_JSVAL || kind == TLR_SEQ_FASTARRAY_RW) &&
         __tlr_ts && __tlr_ts->cur_rt && tlr_array_proto_no_indices(__tlr_ts->cur_rt))) {
        if (kind != TLR_SEQ_LOCAL_ARR && kind != TLR_SEQ_NEW_ARR && JS_IsObject(s->obj)) {
            const uint8_t *ap = (const uint8_t *)JS_VALUE_GET_PTR(s->obj);
            const uint8_t *ash = *(const uint8_t *const *)(ap + QJS_ABI_OFF_JSObject_shape);
            int pcnt = *(const int *)(ash + QJS_ABI_OFF_JSShape_prop_count);
            const void *aproto = *(const void *const *)(ash + QJS_ABI_OFF_JSShape_proto);
            if (TLR_UNLIKELY(pcnt != 1 || aproto != __tlr_ts->cur_rt->arr_proto_ptr))
                return false;
        }
        *out = 0;
        return true;
    }
    return false;
}

static TLR_ALWAYS_INLINE bool tlr_seq_get_i32_bit_cached(JSContext *ctx, TlrSeqDesc *s, int32_t idx,
                                                         int32_t *out)
{
    if (TLR_UNLIKELY(!s))
        return false;
    uint32_t u = (uint32_t)idx;
    if (TLR_UNLIKELY(u >= s->cur_len))
        return tlr_seq_get_i32_bit_oob(s, idx, out);
    uint32_t kind = s->kind;
    if (kind == TLR_CLS_INT32_ARRAY) {
        *out = ((const int32_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_UINT32_ARRAY) {
        *out = (int32_t)((const uint32_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_CLS_UINT8_ARRAY) {
        *out = (int32_t)((const uint8_t *)s->raw_ptr)[u];
        return true;
    }
    if (kind == TLR_SEQ_FASTARRAY_RO || kind == TLR_SEQ_FASTARRAY_DIRECT ||
        kind == TLR_SEQ_LOCAL_ARR) {
        JSValue jv = s->js_vals[u];
        int tag = JS_VALUE_GET_TAG(jv);
        if (TLR_LIKELY(tag == JS_TAG_INT)) {
            *out = JS_VALUE_GET_INT(jv);
            return true;
        }
        if (JS_TAG_IS_FLOAT64(tag)) {
            *out = tlr_f64_to_i32(JS_VALUE_GET_FLOAT64(jv));
            return true;
        }
        if (tag == JS_TAG_UNDEFINED || tag == JS_TAG_NULL || tag == JS_TAG_UNINITIALIZED) {
            *out = 0;
            return true;
        }
        if (tag == JS_TAG_BOOL) {
            *out = JS_VALUE_GET_BOOL(jv) ? 1 : 0;
            return true;
        }
        return false;
    }
    return tlr_seq_get_i32_bit_slow(ctx, s, idx, out);
}

static bool tlr_promote_direct_to_rw(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s)
{
    if (TLR_UNLIKELY(s->cur_len < s->init_len))
        return false;
    uint32_t grown_len = s->cur_len;
    if (!tlr_alloc_rw_buf(s, grown_len))
        return false;
    if (grown_len > s->init_len) {
        for (uint32_t ux = s->init_len; ux < grown_len; ux++) {
            double dv = 0.0;
            (void)tlr_try_unbox_f64(s->js_vals[ux], &dv);
            s->vals[ux] = dv;
            s->state[ux] = 2;
            if (ux < s->dirty_min)
                s->dirty_min = ux;
            if (ux > s->dirty_max)
                s->dirty_max = ux;
        }
        uint8_t *p = (uint8_t *)s->obj_identity;
        *(uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count) = s->init_len;
        (*(JSValue **)(p + QJS_ABI_OFF_JSObject_prop))[0] = JS_NewInt32(ctx, s->init_prop0_len);
    }
    for (size_t k = fs->saved_undo_top; k < __tlr_undo_top; k++) {
        if (__tlr_undo_arena[k].seq_ident == s->obj_identity) {
            uint32_t ux = __tlr_undo_arena[k].idx;
            double dv = 0.0;
            (void)tlr_try_unbox_f64(*__tlr_undo_arena[k].slot, &dv);
            s->vals[ux] = dv;
            s->state[ux] = 2;
            if (ux < s->dirty_min)
                s->dirty_min = ux;
            if (ux > s->dirty_max)
                s->dirty_max = ux;
        }
    }
    for (size_t k = __tlr_undo_top; k > fs->saved_undo_top; k--) {
        if (__tlr_undo_arena[k - 1].seq_ident == s->obj_identity)
            *__tlr_undo_arena[k - 1].slot = __tlr_undo_arena[k - 1].old_val;
    }
    fs->has_rw_jsarray = true;
    s->kind = TLR_SEQ_FASTARRAY_RW;
    return true;
}

static TLR_ALWAYS_INLINE bool tlr_direct_write_jsval(TlrSeqDesc *s, JSValue *js_vals, uint32_t u,
                                                     JSValue newv)
{
    JSValue oldv = js_vals[u];
    if (TLR_UNLIKELY(JS_VALUE_HAS_REF_COUNT(oldv)))
        return false;
    if (TLR_LIKELY(u < 256u)) {
        uint64_t mask = 1ULL << (u & 63u);
        if (!(s->saved_bits[u >> 6] & mask)) {
            if (TLR_UNLIKELY(__tlr_undo_top >= TLR_UNDO_CAP))
                return false;
            s->saved_bits[u >> 6] |= mask;
            __tlr_undo_arena[__tlr_undo_top++] =
                (TlrUndoEntry){&js_vals[u], oldv, s->obj_identity, u, 0u};
        }
    } else {
        if (TLR_UNLIKELY(__tlr_undo_top >= TLR_UNDO_CAP))
            return false;
        __tlr_undo_arena[__tlr_undo_top++] =
            (TlrUndoEntry){&js_vals[u], oldv, s->obj_identity, u, 0u};
    }
    js_vals[u] = newv;
    return true;
}

static TLR_NOINLINE bool tlr_seq_set_f64_slow(JSContext *ctx, TlrFrameState *fs, TlrSeqDesc *s,
                                              int32_t idx, double val)
{
    uint32_t u = (uint32_t)idx;
    if (s->kind == TLR_SEQ_LOCAL_ARR || s->kind == TLR_SEQ_FASTARRAY_JSVAL ||
        s->kind == TLR_SEQ_NEW_ARR || s->kind == TLR_SEQ_SLOWARRAY_JSVAL)
        return tlr_seq_set_any_owned(ctx, s, idx, tlr_box_num(ctx, val));
    if (s->kind == TLR_SEQ_FASTARRAY_DIRECT) {
        if (TLR_LIKELY(u < s->init_len && !JS_VALUE_HAS_REF_COUNT(s->js_vals[u])))
            return tlr_direct_write_jsval(s, s->js_vals, u, tlr_box_num(ctx, val));
        if (TLR_LIKELY(u >= s->init_len && u < s->cur_len)) {
            s->js_vals[u] = tlr_box_num(ctx, val);
            return true;
        }
        if (s->direct_cap == TLR_DIRECT_CAP_UNPROBED)
            tlr_probe_direct_cap_lazy(s);
        if (TLR_LIKELY(u == s->cur_len && s->direct_cap != 0xFFFFFFFFu && u < s->direct_cap &&
                       u < 0x7FFFFFFFu)) {
            s->js_vals[u] = tlr_box_num(ctx, val);
            s->cur_len = u + 1u;
            uint8_t *pm = (uint8_t *)s->obj_identity;
            *(uint32_t *)(pm + QJS_ABI_OFF_JSObject_u_array_count) = s->cur_len;
            JSValue *props0 = *(JSValue **)(pm + QJS_ABI_OFF_JSObject_prop);
            if ((int32_t)s->cur_len > JS_VALUE_GET_INT(props0[0]))
                props0[0] = JS_NewInt32(ctx, (int32_t)s->cur_len);
            return true;
        }
        if (TLR_UNLIKELY(!tlr_promote_direct_to_rw(ctx, fs, s)))
            return false;
    }
    if (s->kind < TLR_SEQ_FASTARRAY_RO) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        switch (s->kind) {
        case TLR_CLS_FLOAT64_ARRAY:
            ((double *)s->raw_ptr)[u] = val;
            return true;
        case TLR_CLS_FLOAT32_ARRAY:
            ((float *)s->raw_ptr)[u] = (float)val;
            return true;
        case TLR_CLS_INT32_ARRAY:
            ((int32_t *)s->raw_ptr)[u] = tlr_f64_to_i32(val);
            return true;
        case TLR_CLS_UINT32_ARRAY:
            ((uint32_t *)s->raw_ptr)[u] = (uint32_t)tlr_f64_to_i32(val);
            return true;
        case TLR_CLS_UINT8_ARRAY:
            ((uint8_t *)s->raw_ptr)[u] = (uint8_t)(uint32_t)tlr_f64_to_i32(val);
            return true;
        case TLR_CLS_UINT8C_ARRAY:
            ((uint8_t *)s->raw_ptr)[u] = tlr_f64_to_u8c(val);
            return true;
        case TLR_CLS_INT8_ARRAY:
            ((int8_t *)s->raw_ptr)[u] = (int8_t)tlr_f64_to_i32(val);
            return true;
        case TLR_CLS_INT16_ARRAY:
            ((int16_t *)s->raw_ptr)[u] = (int16_t)tlr_f64_to_i32(val);
            return true;
        case TLR_CLS_UINT16_ARRAY:
            ((uint16_t *)s->raw_ptr)[u] = (uint16_t)(uint32_t)tlr_f64_to_i32(val);
            return true;
        default:
            return false;
        }
    }
    if (TLR_UNLIKELY(s->kind == TLR_SEQ_FASTARRAY_RO || s->kind == TLR_SEQ_STRING))
        return false;
    if (TLR_UNLIKELY(u >= s->cap && !tlr_grow_rw_buf(s, u)))
        return false;
    if (u >= s->cur_len) {
        if (u > s->cur_len)
            memset(&s->state[s->cur_len], 0, u - s->cur_len);
        s->cur_len = u + 1u;
    }
    s->vals[u] = val;
    s->state[u] = 2;
    if (u < s->dirty_min)
        s->dirty_min = u;
    if (u > s->dirty_max)
        s->dirty_max = u;
    return true;
}

static TLR_ALWAYS_INLINE bool tlr_seq_set_f64_cached(JSContext *ctx, TlrFrameState *fs,
                                                     TlrSeqDesc *s, int32_t idx, double val)
{
    if (TLR_UNLIKELY(!s))
        return false;
    uint32_t u = (uint32_t)idx, kind = s->kind;
    if (kind == TLR_CLS_FLOAT64_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((double *)s->raw_ptr)[u] = val;
        return true;
    }
    if (kind == TLR_CLS_FLOAT32_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((float *)s->raw_ptr)[u] = (float)val;
        return true;
    }
    if (kind == TLR_CLS_INT32_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((int32_t *)s->raw_ptr)[u] = tlr_f64_to_i32(val);
        return true;
    }
    if (kind == TLR_CLS_UINT8_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((uint8_t *)s->raw_ptr)[u] = (uint8_t)(uint32_t)tlr_f64_to_i32(val);
        return true;
    }
    if (kind == TLR_CLS_UINT32_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((uint32_t *)s->raw_ptr)[u] = (uint32_t)tlr_f64_to_i32(val);
        return true;
    }
    if (kind == TLR_SEQ_FASTARRAY_RW && TLR_LIKELY(u <= s->cur_len && u < s->cap)) {
        if (u == s->cur_len)
            s->cur_len = u + 1u;
        s->vals[u] = val;
        s->state[u] = 2;
        if (u < s->dirty_min)
            s->dirty_min = u;
        if (u > s->dirty_max)
            s->dirty_max = u;
        return true;
    }
    if (kind == TLR_SEQ_FASTARRAY_DIRECT &&
        TLR_LIKELY(u < s->init_len && !JS_VALUE_HAS_REF_COUNT(s->js_vals[u])))
        return tlr_direct_write_jsval(s, s->js_vals, u, tlr_box_num(ctx, val));
    return tlr_seq_set_f64_slow(ctx, fs, s, idx, val);
}

static TLR_ALWAYS_INLINE bool tlr_seq_set_i32_cached(JSContext *ctx, TlrFrameState *fs,
                                                     TlrSeqDesc *s, int32_t idx, int32_t val)
{
    if (TLR_UNLIKELY(!s))
        return false;
    uint32_t u = (uint32_t)idx, kind = s->kind;
    if (kind == TLR_CLS_INT32_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((int32_t *)s->raw_ptr)[u] = val;
        return true;
    }
    if (kind == TLR_CLS_UINT32_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((uint32_t *)s->raw_ptr)[u] = (uint32_t)val;
        return true;
    }
    if (kind == TLR_CLS_UINT8_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((uint8_t *)s->raw_ptr)[u] = (uint8_t)(uint32_t)val;
        return true;
    }
    if (kind == TLR_CLS_FLOAT64_ARRAY) {
        if (TLR_UNLIKELY(u >= s->cur_len))
            return false;
        ((double *)s->raw_ptr)[u] = (double)val;
        return true;
    }
    if (kind == TLR_SEQ_FASTARRAY_RW && TLR_LIKELY(u <= s->cur_len && u < s->cap)) {
        if (u == s->cur_len)
            s->cur_len = u + 1u;
        s->vals[u] = (double)val;
        s->state[u] = 2;
        if (u < s->dirty_min)
            s->dirty_min = u;
        if (u > s->dirty_max)
            s->dirty_max = u;
        return true;
    }
    if (kind == TLR_SEQ_FASTARRAY_DIRECT &&
        TLR_LIKELY(u < s->init_len && !JS_VALUE_HAS_REF_COUNT(s->js_vals[u])))
        return tlr_direct_write_jsval(s, s->js_vals, u, JS_NewInt32(ctx, val));
    return tlr_seq_set_f64_slow(ctx, fs, s, idx, (double)val);
}

/* ---------- TBC v1 Instruction Length & Register Helpers ---------- */

static inline uint32_t tbc_inst_ext_words(uint64_t inst)
{
    uint8_t op = TBC_INST_OP(inst);
    uint8_t sub = TBC_INST_SUB(inst);
    uint16_t b = TBC_INST_B(inst);
    switch (op) {
    case TBC_OP_RETURN:
        return ((uint32_t)b + 3u) >> 2;
    case TBC_OP_RETURN_AGG:
        return ((uint32_t)sub + (uint32_t)b + 3u) >> 2;
    case TBC_OP_PRED:
        return (sub == 6u || sub == 7u) ? 1u : 0u;
    case TBC_OP_STR_OP:
        return (sub >= 6u && sub <= 12u) ? 1u : 0u;
    case TBC_OP_GET_PROP:
    case TBC_OP_SET_PROP:
    case TBC_OP_CALL_CMP:
        return 1u;
    case TBC_OP_CALL_WORKER:
        return ((uint32_t)b + 3u) >> 2;
    case TBC_OP_OBJ_ALLOC:
        return (sub == 0u)   ? (((uint32_t)b * 3u + 3u) >> 2)
               : (sub == 1u) ? (((uint32_t)b * 2u + 3u) >> 2)
                             : (((uint32_t)b * 3u + 2u + 3u) >> 2);
    case TBC_OP_ARR_ALLOC:
        return (sub == 0u) ? (((uint32_t)b * 2u + 3u) >> 2) : (sub == 2u) ? 1u : 0u;
    case TBC_OP_GUARD_PROTO:
    case TBC_OP_COLLECTION_OP:
    case TBC_OP_DYN_PROP:
        return 1u;
    case TBC_OP_CALL_METHOD_KERNEL:
    case TBC_OP_CALL_JS:
        return (2u + 2u * (uint32_t)b + 3u) >> 2;
    default:
        return 0u;
    }
}

static inline uint16_t tbc_ext_u16(const uint64_t *ext_words, uint32_t idx)
{
    uint64_t w = ext_words[idx >> 2];
    return (uint16_t)((w >> ((idx & 3u) * 16u)) & 0xFFFFu);
}

static inline TbcAnyVal tbc_read_reg_any(const TbcExecFrame *ef, uint8_t ty, uint16_t reg)
{
    TbcAnyVal v;
    memset(&v, 0, sizeof(v));
    switch (ty) {
    case TBC_TY_I32:
    case TBC_TY_BOOL:
    case TBC_TY_CMP_FN:
        v.i32 = ef->ri[reg];
        break;
    case TBC_TY_F64:
        v.f64 = ef->rf[reg];
        break;
    case TBC_TY_SEQ:
        v.seq = ef->rs[reg];
        break;
    case TBC_TY_STR:
        v.str = ef->rst[reg];
        break;
    default:
        v.val = ef->rv[reg];
        break;
    }
    return v;
}

static inline void tbc_write_reg_any(TbcExecFrame *ef, uint8_t ty, uint16_t reg, TbcAnyVal v)
{
    switch (ty) {
    case TBC_TY_I32:
    case TBC_TY_BOOL:
    case TBC_TY_CMP_FN:
        ef->ri[reg] = v.i32;
        break;
    case TBC_TY_F64:
        ef->rf[reg] = v.f64;
        break;
    case TBC_TY_SEQ:
        ef->rs[reg] = v.seq;
        break;
    case TBC_TY_STR:
        ef->rst[reg] = v.str;
        break;
    default:
        ef->rv[reg] = v.val;
        break;
    }
}

static inline JSValue tbc_box_owned_any(JSContext *ctx, TlrFrameState *fsp, uint8_t ty, TbcAnyVal v)
{
    switch (ty) {
    case TBC_TY_I32:
        return JS_NewInt32(ctx, v.i32);
    case TBC_TY_BOOL:
        return JS_NewBool(ctx, v.i32 != 0);
    case TBC_TY_F64:
        return tlr_box_num(ctx, v.f64);
    case TBC_TY_NULL:
        return (JS_VALUE_GET_TAG(v.val) == JS_TAG_UNDEFINED) ? JS_UNDEFINED : JS_NULL;
    case TBC_TY_PLAIN_OBJ:
    case TBC_TY_BOXED:
        return JS_DupValue(ctx, v.val);
    case TBC_TY_STR:
        return tlr_dup_str_desc(ctx, fsp, v.str);
    case TBC_TY_SEQ:
        if (!v.seq)
            return JS_NULL;
        if (v.seq->kind == TLR_SEQ_STRING)
            return tlr_dup_str_desc(ctx, fsp, (TlrStrDesc *)v.seq->raw_ptr);
        return JS_DupValue(ctx, v.seq->obj);
    default:
        return JS_UNDEFINED;
    }
}

static TLR_ALWAYS_INLINE void tbc_init_exec_frame_banks(TbcExecFrame *ef, JSContext *ctx,
                                                        TlrFrameState *fsp, uint32_t *iters_acc,
                                                        TbcImage *img, TbcWorker *w, uint64_t *cur)
{
    ef->ctx = ctx;
    ef->fsp = fsp;
    ef->iters_acc = iters_acc;
    ef->img = img;
    ef->w = w;
    ef->f64_pool = img->f64_pool;
    ef->rf = (double *)cur;
    cur += w->n_f64;
    ef->rv = (JSValue *)cur;
    cur += ((size_t)w->n_val * sizeof(JSValue) + 7u) >> 3;
    ef->sroa_vals = (TbcAnyVal *)cur;
    cur += ((size_t)w->n_sroa * sizeof(TbcAnyVal) + 7u) >> 3;
    ef->rs = (TlrSeqDesc **)cur;
    cur += w->n_seq;
    ef->rst = (TlrStrDesc **)cur;
    cur += w->n_str;
    ef->ri = (int32_t *)cur;
    cur += ((uint32_t)w->n_i32 + 1u) >> 1;
    ef->sroa_st = (uint8_t *)cur;
    ef->pics = w->pics;
    if (TLR_UNLIKELY(w->n_sroa > 0u))
        memset(ef->sroa_st, 0, w->n_sroa);
    for (uint16_t i = 0; i < w->n_val; i++)
        ef->rv[i] = JS_NULL;
}

static int tbc_flush_sroa_on_return(TbcExecFrame *ef)
{
    const TbcWorker *w = ef->w;
    for (uint16_t s = 0; s < w->n_sroa; s++) {
        if (ef->sroa_st[s] == 2u) {
            const TbcSroaDesc *sd = &w->sroa_descs[s];
            JSValue bval = tbc_box_owned_any(ef->ctx, ef->fsp, sd->val_ty, ef->sroa_vals[s]);
            int drc =
                tlr_fast_set_prop_val(ef->ctx, ef->fsp, ef->rv[sd->obj_reg],
                                      ef->img->atoms[sd->atom_idx], &ef->pics[sd->pic_idx], bval);
            if (TLR_UNLIKELY(drc <= 0))
                return (drc < 0) ? 1 : -1;
        }
    }
    return 0;
}

static inline TLR_UNUSED bool tbc_atom_is_unresolved_priv(const TbcImage *img, uint16_t atom_idx)
{
    if (TLR_LIKELY(img->n_priv_unresolved == 0u))
        return false;
    for (uint32_t i = 0; i < img->n_priv_specs; i++) {
        if (!img->priv_specs[i].resolved && img->priv_specs[i].atom_idx == atom_idx)
            return true;
    }
    return false;
}

static inline bool tbc_reg_valid(const TbcWorker *w, uint8_t ty, uint16_t reg)
{
    switch (ty) {
    case TBC_TY_I32:
    case TBC_TY_BOOL:
    case TBC_TY_CMP_FN:
        return reg < w->n_i32;
    case TBC_TY_F64:
        return reg < w->n_f64;
    case TBC_TY_SEQ:
        return reg < w->n_seq;
    case TBC_TY_STR:
        return reg < w->n_str;
    case TBC_TY_PLAIN_OBJ:
    case TBC_TY_BOXED:
    case TBC_TY_NULL:
        return reg < w->n_val;
    default:
        return false;
    }
}

/* Shared single-instruction executor used by both Tier-A VM and Tier-B JIT slowpaths.
 * Returns: 0 = ok, 2 = completed RETURN/RETURN_AGG, -1 = deopt, 1 = JS exception */
static TLR_NOINLINE int TBC_JIT_CALLCONV tbc_jit_helper_op(TbcExecFrame *ef, uint32_t pc)
{
    TbcWorker *w = ef->w;
    TbcImage *img = ef->img;
    JSContext *ctx = ef->ctx;
    TlrFrameState *fsp = ef->fsp;
    if (TLR_UNLIKELY(pc >= w->code_len))
        return -1;
    uint64_t inst = w->code[pc];
    if (TLR_UNLIKELY(pc + 1u + tbc_inst_ext_words(inst) > w->code_len))
        return -1;
    const uint64_t *extp = &w->code[pc + 1u];
    uint8_t op = TBC_INST_OP(inst);
    uint8_t sub = TBC_INST_SUB(inst);
    uint16_t dst = TBC_INST_DST(inst);
    uint16_t a = TBC_INST_A(inst);
    uint16_t b = TBC_INST_B(inst);

    switch (op) {
    case TBC_OP_ASSERT_STD_ITER:
        return JS_TalariaDefaultArrayIterOk(ctx) ? 0 : -1;

    case TBC_OP_DEOPT:
        return -1;

    case TBC_OP_RETURN: {
        int frc = tbc_flush_sroa_on_return(ef);
        if (TLR_UNLIKELY(frc != 0))
            return frc;
        if (ef->out_ret && dst == 0u && sub != TBC_TY_VOID)
            *ef->out_ret = tbc_read_reg_any(ef, sub, a);
        else if (ef->out_ret && dst != 0u && sub == TBC_TY_BOXED)
            ef->out_ret->val = JS_UNDEFINED;
        if (ef->out_caps && b > 0u) {
            for (uint16_t ci = 0; ci < b; ci++) {
                uint16_t creg = tbc_ext_u16(extp, ci);
                ef->out_caps[ci] = tbc_read_reg_any(ef, w->mut_cap_tys[ci], creg);
            }
        }
        return 2;
    }

    case TBC_OP_RETURN_AGG: {
        int frc = tbc_flush_sroa_on_return(ef);
        if (TLR_UNLIKELY(frc != 0))
            return frc;
        if (ef->out_agg) {
            for (uint8_t fi = 0; fi < sub; fi++) {
                uint16_t freg = tbc_ext_u16(extp, fi);
                ef->out_agg[fi] = tbc_read_reg_any(ef, w->agg_fields[fi].ty, freg);
            }
        }
        if (ef->out_caps && b > 0u) {
            for (uint16_t ci = 0; ci < b; ci++) {
                uint16_t creg = tbc_ext_u16(extp, (uint32_t)sub + ci);
                ef->out_caps[ci] = tbc_read_reg_any(ef, w->mut_cap_tys[ci], creg);
            }
        }
        return 2;
    }

    case TBC_OP_MOV_PTR:
        if (sub == 0u)
            ef->rs[dst] = ef->rs[a];
        else if (sub == 1u)
            ef->rst[dst] = ef->rst[a];
        else
            ef->rv[dst] = ef->rv[a];
        return 0;

    case TBC_OP_BOX_VAL: {
        JSValue bv = tbc_box_owned_any(ctx, fsp, sub, tbc_read_reg_any(ef, sub, a));
        if (TLR_UNLIKELY(JS_IsException(bv)))
            return 1;
        if (JS_VALUE_HAS_REF_COUNT(bv) && TLR_UNLIKELY(!tlr_frame_keep_val(fsp, bv))) {
            JS_FreeValue(ctx, bv);
            return -1;
        }
        ef->rv[dst] = bv;
        return 0;
    }

    case TBC_OP_CONST_SPECIAL:
        if (sub == 0u)
            ef->rv[dst] = JS_NULL;
        else if (sub == 1u)
            ef->rv[dst] = JS_UNDEFINED;
        else if (sub == 2u)
            ef->rst[dst] = NULL;
        else if (sub == 3u)
            ef->rs[dst] = NULL;
        else if (sub == 4u)
            ef->rv[dst] = ef->ts->cur_rt->global_obj;
        else if (sub == 5u)
            ef->rv[dst] = ef->ts->cur_rt->global_var_obj;
        else
            ef->rst[dst] = &__tlr_undef_sentinel_str;
        return 0;

    case TBC_OP_CONST_STR:
        if (TLR_UNLIKELY(a >= img->n_strs))
            return -1;
        ef->rst[dst] = &img->cstrs[a];
        return 0;

    case TBC_OP_TO_BOOL:
        switch (sub) {
        case 0u:
            ef->ri[dst] = (ef->ri[a] != 0) ? 1 : 0;
            return 0;
        case 1u:
            ef->ri[dst] = (ef->rf[a] != 0.0 && !isnan(ef->rf[a])) ? 1 : 0;
            return 0;
        case 2u:
            ef->ri[dst] = (ef->rst[a] != NULL && ef->rst[a]->len != 0u) ? 1 : 0;
            return 0;
        case 3u:
            ef->ri[dst] = (ef->rs[a] != NULL) ? 1 : 0;
            return 0;
        case 4u:
            ef->ri[dst] = (JS_VALUE_GET_TAG(ef->rv[a]) == JS_TAG_OBJECT) ? 1 : 0;
            return 0;
        case 5u: {
            int tb = JS_ToBool(ctx, ef->rv[a]);
            if (TLR_UNLIKELY(tb < 0))
                return -1;
            ef->ri[dst] = tb ? 1 : 0;
            return 0;
        }
        default:
            ef->ri[dst] = 0;
            return 0;
        }

    case TBC_OP_UNARY_F64:
        ef->rf[dst] = -ef->rf[a];
        return 0;

    case TBC_OP_UNARY_I32: {
        int32_t v = ef->ri[a];
        if (sub == 0u)
            ef->ri[dst] = (v == 0) ? 1 : 0;
        else if (sub == 1u)
            ef->ri[dst] = ~v;
        else if (sub == 3u)
            ef->ri[dst] = (int32_t)(0u - (uint32_t)v);
        else {
            if (TLR_UNLIKELY(v == 0 || v == INT32_MIN))
                return -1;
            ef->ri[dst] = -v;
        }
        return 0;
    }

    case TBC_OP_F64_TO_I32: {
        double d = ef->rf[a];
        int32_t i = tlr_f64_to_i32(d);
        if (sub == 1u && TLR_UNLIKELY((double)i != d || i < 0))
            return -1;
        ef->ri[dst] = i;
        return 0;
    }

    case TBC_OP_I32_OVF: {
        int32_t l = ef->ri[a], r = ef->ri[b];
        if (sub == 3u) {
            if (TLR_UNLIKELY(r == 0 || l <= 0))
                return -1;
            ef->ri[dst] = l % r;
            return 0;
        }
        int64_t t = (sub == 0u)   ? ((int64_t)l + (int64_t)r)
                    : (sub == 1u) ? ((int64_t)l - (int64_t)r)
                                  : ((int64_t)l * (int64_t)r);
        if (TLR_UNLIKELY(t < INT32_MIN || t > INT32_MAX ||
                         (sub == 2u && t == 0 && (l < 0 || r < 0))))
            return -1;
        ef->ri[dst] = (int32_t)t;
        return 0;
    }

    case TBC_OP_F64_BIN:
        if (sub == 0u)
            ef->rf[dst] = ef->rf[a] + ef->rf[b];
        else if (sub == 1u)
            ef->rf[dst] = ef->rf[a] - ef->rf[b];
        else if (sub == 2u)
            ef->rf[dst] = ef->rf[a] * ef->rf[b];
        else if (sub == 3u)
            ef->rf[dst] = ef->rf[a] / ef->rf[b];
        else
            ef->rf[dst] = tlr_js_fmod(ef->rf[a], ef->rf[b]);
        return 0;

    case TBC_OP_MATH: {
        if (sub == TBC_MATH_CLZ32) {
            uint32_t u = (uint32_t)ef->ri[a];
            ef->ri[dst] = u ? tlr_clz32(u) : 32;
            return 0;
        }
        double x = ef->rf[a];
        switch (sub) {
        case TBC_MATH_ABS:
            ef->rf[dst] = fabs(x);
            return 0;
        case TBC_MATH_SIGN:
            ef->rf[dst] = (isnan(x) || x == 0.0) ? x : (x > 0.0 ? 1.0 : -1.0);
            return 0;
        case TBC_MATH_FROUND:
            ef->rf[dst] = (double)(float)x;
            return 0;
        case TBC_MATH_ROUND:
            ef->rf[dst] = tlr_js_round(x);
            return 0;
        case TBC_MATH_FLOOR:
            ef->rf[dst] = floor(x);
            return 0;
        case TBC_MATH_CEIL:
            ef->rf[dst] = ceil(x);
            return 0;
        case TBC_MATH_TRUNC:
            ef->rf[dst] = trunc(x);
            return 0;
        case TBC_MATH_SQRT:
            ef->rf[dst] = sqrt(x);
            return 0;
        case TBC_MATH_SIN:
            ef->rf[dst] = sin(x);
            return 0;
        case TBC_MATH_COS:
            ef->rf[dst] = cos(x);
            return 0;
        case TBC_MATH_TAN:
            ef->rf[dst] = tan(x);
            return 0;
        case TBC_MATH_ASIN:
            ef->rf[dst] = asin(x);
            return 0;
        case TBC_MATH_ACOS:
            ef->rf[dst] = acos(x);
            return 0;
        case TBC_MATH_ATAN:
            ef->rf[dst] = atan(x);
            return 0;
        case TBC_MATH_EXP:
            ef->rf[dst] = exp(x);
            return 0;
        case TBC_MATH_EXPM1:
            ef->rf[dst] = expm1(x);
            return 0;
        case TBC_MATH_LOG:
            ef->rf[dst] = log(x);
            return 0;
        case TBC_MATH_LOG2:
            ef->rf[dst] = log2(x);
            return 0;
        case TBC_MATH_LOG10:
            ef->rf[dst] = log10(x);
            return 0;
        case TBC_MATH_LOG1P:
            ef->rf[dst] = log1p(x);
            return 0;
        case TBC_MATH_CBRT:
            ef->rf[dst] = cbrt(x);
            return 0;
        case TBC_MATH_SINH:
            ef->rf[dst] = sinh(x);
            return 0;
        case TBC_MATH_COSH:
            ef->rf[dst] = cosh(x);
            return 0;
        case TBC_MATH_TANH:
            ef->rf[dst] = tanh(x);
            return 0;
        case TBC_MATH_ASINH:
            ef->rf[dst] = asinh(x);
            return 0;
        case TBC_MATH_ACOSH:
            ef->rf[dst] = acosh(x);
            return 0;
        case TBC_MATH_ATANH:
            ef->rf[dst] = atanh(x);
            return 0;
        case TBC_MATH_MIN:
        case TBC_MATH_MAX: {
            double y = ef->rf[b];
            if (TLR_UNLIKELY(isnan(x) || isnan(y))) {
                ef->rf[dst] = NAN;
            } else if (TLR_UNLIKELY(x == 0.0 && y == 0.0)) {
                ef->rf[dst] = (sub == TBC_MATH_MIN) ? ((signbit(x) || signbit(y)) ? -0.0 : 0.0)
                                                    : ((signbit(x) && signbit(y)) ? -0.0 : 0.0);
            } else {
                ef->rf[dst] = (sub == TBC_MATH_MIN) ? (x < y ? x : y) : (x > y ? x : y);
            }
            return 0;
        }
        case TBC_MATH_POW:
            ef->rf[dst] = pow(x, ef->rf[b]);
            return 0;
        case TBC_MATH_ATAN2:
            ef->rf[dst] = atan2(x, ef->rf[b]);
            return 0;
        case TBC_MATH_HYPOT:
            ef->rf[dst] = hypot(x, ef->rf[b]);
            return 0;
        default:
            return -1;
        }
    }

    case TBC_OP_PRED:
        switch (sub) {
        case 0u:
            ef->ri[dst] = isnan(ef->rf[a]) ? 1 : 0;
            return 0;
        case 1u:
            ef->ri[dst] = isfinite(ef->rf[a]) ? 1 : 0;
            return 0;
        case 2u:
            ef->ri[dst] = (isfinite(ef->rf[a]) && floor(ef->rf[a]) == ef->rf[a]) ? 1 : 0;
            return 0;
        case 3u:
            ef->ri[dst] = (isfinite(ef->rf[a]) && floor(ef->rf[a]) == ef->rf[a] &&
                           fabs(ef->rf[a]) <= 9007199254740991.0)
                              ? 1
                              : 0;
            return 0;
        case 4u:
            ef->ri[dst] = (ef->rs[a] != NULL && ((ef->rs[a]->kind >= TLR_SEQ_FASTARRAY_RO &&
                                                  ef->rs[a]->kind <= TLR_SEQ_FASTARRAY_JSVAL) ||
                                                 ef->rs[a]->kind == TLR_SEQ_LOCAL_ARR ||
                                                 ef->rs[a]->kind == TLR_SEQ_NEW_ARR))
                              ? 1
                              : 0;
            return 0;
        case 5u:
            ef->ri[dst] =
                (JS_VALUE_GET_TAG(ef->rv[a]) == JS_TAG_OBJECT && JS_IsArray(ef->rv[a])) ? 1 : 0;
            return 0;
        case 6u: {
            uint16_t obj_sid = tbc_ext_u16(extp, 0);
            ef->rst[dst] = (ef->rst[a] != NULL) ? &img->cstrs[b] : &img->cstrs[obj_sid];
            return 0;
        }
        case 7u: {
            uint16_t obj_sid = tbc_ext_u16(extp, 0);
            uint16_t undef_sid = tbc_ext_u16(extp, 1);
            int vtag = JS_VALUE_GET_TAG(ef->rv[a]);
            if (vtag == JS_TAG_UNDEFINED && undef_sid < img->n_strs) {
                ef->rst[dst] = &img->cstrs[undef_sid];
                return 0;
            }
            bool is_fn = (vtag == JS_TAG_OBJECT && JS_IsFunction(ctx, ef->rv[a]));
            ef->rst[dst] = is_fn ? &img->cstrs[b] : &img->cstrs[obj_sid];
            return 0;
        }
        default:
            return -1;
        }

    case TBC_OP_CMP_REF:
        if (sub <= 1u) {
            int eq = tlr_str_eq(ef->rst[a], ef->rst[b]);
            ef->ri[dst] = (sub == 0u) ? eq : !eq;
            return 0;
        } else if (sub <= 5u) {
            if (TLR_UNLIKELY(!ef->rst[a] || !ef->rst[b] ||
                             ((ef->rst[a]->is_wide | ef->rst[b]->is_wide) & 0x80u) != 0u))
                return -1;
            int c = tlr_str_cmp(ef->rst[a], ef->rst[b]);
            ef->ri[dst] = (sub == 2u)   ? (c < 0)
                          : (sub == 3u) ? (c <= 0)
                          : (sub == 4u) ? (c > 0)
                                        : (c >= 0);
            return 0;
        } else if (sub <= 7u) {
            ef->ri[dst] = (sub == 6u) ? (ef->rst[a] == NULL) : (ef->rst[a] != NULL);
            return 0;
        } else if (sub <= 9u) {
            void *pa =
                (JS_VALUE_GET_TAG(ef->rv[a]) == JS_TAG_OBJECT) ? JS_VALUE_GET_PTR(ef->rv[a]) : NULL;
            void *pb =
                (JS_VALUE_GET_TAG(ef->rv[b]) == JS_TAG_OBJECT) ? JS_VALUE_GET_PTR(ef->rv[b]) : NULL;
            ef->ri[dst] = (sub == 8u) ? (pa == pb) : (pa != pb);
            return 0;
        } else if (sub <= 11u) {
            bool is_null = (JS_VALUE_GET_TAG(ef->rv[a]) == JS_TAG_NULL);
            ef->ri[dst] = (sub == 10u) ? is_null : !is_null;
            return 0;
        } else if (sub <= 13u) {
            if (TLR_UNLIKELY((ef->rs[a] && ef->rs[a]->kind == TLR_SEQ_STRING) ||
                             (ef->rs[b] && ef->rs[b]->kind == TLR_SEQ_STRING)))
                return -1;
            void *qa = ef->rs[a] ? ef->rs[a]->obj_identity : NULL;
            void *qb = ef->rs[b] ? ef->rs[b]->obj_identity : NULL;
            ef->ri[dst] = (sub == 12u) ? (qa == qb) : (qa != qb);
            return 0;
        } else if (sub <= 15u) {
            ef->ri[dst] = (sub == 14u) ? (ef->rs[a] == NULL) : (ef->rs[a] != NULL);
            return 0;
        } else if (sub <= 17u) {
            int tg = JS_VALUE_GET_TAG(ef->rv[a]);
            bool is_nullish = (tg == JS_TAG_NULL || tg == JS_TAG_UNDEFINED);
            ef->ri[dst] = (sub == 16u) ? is_nullish : !is_nullish;
            return 0;
        } else if (sub <= 19u) {
            JSValue va = ef->rv[a], vb = ef->rv[b];
            int ta = JS_VALUE_GET_TAG(va), tb = JS_VALUE_GET_TAG(vb);
            bool eq = false;
            if (ta == JS_TAG_INT && tb == JS_TAG_INT) {
                eq = (JS_VALUE_GET_INT(va) == JS_VALUE_GET_INT(vb));
            } else if ((ta == JS_TAG_INT || JS_TAG_IS_FLOAT64(ta)) &&
                       (tb == JS_TAG_INT || JS_TAG_IS_FLOAT64(tb))) {
                double da =
                    (ta == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(va) : JS_VALUE_GET_FLOAT64(va);
                double db =
                    (tb == JS_TAG_INT) ? (double)JS_VALUE_GET_INT(vb) : JS_VALUE_GET_FLOAT64(vb);
                eq = (da == db);
            } else if (ta == tb) {
                if (ta == JS_TAG_NULL || ta == JS_TAG_UNDEFINED) {
                    eq = true;
                } else if (ta == JS_TAG_BOOL) {
                    eq = (JS_VALUE_GET_BOOL(va) == JS_VALUE_GET_BOOL(vb));
                } else if (ta == JS_TAG_STRING) {
                    if (JS_VALUE_GET_PTR(va) == JS_VALUE_GET_PTR(vb)) {
                        eq = true;
                    } else {
                        TlrStrDesc *sa = tlr_bind_str(ctx, fsp, va);
                        TlrStrDesc *sb = tlr_bind_str(ctx, fsp, vb);
                        eq = (sa && sb) ? (tlr_str_eq(sa, sb) != 0) : false;
                    }
                } else {
                    eq = (JS_VALUE_GET_PTR(va) == JS_VALUE_GET_PTR(vb));
                }
            }
            ef->ri[dst] = (sub == 18u) ? eq : !eq;
            return 0;
        } else if (sub <= 21u) {
            bool is_u = (JS_VALUE_GET_TAG(ef->rv[a]) == JS_TAG_UNDEFINED);
            ef->ri[dst] = (sub == 20u) ? is_u : !is_u;
            return 0;
        } else if (sub <= 23u) {
            bool is_u = (ef->rst[a] == &__tlr_undef_sentinel_str);
            ef->ri[dst] = (sub == 22u) ? is_u : !is_u;
            return 0;
        } else {
            bool is_nu = (ef->rst[a] == NULL || ef->rst[a] == &__tlr_undef_sentinel_str);
            ef->ri[dst] = (sub == 24u) ? is_nu : !is_nu;
            return 0;
        }

    case TBC_OP_GET_LEN:
        if (sub == 0u) {
            TlrSeqDesc *s = ef->rs[a];
            if (TLR_UNLIKELY(!s))
                return -1;
            ef->ri[dst] = (int32_t)s->cur_len;
        } else {
            TlrStrDesc *st = ef->rst[a];
            if (TLR_UNLIKELY(!st || st->is_wide == 0xFFu))
                return -1;
            ef->ri[dst] = (int32_t)st->len;
        }
        return 0;

    case TBC_OP_SEQ_GET: {
        TlrSeqDesc *s = ef->rs[a];
        int32_t idx = ef->ri[b];
        if (sub == 0u)
            return tlr_seq_get_i32_bit_cached(ctx, s, idx, &ef->ri[dst]) ? 0 : -1;
        if (sub == 1u)
            return tlr_seq_get_f64_cached(ctx, s, idx, &ef->rf[dst]) ? 0 : -1;
        if (sub == 2u)
            return tlr_seq_get_obj(ctx, fsp, s, idx, &ef->rv[dst]) ? 0 : -1;
        if (sub == 3u)
            return tlr_seq_get_any(ctx, s, idx, &ef->rv[dst]) ? 0 : -1;
        if (sub == 4u)
            return tlr_seq_get_str(ctx, fsp, s, idx, &ef->rst[dst]) ? 0 : -1;
        if (sub == 21u)
            return tlr_seq_get_str_coerce(ctx, fsp, s, idx, &ef->rst[dst]) ? 0 : -1;
        uint8_t fl = (uint8_t)(sub - 5u);
        TlrSeqDesc *sub_s = tlr_seq_get_subseq(ctx, fsp, s, idx, fl & 1u, (fl >> 1) & 1u,
                                               (fl >> 2) & 1u, (fl >> 3) & 1u);
        if (TLR_UNLIKELY(!sub_s))
            return -1;
        ef->rs[dst] = sub_s;
        return 0;
    }

    case TBC_OP_SEQ_SET: {
        if (TLR_UNLIKELY(dst >= w->n_seq || a >= w->n_i32))
            return -1;
        TlrSeqDesc *s = ef->rs[dst];
        int32_t idx = ef->ri[a];
        if (sub == 0u)
            return (b < w->n_i32 && tlr_seq_set_i32_cached(ctx, fsp, s, idx, ef->ri[b])) ? 0 : -1;
        if (sub == 1u)
            return (b < w->n_f64 && tlr_seq_set_f64_cached(ctx, fsp, s, idx, ef->rf[b])) ? 0 : -1;
        if (sub == 2u)
            return (b < w->n_val && tlr_seq_set_any(ctx, s, idx, ef->rv[b])) ? 0 : -1;
        if (sub == 3u)
            return (b < w->n_str &&
                    tlr_seq_set_any_owned(ctx, s, idx, tlr_dup_str_desc(ctx, fsp, ef->rst[b])))
                       ? 0
                       : -1;
        if (sub == 4u) {
            if (TLR_UNLIKELY(b >= w->n_seq))
                return -1;
            TbcAnyVal sv;
            sv.seq = ef->rs[b];
            return tlr_seq_set_any_owned(ctx, s, idx, tbc_box_owned_any(ctx, fsp, TBC_TY_SEQ, sv))
                       ? 0
                       : -1;
        }
        if (sub == 5u)
            return (b < w->n_i32 &&
                    tlr_seq_set_any_owned(ctx, s, idx, JS_NewBool(ctx, ef->ri[b] != 0)))
                       ? 0
                       : -1;
        if (sub == 6u)
            return tlr_seq_pop_last(ctx, fsp, s, idx) ? 0 : -1;
        return -1;
    }

    case TBC_OP_STR_OP:
        switch (sub) {
        case TBC_STR_CHAR_CODE_I32:
            if (TLR_UNLIKELY(!ef->rst[a] || (ef->rst[a]->is_wide & 0x80u) != 0u ||
                             !tlr_str_char_code_at(ef->rst[a], ef->ri[b], &ef->ri[dst])))
                return -1;
            return 0;
        case TBC_STR_CHAR_CODE_OOB_NEG1:
            if (TLR_UNLIKELY(!ef->rst[a] || (ef->rst[a]->is_wide & 0x80u) != 0u))
                return -1;
            if (!tlr_str_char_code_at(ef->rst[a], ef->ri[b], &ef->ri[dst]))
                ef->ri[dst] = -1;
            return 0;
        case TBC_STR_CHAR_CODE_F64:
            if (TLR_UNLIKELY(!ef->rst[a] ||
                             !tlr_str_char_code_at_fidx(ef->rst[a], ef->rf[b], &ef->ri[dst])))
                return -1;
            return 0;
        case TBC_STR_CODE_POINT_AT:
            if (TLR_UNLIKELY(!ef->rst[a] || ef->rst[a]->is_wide == 0xFFu ||
                             !tlr_str_code_point_at(ef->rst[a], ef->rf[b], &ef->ri[dst])))
                return -1;
            return 0;
        case TBC_STR_CHAR_AT:
            if (TLR_UNLIKELY(!ef->rst[a] || ef->rst[a]->is_wide == 0xFFu))
                return -1;
            ef->rst[dst] = tlr_str_char_at(ef->rst[a], ef->rf[b]);
            return ef->rst[dst] ? 0 : -1;
        case TBC_STR_ELEM_AT:
            ef->rst[dst] = tlr_str_elem_at(ef->rst[a], ef->ri[b]);
            return ef->rst[dst] ? 0 : -1;
        case TBC_STR_FROM_I32:
            if (TLR_UNLIKELY(a >= w->n_i32 || dst >= w->n_str))
                return -1;
            ef->rst[dst] = tlr_str_from_i32(ef->ri[a]);
            return ef->rst[dst] ? 0 : -1;
        case TBC_STR_FROM_F64:
            if (TLR_UNLIKELY(a >= w->n_f64 || dst >= w->n_str))
                return -1;
            ef->rst[dst] = tlr_str_from_f64(ctx, fsp, ef->rf[a]);
            return ef->rst[dst] ? 0 : -1;
        case TBC_STR_FROM_BOOL:
            if (TLR_UNLIKELY(a >= w->n_i32 || dst >= w->n_str))
                return -1;
            ef->rst[dst] = (ef->ri[a] != 0) ? &__tlr_true_str : &__tlr_false_str;
            return 0;
        case TBC_STR_NONNULL:
            if (TLR_UNLIKELY(a >= w->n_str || dst >= w->n_str))
                return -1;
            ef->rst[dst] =
                !ef->rst[a] ? &__tlr_null_str
                            : (ef->rst[a]->is_wide == 0xFFu ? &__tlr_undef_word_str : ef->rst[a]);
            return 0;
        case TBC_STR_RADIX_I32:
            if (TLR_UNLIKELY(a >= w->n_i32 || b >= w->n_i32 || dst >= w->n_str))
                return -1;
            ef->rst[dst] = tlr_str_from_i32_radix(ctx, ef->ri[a], ef->ri[b]);
            return ef->rst[dst] ? 0 : -1;
        case TBC_STR_RADIX_F64:
            if (TLR_UNLIKELY(a >= w->n_f64 || b >= w->n_i32 || dst >= w->n_str))
                return -1;
            ef->rst[dst] = tlr_str_from_f64_radix(ctx, fsp, ef->rf[a], ef->ri[b]);
            return ef->rst[dst] ? 0 : -1;
        case TBC_STR_FROM_CHAR_CODE:
            ef->rst[dst] = tlr_str_from_char_code(ef->ri[a]);
            return ef->rst[dst] ? 0 : -1;
        case TBC_STR_CONCAT:
            ef->rst[dst] = tlr_str_concat(ef->rst[a], ef->rst[b]);
            return ef->rst[dst] ? 0 : -1;
        case TBC_STR_SLICE:
        case TBC_STR_SUBSTRING: {
            if (TLR_UNLIKELY(!ef->rst[a] || ef->rst[a]->is_wide == 0xFFu))
                return -1;
            uint16_t has_end = tbc_ext_u16(extp, 0);
            uint16_t end_reg = tbc_ext_u16(extp, 1);
            double end_v = has_end ? ef->rf[end_reg] : 0.0;
            ef->rst[dst] = (sub == TBC_STR_SLICE)
                               ? tlr_str_slice(ef->rst[a], ef->rf[b], (int)has_end, end_v)
                               : tlr_str_substring(ef->rst[a], ef->rf[b], (int)has_end, end_v);
            return ef->rst[dst] ? 0 : -1;
        }
        case TBC_STR_INDEX_OF:
        case TBC_STR_LAST_INDEX_OF: {
            if (TLR_UNLIKELY(!ef->rst[a] || !ef->rst[b] ||
                             ((ef->rst[a]->is_wide | ef->rst[b]->is_wide) & 0x80u) != 0u))
                return -1;
            uint16_t has_pos = tbc_ext_u16(extp, 0);
            uint16_t pos_reg = tbc_ext_u16(extp, 1);
            double pos_v = has_pos ? ef->rf[pos_reg] : 0.0;
            ef->ri[dst] = tlr_str_find(ef->rst[a], ef->rst[b], (int)has_pos, pos_v,
                                       sub == TBC_STR_LAST_INDEX_OF ? 1 : 0);
            return 0;
        }
        case TBC_STR_STARTS_WITH:
        case TBC_STR_ENDS_WITH:
        case TBC_STR_INCLUDES: {
            if (TLR_UNLIKELY(!ef->rst[a] || !ef->rst[b] ||
                             ((ef->rst[a]->is_wide | ef->rst[b]->is_wide) & 0x80u) != 0u))
                return -1;
            uint16_t has_pos = tbc_ext_u16(extp, 0);
            uint16_t pos_reg = tbc_ext_u16(extp, 1);
            double pos_v = has_pos ? ef->rf[pos_reg] : 0.0;
            int mode = (sub == TBC_STR_STARTS_WITH) ? 0 : (sub == TBC_STR_ENDS_WITH) ? 1 : 2;
            ef->ri[dst] = tlr_str_match_sub(ef->rst[a], ef->rst[b], (int)has_pos, pos_v, mode);
            return 0;
        }
        case TBC_STR_JOIN: {
            if (TLR_UNLIKELY(a >= w->n_seq || b >= w->n_str || dst >= w->n_str))
                return -1;
            ef->rst[dst] = tlr_str_join_seq(ctx, fsp, ef->ts->cur_rt, ef->rs[a], ef->rst[b]);
            return ef->rst[dst] ? 0 : -1;
        }
        default:
            return -1;
        }

    case TBC_OP_GET_PROP: {
        JSValue obj = ef->rv[a];
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
            return -1;
        uint16_t pic_idx = tbc_ext_u16(extp, 0);
        uint16_t seq_fl = tbc_ext_u16(extp, 1);
        JSValue pv;
        int rc = tlr_frame_get_prop_ic_flags(ctx, fsp, obj, img->atoms[b], &ef->pics[pic_idx],
                                             seq_fl, &pv);
        if (TLR_UNLIKELY(rc <= 0))
            return (rc < 0) ? 1 : -1;
        if (sub == TBC_TY_SEQ) {
            if ((seq_fl & 1u) && JS_VALUE_GET_TAG(pv) == JS_TAG_NULL) {
                ef->rs[dst] = NULL;
            } else {
                TlrSeqDesc *sq = tlr_bind_seq(ctx, fsp, pv, seq_fl & 1u, (seq_fl >> 1) & 1u,
                                              (seq_fl >> 2) & 1u, (seq_fl >> 3) & 1u);
                if (TLR_UNLIKELY(!sq))
                    return -1;
                ef->rs[dst] = sq;
            }
        } else if (sub == TBC_TY_STR) {
            if (JS_VALUE_GET_TAG(pv) == JS_TAG_NULL) {
                ef->rst[dst] = NULL;
            } else if ((seq_fl & TBC_PROP_COERCE_STR) != 0u && JS_IsUndefined(pv)) {
                ef->rst[dst] = &__tlr_undef_sentinel_str;
            } else {
                TlrStrDesc *sd = ((seq_fl & TBC_PROP_COERCE_STR) != 0u)
                                     ? tlr_bind_str_or_prim(ctx, fsp, pv)
                                     : tlr_bind_str(ctx, fsp, pv);
                if (TLR_UNLIKELY(!sd))
                    return -1;
                ef->rst[dst] = sd;
            }
        } else if (sub == TBC_TY_BOXED) {
            ef->rv[dst] = pv;
        } else if (sub == TBC_TY_PLAIN_OBJ) {
            if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(pv))))
                return -1;
            ef->rv[dst] = pv;
        } else if (sub == TBC_TY_BOOL) {
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(pv) != JS_TAG_BOOL))
                return -1;
            ef->ri[dst] = JS_VALUE_GET_BOOL(pv);
        } else if (sub == TBC_TY_I32) {
            if (TLR_UNLIKELY(!tlr_try_unbox_i32(pv, &ef->ri[dst])))
                return -1;
        } else {
            if (TLR_UNLIKELY(!tlr_try_unbox_f64(pv, &ef->rf[dst])))
                return -1;
        }
        return 0;
    }

    case TBC_OP_SET_PROP: {
        JSValue obj = ef->rv[dst];
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
            return -1;
        uint16_t pic_idx = tbc_ext_u16(extp, 0);
        uint16_t set_fl = tbc_ext_u16(extp, 1);
        JSValue bval = tbc_box_owned_any(ctx, fsp, sub, tbc_read_reg_any(ef, sub, a));
        int drc = tlr_fast_set_prop_val_ex(ctx, fsp, obj, img->atoms[b], &ef->pics[pic_idx],
                                           (set_fl & 1u) != 0u, bval);
        if (TLR_UNLIKELY(drc <= 0))
            return (drc < 0) ? 1 : -1;
        return 0;
    }

    case TBC_OP_SROA_LOAD: {
        const TbcSroaDesc *sd = &w->sroa_descs[a];
        if (TLR_UNLIKELY(ef->sroa_st[a] == 0u)) {
            JSValue obj = ef->rv[sd->obj_reg];
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
                return -1;
            JSValue pv;
            int rc = tlr_frame_get_prop_ic(ctx, fsp, obj, img->atoms[sd->atom_idx],
                                           &ef->pics[sd->pic_idx], &pv);
            if (TLR_UNLIKELY(rc <= 0))
                return (rc < 0) ? 1 : -1;
            if (sd->val_ty == TBC_TY_F64) {
                if (TLR_UNLIKELY(!tlr_try_unbox_f64(pv, &ef->sroa_vals[a].f64)))
                    return -1;
            } else if (sd->val_ty == TBC_TY_I32) {
                if (TLR_UNLIKELY(!tlr_try_unbox_i32(pv, &ef->sroa_vals[a].i32)))
                    return -1;
            } else if (sd->val_ty == TBC_TY_BOOL) {
                if (TLR_UNLIKELY(JS_VALUE_GET_TAG(pv) != JS_TAG_BOOL))
                    return -1;
                ef->sroa_vals[a].i32 = JS_VALUE_GET_BOOL(pv);
            } else if (sd->val_ty == TBC_TY_STR) {
                if (JS_VALUE_GET_TAG(pv) == JS_TAG_NULL) {
                    ef->sroa_vals[a].str = NULL;
                } else {
                    TlrStrDesc *st = tlr_bind_str(ctx, fsp, pv);
                    if (TLR_UNLIKELY(!st))
                        return -1;
                    ef->sroa_vals[a].str = st;
                }
            } else if (sd->val_ty == TBC_TY_BOXED) {
                ef->sroa_vals[a].val = pv;
            } else {
                if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(pv))))
                    return -1;
                ef->sroa_vals[a].val = pv;
            }
            ef->sroa_st[a] = 1u;
        }
        tbc_write_reg_any(ef, sd->val_ty, dst, ef->sroa_vals[a]);
        return 0;
    }

    case TBC_OP_SROA_STORE: {
        const TbcSroaDesc *sd = &w->sroa_descs[dst];
        if (TLR_UNLIKELY(ef->sroa_st[dst] != 2u)) {
            JSValue obj = ef->rv[sd->obj_reg];
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT ||
                             !tlr_ic_verify_own_writable(obj, img->atoms[sd->atom_idx],
                                                         &ef->pics[sd->pic_idx])))
                return -1;
            ef->sroa_st[dst] = 2u;
        }
        ef->sroa_vals[dst] = tbc_read_reg_any(ef, sd->val_ty, a);
        return 0;
    }

    case TBC_OP_CALL_WORKER: {
        if (TLR_UNLIKELY(a >= img->n_workers || b > 32u))
            return -1;
        TbcWorker *cw = &img->workers[a];
        TbcAnyVal cargs[32];
        for (uint16_t ix = 0; ix < b; ix++) {
            uint16_t areg = tbc_ext_u16(extp, ix);
            cargs[ix] = tbc_read_reg_any(ef, cw->params[ix].ty, areg);
        }
        TbcAnyVal cret;
        memset(&cret, 0, sizeof(cret));
        int crc = tbc_exec_worker(ctx, fsp, ef->iters_acc, img, cw, cargs, &cret, NULL, NULL,
                                  ef->rec_depth);
        if (TLR_UNLIKELY(crc != 0))
            return (crc > 0) ? 1 : -1;
        if (sub != 0u)
            tbc_write_reg_any(ef, cw->ret_ty, dst, cret);
        return 0;
    }

    case TBC_OP_CALL_CMP: {
        int32_t cid_val = ef->ri[a];
        int32_t local_cid = cid_val - (int32_t)img->cid_base;
        if (TLR_UNLIKELY(local_cid <= 0 || (uint32_t)local_cid > img->n_cmps))
            return -1;
        const TbcCmpEntry *ce = &img->cmps[local_cid - 1];
        if (TLR_UNLIKELY(ce->worker_idx < 0 || (uint32_t)ce->worker_idx >= img->n_workers))
            return -1;

        uint16_t a2_reg = tbc_ext_u16(extp, 0);
        uint8_t ty1 = (uint8_t)tbc_ext_u16(extp, 1);
        uint8_t ty2 = (uint8_t)tbc_ext_u16(extp, 2);

        TbcAnyVal cargs[2];
        if (ce->arity == 2u && (ty1 == TBC_TY_PLAIN_OBJ || ty1 == TBC_TY_BOXED) &&
            (ty2 == TBC_TY_PLAIN_OBJ || ty2 == TBC_TY_BOXED) && ce->p0_ty == TBC_TY_PLAIN_OBJ &&
            ce->p1_ty == TBC_TY_PLAIN_OBJ) {
            cargs[0].val = ef->rv[b];
            cargs[1].val = ef->rv[a2_reg];
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(cargs[0].val) != JS_TAG_OBJECT ||
                             JS_VALUE_GET_TAG(cargs[1].val) != JS_TAG_OBJECT))
                return -1;
        } else {
            JSValue jv[2];
            uint8_t tys[2] = {ty1, ty2};
            uint16_t regs[2] = {b, a2_reg};
            for (int k = 0; k < 2; k++) {
                if (tys[k] == TBC_TY_BOXED || tys[k] == TBC_TY_PLAIN_OBJ)
                    jv[k] = ef->rv[regs[k]];
                else if (tys[k] == TBC_TY_NULL)
                    jv[k] = JS_NULL;
                else if (tys[k] == TBC_TY_I32)
                    jv[k] = JS_NewInt32(ctx, ef->ri[regs[k]]);
                else if (tys[k] == TBC_TY_BOOL)
                    jv[k] = JS_NewBool(ctx, ef->ri[regs[k]]);
                else
                    jv[k] = JS_NewFloat64(ctx, ef->rf[regs[k]]);
            }
            memset(cargs, 0, sizeof(cargs));
            if (ce->arity == 2u) {
                uint8_t ptys[2] = {ce->p0_ty, ce->p1_ty};
                for (int k = 0; k < 2; k++) {
                    if (ptys[k] == TBC_TY_I32) {
                        if (TLR_UNLIKELY(!tlr_try_unbox_i32(jv[k], &cargs[k].i32)))
                            return -1;
                    } else if (ptys[k] == TBC_TY_F64) {
                        if (TLR_UNLIKELY(!tlr_try_unbox_f64(jv[k], &cargs[k].f64)))
                            return -1;
                    } else {
                        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(jv[k]) != JS_TAG_OBJECT))
                            return -1;
                        cargs[k].val = jv[k];
                    }
                }
            }
        }

        TbcAnyVal cret;
        memset(&cret, 0, sizeof(cret));
        int crc = tbc_exec_worker(ctx, fsp, ef->iters_acc, img, &img->workers[ce->worker_idx],
                                  cargs, &cret, NULL, NULL, ef->rec_depth);
        if (TLR_UNLIKELY(crc != 0))
            return (crc > 0) ? 1 : -1;
        ef->rf[dst] = (ce->ret_ty == TBC_TY_I32) ? (double)cret.i32 : cret.f64;
        return 0;
    }

    case TBC_OP_OBJ_ALLOC: {
        if (TLR_UNLIKELY(b > 16u || dst >= w->n_val))
            return -1;
        JSValue vals[16];
        if (sub == 0u) {
            if (TLR_UNLIKELY(a >= w->n_shape_ic))
                return -1;
            JSAtom atoms[16];
            for (uint16_t i = 0; i < b; i++) {
                uint16_t aidx = tbc_ext_u16(extp, i);
                uint16_t vreg = tbc_ext_u16(extp, (uint32_t)b + i);
                uint8_t vty = (uint8_t)tbc_ext_u16(extp, (uint32_t)b * 2u + i);
                if (TLR_UNLIKELY(aidx >= img->n_atoms || !tbc_reg_valid(w, vty, vreg))) {
                    for (uint16_t j = 0; j < i; j++)
                        JS_FreeValue(ctx, vals[j]);
                    return -1;
                }
                atoms[i] = img->atoms[aidx];
                vals[i] = tbc_box_owned_any(ctx, fsp, vty, tbc_read_reg_any(ef, vty, vreg));
                if (TLR_UNLIKELY(JS_IsException(vals[i]))) {
                    for (uint16_t j = 0; j < i; j++)
                        JS_FreeValue(ctx, vals[j]);
                    return 1;
                }
            }
            JSValue obj =
                (b == 0u) ? JS_NewObject(ctx)
                          : JS_TalariaNewShapedObject(ctx, &w->shape_tmpls[a], (int)b, atoms, vals);
            if (TLR_UNLIKELY(JS_IsException(obj)))
                return 1;
            if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, obj))) {
                JS_FreeValue(ctx, obj);
                return -1;
            }
            ef->rv[dst] = obj;
            return 0;
        }
        if (sub == 2u) {
            uint16_t ctor_reg = tbc_ext_u16(extp, 0);
            uint16_t proto_pic = tbc_ext_u16(extp, 1);
            if (TLR_UNLIKELY(a >= w->n_shape_ic || ctor_reg >= w->n_val || proto_pic >= w->n_pic))
                return -1;
            JSValue ctor_v = ef->rv[ctor_reg];
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(ctor_v) != JS_TAG_OBJECT))
                return -1;
            JSValue proto_v;
            int prc = tlr_frame_get_prop_ic(ctx, fsp, ctor_v, ef->ts->cur_rt->proto_atom,
                                            &ef->pics[proto_pic], &proto_v);
            if (TLR_UNLIKELY(prc <= 0))
                return (prc < 0) ? 1 : -1;
            int ptag = JS_VALUE_GET_TAG(proto_v);
            if (TLR_UNLIKELY(ptag != JS_TAG_OBJECT && ptag != JS_TAG_NULL))
                return -1;
            JSAtom atoms[16];
            for (uint16_t i = 0; i < b; i++) {
                uint16_t aidx = tbc_ext_u16(extp, 2u + i);
                uint16_t vreg = tbc_ext_u16(extp, 2u + (uint32_t)b + i);
                uint8_t vty = (uint8_t)tbc_ext_u16(extp, 2u + (uint32_t)b * 2u + i);
                if (TLR_UNLIKELY(aidx >= img->n_atoms || !tbc_reg_valid(w, vty, vreg))) {
                    for (uint16_t j = 0; j < i; j++)
                        JS_FreeValue(ctx, vals[j]);
                    return -1;
                }
                atoms[i] = img->atoms[aidx];
                vals[i] = tbc_box_owned_any(ctx, fsp, vty, tbc_read_reg_any(ef, vty, vreg));
                if (TLR_UNLIKELY(JS_IsException(vals[i]))) {
                    for (uint16_t j = 0; j < i; j++)
                        JS_FreeValue(ctx, vals[j]);
                    return 1;
                }
            }
            JSValue obj = JS_TalariaNewShapedObjectProto(ctx, &w->shape_tmpls[a], proto_v, (int)b,
                                                         atoms, vals);
            if (TLR_UNLIKELY(JS_IsException(obj)))
                return 1;
            if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, obj))) {
                JS_FreeValue(ctx, obj);
                return -1;
            }
            ef->rv[dst] = obj;
            return 0;
        }
        if (TLR_UNLIKELY(sub != 1u))
            return -1;
        for (uint16_t i = 0; i < b; i++) {
            uint16_t vreg = tbc_ext_u16(extp, i);
            uint8_t vty = (uint8_t)tbc_ext_u16(extp, (uint32_t)b + i);
            if (TLR_UNLIKELY(!tbc_reg_valid(w, vty, vreg))) {
                for (uint16_t j = 0; j < i; j++)
                    JS_FreeValue(ctx, vals[j]);
                return -1;
            }
            vals[i] = tbc_box_owned_any(ctx, fsp, vty, tbc_read_reg_any(ef, vty, vreg));
            if (TLR_UNLIKELY(JS_IsException(vals[i]))) {
                for (uint16_t j = 0; j < i; j++)
                    JS_FreeValue(ctx, vals[j]);
                return 1;
            }
        }
        JSValue tup = (b == 0u) ? JS_NewArray(ctx) : JS_NewArrayFrom(ctx, (int)b, vals);
        if (TLR_UNLIKELY(JS_IsException(tup)))
            return 1;
        if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, tup))) {
            JS_FreeValue(ctx, tup);
            return -1;
        }
        ef->rv[dst] = tup;
        return 0;
    }

    case TBC_OP_ARR_ALLOC: {
        if (sub == 2u) {
            uint16_t proto_pic = tbc_ext_u16(extp, 0);
            if (TLR_UNLIKELY(dst >= w->n_seq || a >= w->n_val || b >= w->n_shape_ic ||
                             proto_pic >= w->n_pic || __tlr_roseq_top >= TLR_ROSEQ_ARENA_CAP))
                return -1;
            JSValue ctor_v = ef->rv[a];
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(ctor_v) != JS_TAG_OBJECT))
                return -1;
            JSValue proto_v;
            int prc = tlr_frame_get_prop_ic(ctx, fsp, ctor_v, ef->ts->cur_rt->proto_atom,
                                            &ef->pics[proto_pic], &proto_v);
            if (TLR_UNLIKELY(prc <= 0))
                return (prc < 0) ? 1 : -1;
            JSValue arr = JS_TalariaNewSubArray(ctx, &w->shape_tmpls[b], ctor_v, proto_v,
                                                ef->ts->cur_rt->arr_push_atom);
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(arr) == JS_TAG_UNINITIALIZED))
                return -1;
            if (TLR_UNLIKELY(JS_IsException(arr)))
                return 1;
            if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, arr))) {
                JS_FreeValue(ctx, arr);
                return -1;
            }
            void *id2 = JS_VALUE_GET_PTR(arr);
            const uint8_t *p2 = (const uint8_t *)id2;
            if (TLR_UNLIKELY(!(p2[QJS_ABI_OFF_JSObject_flags] & 0x10u)))
                return -1;
            TlrSeqDesc *rs2 = &__tlr_roseq_arena[__tlr_roseq_top++];
            memset(rs2, 0, sizeof(*rs2));
            rs2->kind = TLR_SEQ_LOCAL_ARR;
            fsp->local_arr_roseq_end = __tlr_roseq_top;
            rs2->js_vals = *(JSValue *const *)(p2 + QJS_ABI_OFF_JSObject_u_array_u_values);
            rs2->obj = arr;
            rs2->obj_identity = id2;
            rs2->cap = *(const uint32_t *)(p2 + QJS_ABI_OFF_JSObject_u_array_u1);
            ef->rs[dst] = rs2;
            return 0;
        }
        if (sub == 1u) {
            uint8_t len_ty = (uint8_t)(b & 0xFFu);
            bool is_boxed = ((b >> 8) & 1u) != 0u;
            if (TLR_UNLIKELY(dst >= w->n_seq || !tbc_reg_valid(w, len_ty, a) ||
                             !tlr_array_proto_no_indices(ef->ts->cur_rt)))
                return -1;
            int32_t alen = 0;
            if (len_ty == TBC_TY_I32) {
                alen = ef->ri[a];
            } else if (len_ty == TBC_TY_F64) {
                double dl = ef->rf[a];
                if (TLR_UNLIKELY(!(dl >= 0.0 && dl <= 262144.0)))
                    return -1;
                alen = (int32_t)dl;
                if (TLR_UNLIKELY((double)alen != dl))
                    return -1;
            } else {
                return -1;
            }
            if (TLR_UNLIKELY(alen < 0 || alen > 262144))
                return -1;
            if (alen == 0) {
                if (TLR_UNLIKELY(__tlr_roseq_top >= TLR_ROSEQ_ARENA_CAP))
                    return -1;
                JSValue arr0 = JS_NewArray(ctx);
                if (TLR_UNLIKELY(JS_IsException(arr0)))
                    return 1;
                if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, arr0))) {
                    JS_FreeValue(ctx, arr0);
                    return -1;
                }
                void *id0 = JS_VALUE_GET_PTR(arr0);
                const uint8_t *p0 = (const uint8_t *)id0;
                if (TLR_UNLIKELY(!(p0[QJS_ABI_OFF_JSObject_flags] & 0x10u)))
                    return -1;
                TlrSeqDesc *rs0 = &__tlr_roseq_arena[__tlr_roseq_top++];
                memset(rs0, 0, sizeof(*rs0));
                rs0->kind = TLR_SEQ_LOCAL_ARR;
                fsp->local_arr_roseq_end = __tlr_roseq_top;
                rs0->js_vals = *(JSValue *const *)(p0 + QJS_ABI_OFF_JSObject_u_array_u_values);
                rs0->obj = arr0;
                rs0->obj_identity = id0;
                rs0->cap = *(const uint32_t *)(p0 + QJS_ABI_OFF_JSObject_u_array_u1);
                ef->rs[dst] = rs0;
                return 0;
            }
            JSValue arr = JS_NewArray(ctx);
            if (TLR_UNLIKELY(JS_IsException(arr)))
                return 1;
            if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, arr))) {
                JS_FreeValue(ctx, arr);
                return -1;
            }
            void *ident = JS_VALUE_GET_PTR(arr);
            uint8_t *pm = (uint8_t *)ident;
            if (TLR_UNLIKELY((pm[QJS_ABI_OFF_JSObject_flags] & 0x10u) == 0u))
                return -1;
            TlrSeqDesc *s = tlr_frame_alloc_seq(fsp);
            if (TLR_UNLIKELY(!s))
                return -1;
            JSValue *props0 = *(JSValue *const *)(pm + QJS_ABI_OFF_JSObject_prop);
            props0[0] = JS_NewInt32(ctx, alen);
            memset(s, 0, sizeof(*s));
            s->obj = arr;
            s->obj_identity = ident;
            s->init_len = 0u;
            s->cur_len = (uint32_t)alen;
            s->dirty_min = UINT32_MAX;
            s->dirty_max = 0u;
            s->direct_cap = TLR_DIRECT_CAP_UNPROBED;
            s->init_prop0_len = alen;
            if (is_boxed) {
                JSValue *nj = (JSValue *)malloc((size_t)alen * sizeof(JSValue));
                if (!nj) {
                    fsp->seq_count--;
                    return -1;
                }
                for (int32_t k = 0; k < alen; k++)
                    nj[k] = JS_UNINITIALIZED;
                s->jstage = nj;
                s->jstage_cap = (uint32_t)alen;
                s->kind = TLR_SEQ_NEW_ARR;
            } else {
                if (!tlr_alloc_rw_buf(s, (uint32_t)alen)) {
                    fsp->seq_count--;
                    return -1;
                }
                s->kind = TLR_SEQ_FASTARRAY_RW;
            }
            fsp->has_rw_jsarray = true;
            ef->rs[dst] = s;
            return 0;
        }
        if (TLR_UNLIKELY(b > 16u || dst >= w->n_seq || __tlr_roseq_top >= TLR_ROSEQ_ARENA_CAP))
            return -1;
        JSValue vals[16];
        for (uint16_t i = 0; i < b; i++) {
            uint16_t vreg = tbc_ext_u16(extp, i);
            uint8_t vty = (uint8_t)tbc_ext_u16(extp, (uint32_t)b + i);
            if (TLR_UNLIKELY(!tbc_reg_valid(w, vty, vreg))) {
                for (uint16_t j = 0; j < i; j++)
                    JS_FreeValue(ctx, vals[j]);
                return -1;
            }
            vals[i] = tbc_box_owned_any(ctx, fsp, vty, tbc_read_reg_any(ef, vty, vreg));
            if (TLR_UNLIKELY(JS_IsException(vals[i]))) {
                for (uint16_t j = 0; j < i; j++)
                    JS_FreeValue(ctx, vals[j]);
                return 1;
            }
        }
        JSValue arr = (b == 0u) ? JS_NewArray(ctx) : JS_NewArrayFrom(ctx, (int)b, vals);
        if (TLR_UNLIKELY(JS_IsException(arr)))
            return 1;
        if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, arr))) {
            JS_FreeValue(ctx, arr);
            return -1;
        }
        void *ident = JS_VALUE_GET_PTR(arr);
        const uint8_t *p = (const uint8_t *)ident;
        if (TLR_UNLIKELY(!(p[QJS_ABI_OFF_JSObject_flags] & 0x10u)))
            return -1;
        TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++];
        memset(rs, 0, sizeof(*rs));
        rs->kind = TLR_SEQ_LOCAL_ARR;
        fsp->local_arr_roseq_end = __tlr_roseq_top;
        rs->js_vals = *(JSValue *const *)(p + QJS_ABI_OFF_JSObject_u_array_u_values);
        rs->obj = arr;
        rs->obj_identity = ident;
        rs->init_len = rs->cur_len = b;
        rs->cap = *(const uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_u1);
        ef->rs[dst] = rs;
        return 0;
    }

    case TBC_OP_NEW_TA: {
        if (TLR_UNLIKELY(dst >= w->n_seq || __tlr_roseq_top >= TLR_ROSEQ_ARENA_CAP || sub > 11u ||
                         sub == 7u || sub == 8u || sub == 9u || !tbc_reg_valid(w, (uint8_t)b, a)))
            return -1;
        JSValue jarg;
        if (b == TBC_TY_I32) {
            int32_t len = ef->ri[a];
            if (TLR_UNLIKELY(len < 0 || len > (16 << 20)))
                return -1;
            jarg = JS_NewInt32(ctx, len);
        } else if (b == TBC_TY_F64) {
            double dlen = ef->rf[a];
            if (TLR_UNLIKELY(!(dlen >= 0.0 && dlen <= (double)(16 << 20))))
                return -1;
            int32_t il = (int32_t)dlen;
            if (TLR_UNLIKELY((double)il != dlen))
                return -1;
            jarg = JS_NewInt32(ctx, il);
        } else if (b == TBC_TY_SEQ) {
            TlrSeqDesc *src_s = ef->rs[a];
            if (TLR_UNLIKELY(!src_s || src_s->kind == TLR_SEQ_STRING ||
                             src_s->kind == TLR_SEQ_FASTARRAY_RW ||
                             src_s->kind == TLR_SEQ_SLOWARRAY_RW || src_s->jstage != NULL))
                return -1;
            jarg = src_s->obj;
        } else if (b == TBC_TY_BOXED || b == TBC_TY_PLAIN_OBJ) {
            jarg = ef->rv[a];
        } else {
            return -1;
        }
        JSValue ta = JS_NewTypedArray(ctx, 1, &jarg, (JSTypedArrayEnum)sub);
        if (TLR_UNLIKELY(JS_IsException(ta))) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return -1;
        }
        if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, ta))) {
            JS_FreeValue(ctx, ta);
            return -1;
        }
        void *ident = JS_VALUE_GET_PTR(ta);
        const uint8_t *p = (const uint8_t *)ident;
        uint16_t cid = *(const uint16_t *)(p + QJS_ABI_OFF_JSObject_class_id);
        TlrSeqDesc *rs = &__tlr_roseq_arena[__tlr_roseq_top++];
        memset(rs, 0, sizeof(*rs));
        rs->kind = cid;
        rs->raw_ptr = *(void *const *)(p + QJS_ABI_OFF_JSObject_u_array_u);
        rs->obj = ta;
        rs->obj_identity = ident;
        rs->init_len = rs->cur_len = rs->cap =
            *(const uint32_t *)(p + QJS_ABI_OFF_JSObject_u_array_count);
        ef->rs[dst] = rs;
        return 0;
    }

    case TBC_OP_GUARD_PROTO: {
        uint16_t pic_idx = tbc_ext_u16(extp, 0);
        uint16_t proto_pic = tbc_ext_u16(extp, 1);
        if (TLR_UNLIKELY(dst >= w->n_val || a >= w->n_val || pic_idx >= w->n_pic ||
                         proto_pic >= w->n_pic))
            return -1;
        JSValue recv = ef->rv[dst];
        JSValue ctor_v = ef->rv[a];
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(recv) != JS_TAG_OBJECT ||
                         JS_VALUE_GET_TAG(ctor_v) != JS_TAG_OBJECT))
            return -1;
        const uint8_t *rp = (const uint8_t *)JS_VALUE_GET_PTR(recv);
        if (TLR_UNLIKELY(rp[QJS_ABI_OFF_JSObject_flags] & 0x08u))
            return -1;
        const uint8_t *rsh = *(const uint8_t *const *)(rp + QJS_ABI_OFF_JSObject_shape);
        TlrPropIC *ic = &ef->pics[pic_idx];
        if (sub == 1u) {
            if (TLR_UNLIKELY(b >= img->n_atoms))
                return -1;
            JSAtom gatom = img->atoms[b];
            JSValue proto_v;
            int prc = tlr_frame_get_prop_ic(ctx, fsp, ctor_v, ef->ts->cur_rt->proto_atom,
                                            &ef->pics[proto_pic], &proto_v);
            if (TLR_UNLIKELY(prc <= 0))
                return (prc < 0) ? 1 : -1;
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(proto_v) != JS_TAG_OBJECT))
                return -1;
            const void *target_proto = JS_VALUE_GET_PTR(proto_v);
            uint32_t pgi =
                (uint32_t)((((uintptr_t)rsh >> 5) ^ ((uintptr_t)rsh >> 11) ^ (uintptr_t)pic_idx) &
                           15u);
            if (TLR_LIKELY(w->pg_cache[pgi].rsh == (const void *)rsh &&
                           w->pg_cache[pgi].pic_idx == pic_idx &&
                           w->pg_cache[pgi].target_proto == target_proto &&
                           tlr_verify_pic_proto_chain(
                               rsh, w->pg_cache[pgi].hops, w->pg_cache[pgi].proto_slot,
                               w->pg_cache[pgi].proto_shapes, w->pg_cache[pgi].getter_ptr))) {
                return 0;
            }
            if (ic->shape == (const void *)rsh && ic->kind == TLR_PIC_PROTO_GETTER &&
                ic->proto_ptr == target_proto &&
                tlr_verify_pic_proto_chain(rsh, ic->getter_hops, ic->proto_slot, ic->proto_shapes,
                                           ic->getter_ptr)) {
                return 0;
            }
            if (ic->shape2 == (const void *)rsh && ic->kind2 == TLR_PIC_PROTO_GETTER &&
                ic->proto_ptr2 == target_proto &&
                tlr_verify_pic_proto_chain(rsh, ic->getter_hops2, ic->proto_slot2,
                                           ic->proto_shapes2, ic->getter_ptr2)) {
                tlr_swap_pic_entries(ic);
                return 0;
            }
            uint32_t r_pcnt = (uint32_t)*(const int *)(rsh + QJS_ABI_OFF_JSShape_prop_count);
            uint32_t r_mask = *(const uint32_t *)(rsh + QJS_ABI_OFF_JSShape_prop_hash_mask);
            const uint8_t *rsp0 =
                rsh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(r_mask + 1u) << 2);
            for (uint32_t k = 0; k < r_pcnt; k++) {
                if (*(const JSAtom *)(rsp0 + ((size_t)k << 3) + 4) == gatom)
                    return -1;
            }
            const void *pshapes[TLR_PIC_MAX_HOPS] = {NULL, NULL, NULL, NULL, NULL, NULL};
            const uint8_t *cur_sh = rsh;
            for (uint8_t hop = 1u; hop <= TLR_PIC_MAX_HOPS; hop++) {
                const uint8_t *pr = *(const uint8_t *const *)(cur_sh + QJS_ABI_OFF_JSShape_proto);
                if (TLR_UNLIKELY(!pr || (pr[QJS_ABI_OFF_JSObject_flags] & 0x08u)))
                    return -1;
                const uint8_t *psh = *(const uint8_t *const *)(pr + QJS_ABI_OFF_JSObject_shape);
                pshapes[hop - 1u] = psh;
                uint32_t p_pcnt = (uint32_t)*(const int *)(psh + QJS_ABI_OFF_JSShape_prop_count);
                uint32_t p_mask = *(const uint32_t *)(psh + QJS_ABI_OFF_JSShape_prop_hash_mask);
                const uint8_t *psp0 =
                    psh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(p_mask + 1u) << 2);
                if ((const void *)pr == target_proto) {
                    for (uint32_t pk = 0; pk < p_pcnt; pk++) {
                        const uint8_t *psp = psp0 + ((size_t)pk << 3);
                        if (*(const JSAtom *)(psp + 4) == gatom) {
                            uint32_t ptype = (*(const uint32_t *)psp >> 26) & 0x30u;
                            if (TLR_UNLIKELY(ptype != 0x10u || pk > 0xFFFFu))
                                return -1;
                            const JSValue *pprops =
                                *(const JSValue *const *)(pr + QJS_ABI_OFF_JSObject_prop);
                            const void *gfn = *(const void *const *)&pprops[pk];
                            if (TLR_UNLIKELY(!gfn))
                                return -1;
                            w->pg_cache[pgi].rsh = rsh;
                            w->pg_cache[pgi].target_proto = target_proto;
                            w->pg_cache[pgi].getter_ptr = gfn;
                            for (uint32_t hi = 0; hi < TLR_PIC_MAX_HOPS; hi++)
                                w->pg_cache[pgi].proto_shapes[hi] = pshapes[hi];
                            w->pg_cache[pgi].pic_idx = pic_idx;
                            w->pg_cache[pgi].proto_slot = (uint16_t)pk;
                            w->pg_cache[pgi].hops = hop;
                            tlr_store_pic_entry(ic, rsh, TLR_PIC_PROTO_GETTER, 0xFFFFFFFFu, gatom,
                                                hop, (uint16_t)pk, target_proto, psh, pshapes, gfn);
                            return 0;
                        }
                    }
                    return -1;
                }
                for (uint32_t pk = 0; pk < p_pcnt; pk++) {
                    if (*(const JSAtom *)(psp0 + ((size_t)pk << 3) + 4) == gatom)
                        return -1;
                }
                cur_sh = psh;
            }
            return -1;
        }
        const uint8_t *rproto = *(const uint8_t *const *)(rsh + QJS_ABI_OFF_JSShape_proto);
        if (TLR_UNLIKELY(!rproto || (rproto[QJS_ABI_OFF_JSObject_flags] & 0x08u)))
            return -1;
        const uint8_t *psh = *(const uint8_t *const *)(rproto + QJS_ABI_OFF_JSObject_shape);
        if (TLR_LIKELY(ic->shape == (const void *)rsh && ic->proto_ptr == (const void *)rproto &&
                       ic->proto_shape == (const void *)psh)) {
            const uint8_t *cp = (const uint8_t *)JS_VALUE_GET_PTR(ctor_v);
            TlrPropIC *cpic = &ef->pics[proto_pic];
            if (TLR_LIKELY(!(cp[QJS_ABI_OFF_JSObject_flags] & 0x08u) &&
                           *(const void *const *)(cp + QJS_ABI_OFF_JSObject_shape) ==
                               cpic->shape)) {
                uint32_t c_pcnt = (uint32_t)*(const int *)((const uint8_t *)cpic->shape +
                                                           QJS_ABI_OFF_JSShape_prop_count);
                if (TLR_LIKELY(cpic->slot < c_pcnt)) {
                    JSValue cpv =
                        (*(const JSValue *const *)(cp + QJS_ABI_OFF_JSObject_prop))[cpic->slot];
                    if (TLR_LIKELY(JS_VALUE_GET_TAG(cpv) == JS_TAG_OBJECT &&
                                   JS_VALUE_GET_PTR(cpv) == (const void *)rproto))
                        return 0;
                }
            }
        }
        JSValue proto_v;
        int prc = tlr_frame_get_prop_ic(ctx, fsp, ctor_v, ef->ts->cur_rt->proto_atom,
                                        &ef->pics[proto_pic], &proto_v);
        if (TLR_UNLIKELY(prc <= 0))
            return (prc < 0) ? 1 : -1;
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(proto_v) != JS_TAG_OBJECT ||
                         JS_VALUE_GET_PTR(proto_v) != (const void *)rproto))
            return -1;
        if (b != 0xFFFFu) {
            if (TLR_UNLIKELY(b >= img->n_atoms))
                return -1;
            JSAtom matom = img->atoms[b];
            uint32_t r_pcnt = (uint32_t)*(const int *)(rsh + QJS_ABI_OFF_JSShape_prop_count);
            uint32_t r_mask = *(const uint32_t *)(rsh + QJS_ABI_OFF_JSShape_prop_hash_mask);
            const uint8_t *rsp0 =
                rsh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(r_mask + 1u) << 2);
            for (uint32_t k = 0; k < r_pcnt; k++) {
                if (*(const JSAtom *)(rsp0 + ((size_t)k << 3) + 4) == matom)
                    return -1;
            }
            uint32_t p_pcnt = (uint32_t)*(const int *)(psh + QJS_ABI_OFF_JSShape_prop_count);
            uint32_t p_mask = *(const uint32_t *)(psh + QJS_ABI_OFF_JSShape_prop_hash_mask);
            const uint8_t *psp0 =
                psh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(p_mask + 1u) << 2);
            bool found_m = false;
            for (uint32_t pk = 0; pk < p_pcnt; pk++) {
                const uint8_t *psp = psp0 + ((size_t)pk << 3);
                if (*(const JSAtom *)(psp + 4) == matom) {
                    uint32_t ptype = (*(const uint32_t *)psp >> 26) & 0x30u;
                    if (ptype != 0u) {
                        if (ptype == 0x30u) {
                            JSValue mv = JS_GetProperty(ctx, proto_v, matom);
                            if (TLR_UNLIKELY(JS_IsException(mv)))
                                return 1;
                            bool is_fn = JS_IsFunction(ctx, mv);
                            JS_FreeValue(ctx, mv);
                            if (TLR_UNLIKELY(!is_fn))
                                return -1;
                            psh = *(const uint8_t *const *)(rproto + QJS_ABI_OFF_JSObject_shape);
                        } else {
                            return -1;
                        }
                    }
                    found_m = true;
                    break;
                }
            }
            if (TLR_UNLIKELY(!found_m))
                return -1;
        }
        ic->shape = rsh;
        ic->proto_ptr = rproto;
        ic->proto_shape = psh;
        return 0;
    }

    case TBC_OP_CALL_METHOD_KERNEL: {
        uint16_t atom_idx = tbc_ext_u16(extp, 0);
        uint16_t pic_idx = tbc_ext_u16(extp, 1);
        if (TLR_UNLIKELY(a >= w->n_val || b > 16u))
            return -1;
        JSValue recv = ef->rv[a];
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(recv) != JS_TAG_OBJECT))
            return -1;
        JSValue fn_val;
        if (atom_idx == 0xFFFFu) {
            if (TLR_UNLIKELY(pic_idx >= w->n_val))
                return -1;
            fn_val = ef->rv[pic_idx];
        } else {
            if (TLR_UNLIKELY(atom_idx >= img->n_atoms || pic_idx >= w->n_pic))
                return -1;
            int grc = tlr_frame_get_prop_ic(ctx, fsp, recv, img->atoms[atom_idx],
                                            &ef->pics[pic_idx], &fn_val);
            if (TLR_UNLIKELY(grc <= 0))
                return (grc < 0) ? 1 : -1;
        }
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(fn_val) != JS_TAG_OBJECT))
            return -1;
        const uint8_t *fp = (const uint8_t *)JS_VALUE_GET_PTR(fn_val);
        if (TLR_UNLIKELY(*(const uint16_t *)(fp + QJS_ABI_OFF_JSObject_class_id) !=
                         QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION))
            return -1;
        const void *fbc =
            *(const void *const *)(fp + QJS_ABI_OFF_JSObject_u_func_function_bytecode);
        uint16_t kid1 = JS_TalariaGetKernelId(fbc);
        TbcRtRegistry *reg = ef->ts->cur_rt;
        if (kid1 == 0u && reg)
            kid1 = tbc_lookup_prof_unbound_kid(reg, fbc);
        if (TLR_UNLIKELY(kid1 == 0u || !reg || (uint32_t)(kid1 - 1u) >= reg->kern_count))
            return -1;
        TbcImage *cimg = reg->krefs[kid1 - 1u].img;
        if (TLR_UNLIKELY(!cimg->atoms_ready && !tbc_ensure_image_atoms(ctx, cimg)))
            return -1;
        if (TLR_UNLIKELY(cimg->n_priv_unresolved > 0u))
            tbc_resolve_priv_atoms(ctx, reg, cimg, fp);
        TbcKernel *ck = &cimg->kernels[reg->krefs[kid1 - 1u].local_kidx];
        TbcWorker *cw = &cimg->workers[ck->worker_idx];
        if (TLR_UNLIKELY(ck->n_mut_caps > 0u || ck->n_shell_params > 32u ||
                         !tbc_ensure_kernel_cap_map(ctx, ck, fbc)))
            return -1;
        JSValue boxed_args[16];
        bool is_boxed_tmp[16];
        for (uint16_t ai = 0; ai < b; ai++) {
            is_boxed_tmp[ai] = false;
            boxed_args[ai] = JS_UNDEFINED;
        }
        TbcAnyVal cargs[32];
        int mrc = 0;
        for (uint8_t ix = 0; ix < ck->n_shell_params; ix++) {
            const TbcShellParam *sp = &ck->shell_params[ix];
            if (sp->src_kind == TBC_PSRC_ARG_PRESENT || sp->src_kind == TBC_PSRC_ARG_NON_NULLISH) {
                if (sp->src_idx >= b) {
                    cargs[ix].i32 = 0;
                } else {
                    uint16_t areg = tbc_ext_u16(extp, 2u + (uint32_t)sp->src_idx * 2u);
                    uint8_t aty = (uint8_t)tbc_ext_u16(extp, 3u + (uint32_t)sp->src_idx * 2u);
                    bool is_missing =
                        ((aty == TBC_TY_PLAIN_OBJ || aty == TBC_TY_BOXED) &&
                         JS_IsUndefined(ef->rv[areg])) ||
                        (sp->src_kind == TBC_PSRC_ARG_NON_NULLISH &&
                         (aty == TBC_TY_NULL || ((aty == TBC_TY_PLAIN_OBJ || aty == TBC_TY_BOXED) &&
                                                 JS_IsNull(ef->rv[areg]))));
                    cargs[ix].i32 = is_missing ? 0 : 1;
                }
                continue;
            }
            if (sp->src_kind == TBC_PSRC_THIS) {
                if (sp->unbox_ty == TBC_TY_PLAIN_OBJ || sp->unbox_ty == TBC_TY_BOXED) {
                    cargs[ix].val = recv;
                    continue;
                }
                if (sp->unbox_ty == TBC_TY_SEQ) {
                    cargs[ix].seq =
                        tlr_bind_seq(ctx, fsp, recv, (sp->p_flags & TBC_PFLAG_SEQ_RO) ? 1 : 0,
                                     (sp->p_flags & TBC_PFLAG_SEQ_REQ_ITER) ? 1 : 0,
                                     (sp->p_flags & TBC_PFLAG_SEQ_SNAP) ? 1 : 0,
                                     (sp->p_flags & TBC_PFLAG_SEQ_BOXED) ? 1 : 0);
                    if (TLR_UNLIKELY(!cargs[ix].seq)) {
                        mrc = -1;
                        break;
                    }
                    continue;
                }
                mrc = -1;
                break;
            }
            if (sp->src_kind == TBC_PSRC_ARG && sp->src_idx < b) {
                uint16_t areg = tbc_ext_u16(extp, 2u + (uint32_t)sp->src_idx * 2u);
                uint8_t aty = (uint8_t)tbc_ext_u16(extp, 3u + (uint32_t)sp->src_idx * 2u);
                /* Zero-boxing fastpath when caller & callee scalar/object types match! */
                if (aty == sp->unbox_ty && sp->unbox_ty != TBC_TY_SEQ &&
                    !((sp->p_flags & (TBC_PFLAG_DYN_DEFAULT | TBC_PFLAG_CONST_DEFAULT)) &&
                      (aty == TBC_TY_PLAIN_OBJ || aty == TBC_TY_BOXED) &&
                      JS_IsUndefined(ef->rv[areg])) &&
                    !(aty == TBC_TY_STR && (sp->ext_flags & TBC_PEXT_COERCE_STR) == 0 &&
                      ef->rst[areg] == NULL)) {
                    cargs[ix] = tbc_read_reg_any(ef, aty, areg);
                    continue;
                }
                if (sp->unbox_ty == TBC_TY_F64 && (aty == TBC_TY_I32 || aty == TBC_TY_BOOL)) {
                    cargs[ix].f64 = (double)ef->ri[areg];
                    continue;
                }
                if (sp->unbox_ty == TBC_TY_I32 && aty == TBC_TY_F64) {
                    double dv = ef->rf[areg];
                    int32_t iv = (int32_t)dv;
                    if (TLR_LIKELY((double)iv == dv && !(iv == 0 && signbit(dv)))) {
                        cargs[ix].i32 = iv;
                        continue;
                    }
                }
                if (sp->unbox_ty == TBC_TY_PLAIN_OBJ && aty == TBC_TY_NULL) {
                    cargs[ix].val = JS_NULL;
                    continue;
                }
                if (!is_boxed_tmp[sp->src_idx]) {
                    boxed_args[sp->src_idx] =
                        tbc_box_owned_any(ctx, fsp, aty, tbc_read_reg_any(ef, aty, areg));
                    if (TLR_UNLIKELY(JS_IsException(boxed_args[sp->src_idx]))) {
                        mrc = 1;
                        break;
                    }
                    if (JS_VALUE_HAS_REF_COUNT(boxed_args[sp->src_idx]) &&
                        TLR_UNLIKELY(!tlr_frame_keep_val(fsp, boxed_args[sp->src_idx]))) {
                        JS_FreeValue(ctx, boxed_args[sp->src_idx]);
                        mrc = -1;
                        break;
                    }
                    is_boxed_tmp[sp->src_idx] = true;
                }
            }
            JSValue p_src;
            if (sp->src_kind == TBC_PSRC_CAPTURE) {
                if (TLR_UNLIKELY(!ck->cap_map ||
                                 !tlr_read_capture(fp, ck->cap_map[sp->src_idx], 0, &p_src))) {
                    mrc = -1;
                    break;
                }
            } else {
                p_src = (sp->src_idx < b) ? boxed_args[sp->src_idx] : JS_UNDEFINED;
                if (JS_IsUndefined(p_src) ||
                    ((sp->ext_flags & (TBC_PEXT_NULLISH_DEF | TBC_PEXT_NULLABLE_OPT)) &&
                     JS_IsNull(p_src))) {
                    if (sp->p_flags & TBC_PFLAG_DYN_DEFAULT) {
                        memset(&cargs[ix], 0, sizeof(TbcAnyVal));
                        if (sp->unbox_ty == TBC_TY_PLAIN_OBJ || sp->unbox_ty == TBC_TY_BOXED ||
                            sp->unbox_ty == TBC_TY_NULL)
                            cargs[ix].val = JS_NULL;
                        continue;
                    } else if (sp->p_flags & TBC_PFLAG_CONST_DEFAULT) {
                        memset(&cargs[ix], 0, sizeof(TbcAnyVal));
                        if (sp->def_kind == TBC_PDEF_I32)
                            cargs[ix].i32 = sp->def_val;
                        else if (sp->def_kind == TBC_PDEF_F64)
                            cargs[ix].f64 = cimg->f64_pool[(uint32_t)sp->def_val];
                        else if (sp->def_kind == TBC_PDEF_CSTR)
                            cargs[ix].str = &cimg->cstrs[(uint32_t)sp->def_val];
                        else if (sp->unbox_ty >= TBC_TY_PLAIN_OBJ)
                            cargs[ix].val = JS_NULL;
                        continue;
                    } else if (sp->ext_flags & TBC_PEXT_NULLABLE_OPT) {
                        memset(&cargs[ix], 0, sizeof(TbcAnyVal));
                        if (sp->unbox_ty >= TBC_TY_PLAIN_OBJ)
                            cargs[ix].val = JS_NULL;
                        continue;
                    }
                }
            }
            if (sp->unbox_ty == TBC_TY_I32) {
                bool ok = (sp->ext_flags & TBC_PEXT_BIT_I32)
                              ? tlr_try_unbox_i32_bit(p_src, &cargs[ix].i32)
                          : (sp->ext_flags & TBC_PEXT_ALLOW_BOOL)
                              ? tlr_try_unbox_i32_or_bool(p_src, &cargs[ix].i32)
                              : tlr_try_unbox_i32(p_src, &cargs[ix].i32);
                if (TLR_UNLIKELY(!ok)) {
                    mrc = -1;
                    break;
                }
            } else if (sp->unbox_ty == TBC_TY_F64) {
                bool ok = (sp->ext_flags & TBC_PEXT_ALLOW_BOOL)
                              ? tlr_try_unbox_f64_or_bool(p_src, &cargs[ix].f64)
                              : tlr_try_unbox_f64(p_src, &cargs[ix].f64);
                if (TLR_UNLIKELY(!ok)) {
                    mrc = -1;
                    break;
                }
            } else if (sp->unbox_ty == TBC_TY_BOOL) {
                if (sp->p_flags & TBC_PFLAG_TRUTHY_BOOL) {
                    int tb = JS_ToBool(ctx, p_src);
                    if (TLR_UNLIKELY(tb < 0)) {
                        mrc = -1;
                        break;
                    }
                    cargs[ix].i32 = tb;
                } else if (JS_VALUE_GET_TAG(p_src) == JS_TAG_BOOL) {
                    cargs[ix].i32 = JS_VALUE_GET_BOOL(p_src);
                } else {
                    mrc = -1;
                    break;
                }
            } else if (sp->unbox_ty == TBC_TY_SEQ) {
                if (JS_VALUE_GET_TAG(p_src) == JS_TAG_NULL)
                    cargs[ix].seq = NULL;
                else {
                    cargs[ix].seq =
                        tlr_bind_seq(ctx, fsp, p_src, (sp->p_flags & TBC_PFLAG_SEQ_RO) ? 1 : 0,
                                     (sp->p_flags & TBC_PFLAG_SEQ_REQ_ITER) ? 1 : 0,
                                     (sp->p_flags & TBC_PFLAG_SEQ_SNAP) ? 1 : 0,
                                     (sp->p_flags & TBC_PFLAG_SEQ_BOXED) ? 1 : 0);
                    if (TLR_UNLIKELY(!cargs[ix].seq)) {
                        mrc = -1;
                        break;
                    }
                }
            } else if (sp->unbox_ty == TBC_TY_STR) {
                if (JS_VALUE_GET_TAG(p_src) == JS_TAG_NULL)
                    cargs[ix].str = NULL;
                else {
                    cargs[ix].str = (sp->ext_flags & TBC_PEXT_COERCE_STR)
                                        ? tlr_bind_str_or_prim(ctx, fsp, p_src)
                                        : tlr_bind_str(ctx, fsp, p_src);
                    if (TLR_UNLIKELY(!cargs[ix].str)) {
                        mrc = -1;
                        break;
                    }
                }
            } else if (sp->unbox_ty == TBC_TY_BOXED) {
                cargs[ix].val = p_src;
            } else {
                if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(p_src)))) {
                    mrc = -1;
                    break;
                }
                cargs[ix].val = p_src;
            }
        }
        if (TLR_UNLIKELY(mrc != 0))
            return mrc;
        TbcAnyVal cret;
        TbcAnyVal cagg[16];
        memset(&cret, 0, sizeof(cret));
        int crc = tbc_exec_worker(ctx, fsp, ef->iters_acc, cimg, cw, cargs, &cret, cagg, NULL,
                                  ef->rec_depth);
        if (TLR_UNLIKELY(crc != 0))
            return (crc > 0) ? 1 : -1;
        if (sub == TBC_TY_VOID)
            return 0;
        if (cw->ret_ty == sub && sub != TBC_TY_AGG) {
            tbc_write_reg_any(ef, sub, dst, cret);
            return 0;
        }
        if (sub == TBC_TY_F64 && (cw->ret_ty == TBC_TY_I32 || cw->ret_ty == TBC_TY_BOOL)) {
            ef->rf[dst] = (double)cret.i32;
            return 0;
        }
        if (sub == TBC_TY_I32 && cw->ret_ty == TBC_TY_F64) {
            int32_t iv = (int32_t)cret.f64;
            if (TLR_LIKELY((double)iv == cret.f64 && !(iv == 0 && signbit(cret.f64)))) {
                ef->ri[dst] = iv;
                return 0;
            }
            return -1;
        }
        if (sub == TBC_TY_PLAIN_OBJ && cw->ret_ty == TBC_TY_AGG && !cw->agg_is_tuple) {
            JSValue fvals[16];
            JSAtom fatoms[16];
            for (uint8_t fi = 0; fi < cw->n_agg_fields; fi++) {
                fatoms[fi] = cimg->atoms[cw->agg_fields[fi].atom_idx];
                fvals[fi] = tbc_box_owned_any(ctx, fsp, cw->agg_fields[fi].ty, cagg[fi]);
                if (TLR_UNLIKELY(JS_IsException(fvals[fi]))) {
                    for (uint8_t j = 0; j < fi; j++)
                        JS_FreeValue(ctx, fvals[j]);
                    return 1;
                }
            }
            JSValue aobj = (cw->n_agg_fields == 0u)
                               ? JS_NewObject(ctx)
                               : JS_TalariaNewShapedObject(ctx, &cw->ret_agg_tmpl,
                                                           (int)cw->n_agg_fields, fatoms, fvals);
            if (TLR_UNLIKELY(JS_IsException(aobj)))
                return 1;
            if (TLR_UNLIKELY(!tlr_frame_keep_val(fsp, aobj))) {
                JS_FreeValue(ctx, aobj);
                return -1;
            }
            ef->rv[dst] = aobj;
            return 0;
        }
        if (sub == TBC_TY_BOXED && cw->ret_ty != TBC_TY_AGG) {
            JSValue bv = tbc_box_owned_any(ctx, fsp, cw->ret_ty, cret);
            if (TLR_UNLIKELY(JS_IsException(bv)))
                return 1;
            if (JS_VALUE_HAS_REF_COUNT(bv) && TLR_UNLIKELY(!tlr_frame_keep_val(fsp, bv))) {
                JS_FreeValue(ctx, bv);
                return -1;
            }
            ef->rv[dst] = bv;
            return 0;
        }
        return -1;
    }

    case TBC_OP_COLLECTION_OP: {
        uint8_t key_ty = (uint8_t)tbc_ext_u16(extp, 0);
        uint16_t col_fl = tbc_ext_u16(extp, 1);
        if (TLR_UNLIKELY(a >= w->n_val || !tbc_reg_valid(w, key_ty, b)))
            return -1;
        JSValue recv = ef->rv[a];
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(recv) != JS_TAG_OBJECT))
            return -1;
        JSValue jkey;
        bool free_key = false;
        if (key_ty == TBC_TY_I32) {
            jkey = JS_NewInt32(ctx, ef->ri[b]);
        } else if (key_ty == TBC_TY_F64) {
            jkey = tlr_box_num(ctx, ef->rf[b]);
        } else if (key_ty == TBC_TY_BOOL) {
            jkey = JS_NewBool(ctx, ef->ri[b] != 0);
        } else if (key_ty == TBC_TY_BOXED || key_ty == TBC_TY_PLAIN_OBJ) {
            jkey = ef->rv[b];
        } else {
            jkey = tbc_box_owned_any(ctx, fsp, key_ty, tbc_read_reg_any(ef, key_ty, b));
            if (TLR_UNLIKELY(JS_IsException(jkey)))
                return 1;
            free_key = true;
        }
        if (sub <= 2u) {
            if (TLR_UNLIKELY(dst >= w->n_i32)) {
                if (free_key)
                    JS_FreeValue(ctx, jkey);
                return -1;
            }
            int has_res = 0;
            int hrc = JS_TalariaCollectionHas(ctx, recv, jkey, (int)sub, &has_res);
            if (free_key)
                JS_FreeValue(ctx, jkey);
            if (TLR_UNLIKELY(hrc != 0))
                return -1;
            ef->ri[dst] = has_res;
            return 0;
        }
        if (sub >= 3u && sub <= 6u) {
            bool is_set_op = (sub <= 4u);
            bool ret_recv = (sub == 4u || sub == 6u);
            if (TLR_UNLIKELY(ret_recv && dst >= w->n_val)) {
                if (free_key)
                    JS_FreeValue(ctx, jkey);
                return -1;
            }
            JSValue jval = JS_UNDEFINED;
            bool free_val = false;
            if (!is_set_op) {
                uint8_t val_ty = (uint8_t)col_fl;
                uint16_t val_reg = tbc_ext_u16(extp, 2);
                if (TLR_UNLIKELY(!tbc_reg_valid(w, val_ty, val_reg))) {
                    if (free_key)
                        JS_FreeValue(ctx, jkey);
                    return -1;
                }
                if (val_ty == TBC_TY_I32) {
                    jval = JS_NewInt32(ctx, ef->ri[val_reg]);
                } else if (val_ty == TBC_TY_F64) {
                    jval = tlr_box_num(ctx, ef->rf[val_reg]);
                } else if (val_ty == TBC_TY_BOOL) {
                    jval = JS_NewBool(ctx, ef->ri[val_reg] != 0);
                } else if (val_ty == TBC_TY_BOXED || val_ty == TBC_TY_PLAIN_OBJ) {
                    jval = ef->rv[val_reg];
                } else if (val_ty == TBC_TY_NULL) {
                    jval = (JS_VALUE_GET_TAG(ef->rv[val_reg]) == JS_TAG_UNDEFINED) ? JS_UNDEFINED
                                                                                   : JS_NULL;
                } else {
                    jval =
                        tbc_box_owned_any(ctx, fsp, val_ty, tbc_read_reg_any(ef, val_ty, val_reg));
                    if (TLR_UNLIKELY(JS_IsException(jval))) {
                        if (free_key)
                            JS_FreeValue(ctx, jkey);
                        return 1;
                    }
                    free_val = true;
                }
            }
            JSValue norm_key = JS_UNDEFINED;
            JSValue old_val = JS_UNDEFINED;
            int action = JS_TalariaCollectionAddSet(ctx, recv, jkey, jval, is_set_op ? 1 : 0,
                                                    &norm_key, &old_val);
            if (free_key)
                JS_FreeValue(ctx, jkey);
            if (free_val)
                JS_FreeValue(ctx, jval);
            if (TLR_UNLIKELY(action < 0))
                return (action == -2) ? 1 : -1;
            if (TLR_UNLIKELY(!tlr_record_col_undo(ctx, fsp, recv, norm_key, old_val, action)))
                return -1;
            if (ret_recv)
                ef->rv[dst] = recv;
            return 0;
        }
        if (TLR_UNLIKELY((sub & 0xF0u) != 0x10u)) {
            if (free_key)
                JS_FreeValue(ctx, jkey);
            return -1;
        }
        uint8_t rty = (uint8_t)(sub & 0x0Fu);
        if (TLR_UNLIKELY(!tbc_reg_valid(w, rty, dst))) {
            if (free_key)
                JS_FreeValue(ctx, jkey);
            return -1;
        }
        JSValue pv;
        int grc = JS_TalariaMapGet(ctx, recv, jkey, &pv);
        if (free_key)
            JS_FreeValue(ctx, jkey);
        if (TLR_UNLIKELY(grc != 0))
            return -1;
        if (rty == TBC_TY_I32) {
            bool ok = tlr_try_unbox_i32(pv, &ef->ri[dst]);
            JS_FreeValue(ctx, pv);
            return ok ? 0 : -1;
        }
        if (rty == TBC_TY_F64) {
            bool ok = tlr_try_unbox_f64(pv, &ef->rf[dst]);
            JS_FreeValue(ctx, pv);
            return ok ? 0 : -1;
        }
        if (rty == TBC_TY_BOOL) {
            bool ok = (JS_VALUE_GET_TAG(pv) == JS_TAG_BOOL);
            if (ok)
                ef->ri[dst] = JS_VALUE_GET_BOOL(pv);
            JS_FreeValue(ctx, pv);
            return ok ? 0 : -1;
        }
        if (JS_VALUE_HAS_REF_COUNT(pv) && TLR_UNLIKELY(!tlr_frame_keep_val(fsp, pv))) {
            JS_FreeValue(ctx, pv);
            return -1;
        }
        if (rty == TBC_TY_STR) {
            if (JS_IsUndefined(pv)) {
                ef->rst[dst] = &__tlr_undef_sentinel_str;
                return 0;
            }
            if ((col_fl & 2u) != 0u && JS_IsNull(pv)) {
                ef->rst[dst] = NULL;
                return 0;
            }
            TlrStrDesc *sd =
                (col_fl & 4u) ? tlr_bind_str_or_prim(ctx, fsp, pv) : tlr_bind_str(ctx, fsp, pv);
            if (TLR_UNLIKELY(!sd))
                return -1;
            ef->rst[dst] = sd;
            return 0;
        }
        if (rty == TBC_TY_SEQ) {
            if ((col_fl & 1u) != 0u && JS_IsNull(pv)) {
                ef->rs[dst] = NULL;
                return 0;
            }
            TlrSeqDesc *sq = tlr_bind_seq(ctx, fsp, pv, col_fl & 1u, (col_fl >> 1) & 1u,
                                          (col_fl >> 2) & 1u, (col_fl >> 3) & 1u);
            if (TLR_UNLIKELY(!sq))
                return -1;
            ef->rs[dst] = sq;
            return 0;
        }
        if (rty == TBC_TY_PLAIN_OBJ) {
            if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(pv))))
                return -1;
            ef->rv[dst] = pv;
            return 0;
        }
        ef->rv[dst] = pv;
        return 0;
    }

    case TBC_OP_DYN_PROP: {
        uint16_t pic_idx = tbc_ext_u16(extp, 0);
        uint16_t tys_w = tbc_ext_u16(extp, 1);
        uint16_t dfl = tbc_ext_u16(extp, 2);
        if (TLR_UNLIKELY(pic_idx >= w->n_pic))
            return -1;
        if (sub == 0u) {
            uint8_t val_ty = (uint8_t)(tys_w & 0xFFu);
            uint8_t key_ty = (uint8_t)((tys_w >> 8) & 0xFFu);
            if (TLR_UNLIKELY(dst >= w->n_val || !tbc_reg_valid(w, val_ty, a) ||
                             !tbc_reg_valid(w, key_ty, b)))
                return -1;
            JSValue obj = ef->rv[dst];
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
                return -1;
            if (TLR_UNLIKELY(key_ty != TBC_TY_BOXED && key_ty != TBC_TY_PLAIN_OBJ))
                return -1;
            JSAtom atom = JS_TalariaSymbolToAtom(JS_GetRuntime(ctx), ef->rv[b]);
            if (TLR_UNLIKELY(atom == JS_ATOM_NULL))
                return -1;
            JSValue bval = tbc_box_owned_any(ctx, fsp, val_ty, tbc_read_reg_any(ef, val_ty, a));
            int drc = tlr_fast_set_prop_val_ex(ctx, fsp, obj, atom, &ef->pics[pic_idx],
                                               (dfl & 1u) != 0u, bval);
            if (TLR_UNLIKELY(drc <= 0))
                return (drc < 0) ? 1 : -1;
            return 0;
        }
        uint8_t key_ty = (uint8_t)(tys_w & 0xFFu);
        if (TLR_UNLIKELY(a >= w->n_val || !tbc_reg_valid(w, sub, dst) ||
                         !tbc_reg_valid(w, key_ty, b)))
            return -1;
        JSValue obj = ef->rv[a];
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
            return -1;
        JSAtom atom = JS_ATOM_NULL;
        bool free_atom = false;
        const void *sym_key_ptr = NULL;
        if (key_ty == TBC_TY_BOXED || key_ty == TBC_TY_PLAIN_OBJ) {
            JSValue kv = ef->rv[b];
            if (TLR_LIKELY(JS_VALUE_GET_TAG(kv) == JS_TAG_SYMBOL)) {
                sym_key_ptr = JS_VALUE_GET_PTR(kv);
                TlrPropIC *pic = &ef->pics[pic_idx];
                if (TLR_LIKELY(pic->kind == TLR_PIC_OWN && pic->proto_ptr == sym_key_ptr &&
                               pic->target_atom != JS_ATOM_NULL))
                    atom = pic->target_atom;
                else if (pic->kind2 == TLR_PIC_OWN && pic->proto_ptr2 == sym_key_ptr &&
                         pic->target_atom2 != JS_ATOM_NULL)
                    atom = pic->target_atom2;
                else
                    atom = JS_TalariaSymbolToAtom(JS_GetRuntime(ctx), kv);
            } else if (JS_VALUE_GET_TAG(kv) == JS_TAG_STRING) {
                atom = JS_ValueToAtom(ctx, kv);
                if (TLR_UNLIKELY(atom == JS_ATOM_NULL)) {
                    JS_FreeValue(ctx, JS_GetException(ctx));
                    return -1;
                }
                free_atom = true;
            }
        } else if (key_ty == TBC_TY_STR) {
            JSValue sv = tlr_dup_str_desc(ctx, fsp, ef->rst[b]);
            if (TLR_UNLIKELY(JS_IsException(sv)))
                return 1;
            if (!JS_IsString(sv)) {
                JS_FreeValue(ctx, sv);
                return -1;
            }
            atom = JS_ValueToAtom(ctx, sv);
            JS_FreeValue(ctx, sv);
            if (TLR_UNLIKELY(atom == JS_ATOM_NULL)) {
                JS_FreeValue(ctx, JS_GetException(ctx));
                return -1;
            }
            free_atom = true;
        }
        if (TLR_UNLIKELY(atom == JS_ATOM_NULL))
            return -1;
        JSValue pv;
        int rc = tlr_frame_get_prop_ic_flags(ctx, fsp, obj, atom, &ef->pics[pic_idx], dfl, &pv);
        if (free_atom)
            JS_FreeAtom(ctx, atom);
        if (TLR_UNLIKELY(rc <= 0))
            return (rc < 0) ? 1 : -1;
        if (sym_key_ptr != NULL && rc == 1 && ef->pics[pic_idx].kind == TLR_PIC_OWN &&
            ef->pics[pic_idx].target_atom == atom)
            ef->pics[pic_idx].proto_ptr = sym_key_ptr;
        if (sub == TBC_TY_SEQ) {
            if ((dfl & 1u) && JS_VALUE_GET_TAG(pv) == JS_TAG_NULL) {
                ef->rs[dst] = NULL;
            } else {
                TlrSeqDesc *sq = tlr_bind_seq(ctx, fsp, pv, dfl & 1u, (dfl >> 1) & 1u,
                                              (dfl >> 2) & 1u, (dfl >> 3) & 1u);
                if (TLR_UNLIKELY(!sq))
                    return -1;
                ef->rs[dst] = sq;
            }
        } else if (sub == TBC_TY_STR) {
            if (JS_VALUE_GET_TAG(pv) == JS_TAG_NULL) {
                ef->rst[dst] = NULL;
            } else if ((dfl & TBC_PROP_COERCE_STR) != 0u && JS_IsUndefined(pv)) {
                ef->rst[dst] = &__tlr_undef_sentinel_str;
            } else {
                TlrStrDesc *sd = ((dfl & TBC_PROP_COERCE_STR) != 0u)
                                     ? tlr_bind_str_or_prim(ctx, fsp, pv)
                                     : tlr_bind_str(ctx, fsp, pv);
                if (TLR_UNLIKELY(!sd))
                    return -1;
                ef->rst[dst] = sd;
            }
        } else if (sub == TBC_TY_BOXED) {
            ef->rv[dst] = pv;
        } else if (sub == TBC_TY_PLAIN_OBJ) {
            if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(pv))))
                return -1;
            ef->rv[dst] = pv;
        } else if (sub == TBC_TY_BOOL) {
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(pv) != JS_TAG_BOOL))
                return -1;
            ef->ri[dst] = JS_VALUE_GET_BOOL(pv);
        } else if (sub == TBC_TY_I32) {
            if (TLR_UNLIKELY(!tlr_try_unbox_i32(pv, &ef->ri[dst])))
                return -1;
        } else {
            if (TLR_UNLIKELY(!tlr_try_unbox_f64(pv, &ef->rf[dst])))
                return -1;
        }
        return 0;
    }

    case TBC_OP_CALL_JS: {
        uint16_t atom_idx = tbc_ext_u16(extp, 0);
        uint16_t pic_idx = tbc_ext_u16(extp, 1);
        if (TLR_UNLIKELY(a >= w->n_val || b > 16u || fsp->has_rw_jsarray))
            return -1;
        bool sroa_flushed = false;
        if (w->n_sroa > 0u && atom_idx != 0xFFFFu) {
            for (uint16_t s = 0; s < w->n_sroa; s++) {
                if (ef->sroa_st[s] == 2u && w->sroa_descs[s].atom_idx == atom_idx) {
                    int sfrc = tbc_flush_sroa_on_return(ef);
                    if (TLR_UNLIKELY(sfrc != 0))
                        return sfrc;
                    memset(ef->sroa_st, 0, w->n_sroa);
                    sroa_flushed = true;
                    break;
                }
            }
        }
        JSValue recv = ef->rv[a];
        JSValue fn_val;
        if (atom_idx == 0xFFFFu) {
            if (TLR_UNLIKELY(pic_idx >= w->n_val))
                return -1;
            fn_val = ef->rv[pic_idx];
        } else {
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(recv) != JS_TAG_OBJECT || atom_idx >= img->n_atoms ||
                             pic_idx >= w->n_pic)) {
                if (fsp->ext_called) {
                    JS_ThrowTypeError(ctx, "cannot read property of non-object");
                    return 1;
                }
                return -1;
            }
            int grc = tlr_frame_get_prop_ic(ctx, fsp, recv, img->atoms[atom_idx],
                                            &ef->pics[pic_idx], &fn_val);
            if (TLR_UNLIKELY(grc <= 0))
                return (grc < 0) ? 1 : -1;
        }
        /* Zero-Frame C2C Fastpath for Passive / Active TBC Callback Kernels */
        if (JS_VALUE_GET_TAG(fn_val) == JS_TAG_OBJECT) {
            const uint8_t *fp = (const uint8_t *)JS_VALUE_GET_PTR(fn_val);
            if (*(const uint16_t *)(fp + QJS_ABI_OFF_JSObject_class_id) ==
                QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION) {
                const void *fbc =
                    *(const void *const *)(fp + QJS_ABI_OFF_JSObject_u_func_function_bytecode);
                uint16_t kid1 = JS_TalariaGetAnyKernelId(fbc);
                TbcRtRegistry *reg = ef->ts->cur_rt;
                if (kid1 == 0u && reg)
                    kid1 = tbc_lookup_prof_unbound_kid(reg, fbc);
                if (kid1 != 0u && reg && (uint32_t)(kid1 - 1u) < reg->kern_count) {
                    TbcImage *cimg = reg->krefs[kid1 - 1u].img;
                    TbcKernel *ck = &cimg->kernels[reg->krefs[kid1 - 1u].local_kidx];
                    TbcWorker *cw = &cimg->workers[ck->worker_idx];
                    if (ck->n_shell_params <= 32u && ck->n_mut_caps <= 24u &&
                        (cimg->atoms_ready || tbc_ensure_image_atoms(ctx, cimg)) &&
                        tbc_ensure_kernel_cap_map(ctx, ck, fbc)) {
                        if (TLR_UNLIKELY(cimg->n_priv_unresolved > 0u))
                            tbc_resolve_priv_atoms(ctx, reg, cimg, fp);
                        bool keep_sroa = false;
                        if (!sroa_flushed && w->n_sroa > 0u) {
                            bool sroa_disjoint = cw->sroa_safe_leaf && !(ck->flags & 2u);
                            if (sroa_disjoint && JS_IsObject(reg->global_obj)) {
                                const void *gptr = JS_VALUE_GET_PTR(reg->global_obj);
                                for (uint16_t s = 0; s < w->n_sroa; s++) {
                                    if (ef->sroa_st[s] != 0u &&
                                        JS_VALUE_GET_PTR(ef->rv[w->sroa_descs[s].obj_reg]) ==
                                            gptr) {
                                        sroa_disjoint = false;
                                        break;
                                    }
                                }
                            }
                            if (sroa_disjoint) {
                                keep_sroa = true;
                            } else {
                                bool any_dirty = false, any_nz = false;
                                for (uint16_t s = 0; s < w->n_sroa; s++) {
                                    uint8_t st = ef->sroa_st[s];
                                    if (st != 0u) {
                                        any_nz = true;
                                        if (st == 2u)
                                            any_dirty = true;
                                    }
                                }
                                if (any_dirty) {
                                    int sfrc = tbc_flush_sroa_on_return(ef);
                                    if (TLR_UNLIKELY(sfrc != 0))
                                        return sfrc;
                                }
                                if (any_nz)
                                    memset(ef->sroa_st, 0, w->n_sroa);
                                sroa_flushed = true;
                            }
                        }
                        JSValue boxed_args[16];
                        bool is_boxed_tmp[16];
                        for (uint16_t ai = 0; ai < b; ai++) {
                            is_boxed_tmp[ai] = false;
                            boxed_args[ai] = JS_UNDEFINED;
                        }
                        TbcAnyVal cargs[32];
                        int mrc = 0;
                        for (uint8_t ix = 0; ix < ck->n_shell_params; ix++) {
                            const TbcShellParam *sp = &ck->shell_params[ix];
                            if (sp->src_kind == TBC_PSRC_ARG_PRESENT ||
                                sp->src_kind == TBC_PSRC_ARG_NON_NULLISH) {
                                if (sp->src_idx >= b) {
                                    cargs[ix].i32 = 0;
                                } else {
                                    uint16_t areg =
                                        tbc_ext_u16(extp, 2u + (uint32_t)sp->src_idx * 2u);
                                    uint8_t aty =
                                        (uint8_t)tbc_ext_u16(extp, 3u + (uint32_t)sp->src_idx * 2u);
                                    bool is_missing =
                                        ((aty == TBC_TY_PLAIN_OBJ || aty == TBC_TY_BOXED) &&
                                         JS_IsUndefined(ef->rv[areg])) ||
                                        (sp->src_kind == TBC_PSRC_ARG_NON_NULLISH &&
                                         (aty == TBC_TY_NULL ||
                                          ((aty == TBC_TY_PLAIN_OBJ || aty == TBC_TY_BOXED) &&
                                           JS_IsNull(ef->rv[areg]))));
                                    cargs[ix].i32 = is_missing ? 0 : 1;
                                }
                                continue;
                            }
                            if (sp->src_kind == TBC_PSRC_THIS) {
                                JSValue tval = (atom_idx == 0xFFFFu) ? JS_UNDEFINED : recv;
                                if (sp->unbox_ty == TBC_TY_BOXED ||
                                    (sp->unbox_ty == TBC_TY_PLAIN_OBJ &&
                                     tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(tval)))) {
                                    cargs[ix].val = tval;
                                    continue;
                                }
                                mrc = -1;
                                break;
                            }
                            if (sp->src_kind == TBC_PSRC_ARG && sp->src_idx < b) {
                                uint16_t areg = tbc_ext_u16(extp, 2u + (uint32_t)sp->src_idx * 2u);
                                uint8_t aty =
                                    (uint8_t)tbc_ext_u16(extp, 3u + (uint32_t)sp->src_idx * 2u);
                                if (aty == sp->unbox_ty && sp->unbox_ty != TBC_TY_SEQ &&
                                    !((sp->p_flags &
                                       (TBC_PFLAG_DYN_DEFAULT | TBC_PFLAG_CONST_DEFAULT)) &&
                                      (aty == TBC_TY_PLAIN_OBJ || aty == TBC_TY_BOXED) &&
                                      JS_IsUndefined(ef->rv[areg])) &&
                                    !(aty == TBC_TY_STR &&
                                      (sp->ext_flags & TBC_PEXT_COERCE_STR) == 0 &&
                                      ef->rst[areg] == NULL)) {
                                    cargs[ix] = tbc_read_reg_any(ef, aty, areg);
                                    continue;
                                }
                                if (sp->unbox_ty == TBC_TY_F64 &&
                                    (aty == TBC_TY_I32 || aty == TBC_TY_BOOL)) {
                                    cargs[ix].f64 = (double)ef->ri[areg];
                                    continue;
                                }
                                if (sp->unbox_ty == TBC_TY_I32 && aty == TBC_TY_F64) {
                                    double dv = ef->rf[areg];
                                    int32_t iv = (int32_t)dv;
                                    if (TLR_LIKELY((double)iv == dv && !(iv == 0 && signbit(dv)))) {
                                        cargs[ix].i32 = iv;
                                        continue;
                                    }
                                }
                                if (sp->unbox_ty == TBC_TY_PLAIN_OBJ && aty == TBC_TY_NULL) {
                                    cargs[ix].val = JS_NULL;
                                    continue;
                                }
                                if (!is_boxed_tmp[sp->src_idx]) {
                                    boxed_args[sp->src_idx] = tbc_box_owned_any(
                                        ctx, fsp, aty, tbc_read_reg_any(ef, aty, areg));
                                    if (TLR_UNLIKELY(JS_IsException(boxed_args[sp->src_idx]))) {
                                        mrc = 1;
                                        break;
                                    }
                                    if (JS_VALUE_HAS_REF_COUNT(boxed_args[sp->src_idx]) &&
                                        TLR_UNLIKELY(
                                            !tlr_frame_keep_val(fsp, boxed_args[sp->src_idx]))) {
                                        JS_FreeValue(ctx, boxed_args[sp->src_idx]);
                                        mrc = -1;
                                        break;
                                    }
                                    is_boxed_tmp[sp->src_idx] = true;
                                }
                            }
                            JSValue p_src;
                            if (sp->src_kind == TBC_PSRC_CAPTURE) {
                                int req_mut = (sp->p_flags & TBC_PFLAG_REQ_MUT_CAP) ? 1 : 0;
                                if (TLR_UNLIKELY(!ck->cap_map ||
                                                 !tlr_read_capture(fp, ck->cap_map[sp->src_idx],
                                                                   req_mut, &p_src))) {
                                    mrc = -1;
                                    break;
                                }
                            } else {
                                p_src = (sp->src_idx < b) ? boxed_args[sp->src_idx] : JS_UNDEFINED;
                                if (JS_IsUndefined(p_src) ||
                                    ((sp->ext_flags &
                                      (TBC_PEXT_NULLISH_DEF | TBC_PEXT_NULLABLE_OPT)) &&
                                     JS_IsNull(p_src))) {
                                    if (sp->p_flags & TBC_PFLAG_DYN_DEFAULT) {
                                        memset(&cargs[ix], 0, sizeof(TbcAnyVal));
                                        if (sp->unbox_ty == TBC_TY_PLAIN_OBJ ||
                                            sp->unbox_ty == TBC_TY_BOXED ||
                                            sp->unbox_ty == TBC_TY_NULL)
                                            cargs[ix].val = JS_NULL;
                                        continue;
                                    } else if (sp->p_flags & TBC_PFLAG_CONST_DEFAULT) {
                                        memset(&cargs[ix], 0, sizeof(TbcAnyVal));
                                        if (sp->def_kind == TBC_PDEF_I32)
                                            cargs[ix].i32 = sp->def_val;
                                        else if (sp->def_kind == TBC_PDEF_F64)
                                            cargs[ix].f64 = cimg->f64_pool[(uint32_t)sp->def_val];
                                        else if (sp->def_kind == TBC_PDEF_CSTR)
                                            cargs[ix].str = &cimg->cstrs[(uint32_t)sp->def_val];
                                        else if (sp->unbox_ty >= TBC_TY_PLAIN_OBJ)
                                            cargs[ix].val = JS_NULL;
                                        continue;
                                    } else if (sp->ext_flags & TBC_PEXT_NULLABLE_OPT) {
                                        memset(&cargs[ix], 0, sizeof(TbcAnyVal));
                                        if (sp->unbox_ty >= TBC_TY_PLAIN_OBJ)
                                            cargs[ix].val = JS_NULL;
                                        continue;
                                    }
                                }
                            }
                            if (sp->unbox_ty == TBC_TY_I32) {
                                bool ok = (sp->ext_flags & TBC_PEXT_BIT_I32)
                                              ? tlr_try_unbox_i32_bit(p_src, &cargs[ix].i32)
                                          : (sp->ext_flags & TBC_PEXT_ALLOW_BOOL)
                                              ? tlr_try_unbox_i32_or_bool(p_src, &cargs[ix].i32)
                                              : tlr_try_unbox_i32(p_src, &cargs[ix].i32);
                                if (TLR_UNLIKELY(!ok)) {
                                    mrc = -1;
                                    break;
                                }
                            } else if (sp->unbox_ty == TBC_TY_F64) {
                                bool ok = (sp->ext_flags & TBC_PEXT_ALLOW_BOOL)
                                              ? tlr_try_unbox_f64_or_bool(p_src, &cargs[ix].f64)
                                              : tlr_try_unbox_f64(p_src, &cargs[ix].f64);
                                if (TLR_UNLIKELY(!ok)) {
                                    mrc = -1;
                                    break;
                                }
                            } else if (sp->unbox_ty == TBC_TY_BOOL) {
                                if (sp->p_flags & TBC_PFLAG_TRUTHY_BOOL) {
                                    int tb = JS_ToBool(ctx, p_src);
                                    if (TLR_UNLIKELY(tb < 0)) {
                                        mrc = -1;
                                        break;
                                    }
                                    cargs[ix].i32 = tb;
                                } else if (JS_VALUE_GET_TAG(p_src) == JS_TAG_BOOL) {
                                    cargs[ix].i32 = JS_VALUE_GET_BOOL(p_src);
                                } else {
                                    mrc = -1;
                                    break;
                                }
                            } else if (sp->unbox_ty == TBC_TY_SEQ) {
                                if (JS_VALUE_GET_TAG(p_src) == JS_TAG_NULL)
                                    cargs[ix].seq = NULL;
                                else {
                                    cargs[ix].seq = tlr_bind_seq(
                                        ctx, fsp, p_src, (sp->p_flags & TBC_PFLAG_SEQ_RO) ? 1 : 0,
                                        (sp->p_flags & TBC_PFLAG_SEQ_REQ_ITER) ? 1 : 0,
                                        (sp->p_flags & TBC_PFLAG_SEQ_SNAP) ? 1 : 0,
                                        (sp->p_flags & TBC_PFLAG_SEQ_BOXED) ? 1 : 0);
                                    if (TLR_UNLIKELY(!cargs[ix].seq)) {
                                        mrc = -1;
                                        break;
                                    }
                                }
                            } else if (sp->unbox_ty == TBC_TY_STR) {
                                if (JS_VALUE_GET_TAG(p_src) == JS_TAG_NULL)
                                    cargs[ix].str = NULL;
                                else {
                                    cargs[ix].str = (sp->ext_flags & TBC_PEXT_COERCE_STR)
                                                        ? tlr_bind_str_or_prim(ctx, fsp, p_src)
                                                        : tlr_bind_str(ctx, fsp, p_src);
                                    if (TLR_UNLIKELY(!cargs[ix].str)) {
                                        mrc = -1;
                                        break;
                                    }
                                }
                            } else if (sp->unbox_ty == TBC_TY_BOXED) {
                                cargs[ix].val = p_src;
                            } else {
                                if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(p_src)))) {
                                    mrc = -1;
                                    break;
                                }
                                cargs[ix].val = p_src;
                            }
                        }
                        if (TLR_UNLIKELY(mrc > 0))
                            return 1;
                        if (TLR_LIKELY(mrc == 0)) {
                            TbcAnyVal cret;
                            TbcAnyVal cagg[16];
                            TbcAnyVal ccap[24];
                            memset(&cret, 0, sizeof(cret));
                            for (uint8_t ci = 0; ci < ck->n_mut_caps; ci++)
                                ccap[ci].val = JS_NULL;
                            uint8_t prev_dis = fsp->disallow_js_call;
                            if (keep_sroa)
                                fsp->disallow_js_call = 1u;
                            int crc = tbc_exec_worker(
                                ctx, fsp, ef->iters_acc, cimg, cw, cargs, &cret, cagg,
                                (ck->n_mut_caps > 0u) ? ccap : NULL, ef->rec_depth);
                            fsp->disallow_js_call = prev_dis;
                            if (TLR_UNLIKELY(crc > 0))
                                return 1;
                            if (TLR_LIKELY(crc == 0)) {
                                fsp->ext_call_count++;
                                for (uint8_t ci = 0; ci < ck->n_mut_caps; ci++) {
                                    JSValue bcap =
                                        tbc_box_owned_any(ctx, fsp, cw->mut_cap_tys[ci], ccap[ci]);
                                    if (TLR_UNLIKELY(JS_IsException(bcap)))
                                        return 1;
                                    if (TLR_UNLIKELY(!tlr_transactional_write_capture(
                                            ctx, fsp, fp, ck->cap_map[ck->mut_cap_slots[ci]],
                                            bcap)))
                                        return -1;
                                }
                                if (sub == TBC_TY_VOID)
                                    return 0;
                                if (cw->ret_ty == sub && sub != TBC_TY_AGG) {
                                    tbc_write_reg_any(ef, sub, dst, cret);
                                    return 0;
                                }
                                if (sub == TBC_TY_F64 &&
                                    (cw->ret_ty == TBC_TY_I32 || cw->ret_ty == TBC_TY_BOOL)) {
                                    ef->rf[dst] = (double)cret.i32;
                                    return 0;
                                }
                                if (sub == TBC_TY_I32 && cw->ret_ty == TBC_TY_F64) {
                                    int32_t iv = (int32_t)cret.f64;
                                    if (TLR_LIKELY((double)iv == cret.f64 &&
                                                   !(iv == 0 && signbit(cret.f64)))) {
                                        ef->ri[dst] = iv;
                                        return 0;
                                    }
                                }
                                if (sub == TBC_TY_BOXED && cw->ret_ty != TBC_TY_AGG) {
                                    JSValue bv =
                                        (cw->ret_ty == TBC_TY_VOID)
                                            ? JS_UNDEFINED
                                            : tbc_box_owned_any(ctx, fsp, cw->ret_ty, cret);
                                    if (TLR_UNLIKELY(JS_IsException(bv)))
                                        return 1;
                                    if (JS_VALUE_HAS_REF_COUNT(bv) &&
                                        TLR_UNLIKELY(!tlr_frame_keep_val(fsp, bv))) {
                                        JS_FreeValue(ctx, bv);
                                        return -1;
                                    }
                                    ef->rv[dst] = bv;
                                    return 0;
                                }
                                if (!fsp->ext_called)
                                    return -1;
                            } else if (!fsp->ext_called) {
                                return -1;
                            }
                        } else if (!fsp->ext_called) {
                            return -1;
                        }
                    }
                }
            }
        }
        if (!sroa_flushed && w->n_sroa > 0u) {
            bool any_dirty = false, any_nz = false;
            for (uint16_t s = 0; s < w->n_sroa; s++) {
                uint8_t st = ef->sroa_st[s];
                if (st != 0u) {
                    any_nz = true;
                    if (st == 2u)
                        any_dirty = true;
                }
            }
            if (any_dirty) {
                int sfrc = tbc_flush_sroa_on_return(ef);
                if (TLR_UNLIKELY(sfrc != 0))
                    return sfrc;
            }
            if (any_nz)
                memset(ef->sroa_st, 0, w->n_sroa);
        }
        if (TLR_UNLIKELY(!JS_IsFunction(ctx, fn_val) && !fsp->ext_called))
            return -1;
        JSValue jargs[16];
        for (uint16_t ai = 0; ai < b; ai++) {
            uint16_t areg = tbc_ext_u16(extp, 2u + (uint32_t)ai * 2u);
            uint8_t aty = (uint8_t)tbc_ext_u16(extp, 3u + (uint32_t)ai * 2u);
            if (TLR_UNLIKELY(!tbc_reg_valid(w, aty, areg))) {
                for (uint16_t j = 0; j < ai; j++)
                    JS_FreeValue(ctx, jargs[j]);
                return -1;
            }
            jargs[ai] = tbc_box_owned_any(ctx, fsp, aty, tbc_read_reg_any(ef, aty, areg));
            if (TLR_UNLIKELY(JS_IsException(jargs[ai]))) {
                for (uint16_t j = 0; j < ai; j++)
                    JS_FreeValue(ctx, jargs[j]);
                return 1;
            }
        }
        for (int pwi = 0; pwi < fsp->prop_write_count; pwi++) {
            TlrPropWrite *pw = &fsp->prop_writes[pwi];
            if (!tlr_ic_try_set_prop(ctx, pw->obj, pw->atom, pw->ic, pw->bval)) {
                if (TLR_UNLIKELY(JS_SetProperty(ctx, pw->obj, pw->atom, pw->bval) < 0)) {
                    JS_FreeValue(ctx, pw->obj);
                    for (int rj = pwi + 1; rj < fsp->prop_write_count; rj++) {
                        JS_FreeValue(ctx, fsp->prop_writes[rj].bval);
                        JS_FreeValue(ctx, fsp->prop_writes[rj].obj);
                    }
                    fsp->prop_write_count = 0;
                    fsp->prop_write_bloom = 0ULL;
                    for (uint16_t j = 0; j < b; j++)
                        JS_FreeValue(ctx, jargs[j]);
                    return 1;
                }
            }
            JS_FreeValue(ctx, pw->obj);
        }
        fsp->prop_write_count = 0;
        fsp->prop_write_bloom = 0ULL;
        if (fsp->col_undo_count > 0)
            tlr_commit_col_undos(ctx, fsp);
        if (fsp->undo_has_rc) {
            while (__tlr_undo_top > fsp->saved_undo_top) {
                __tlr_undo_top--;
                if (__tlr_undo_arena[__tlr_undo_top].owns_rc)
                    JS_FreeValue(ctx, __tlr_undo_arena[__tlr_undo_top].old_val);
            }
            fsp->undo_has_rc = false;
        } else {
            __tlr_undo_top = fsp->saved_undo_top;
        }
        fsp->ext_called = true;
        fsp->ext_call_count++;
        fsp->js_call_count++;
        JSValue this_arg = (atom_idx == 0xFFFFu) ? JS_UNDEFINED : recv;
        JSValue jret = JS_Call(ctx, fn_val, this_arg, (int)b, jargs);
        for (uint16_t j = 0; j < b; j++)
            JS_FreeValue(ctx, jargs[j]);
        if (fsp->saved_rt) {
            __tlr_ts->cur_rt = fsp->saved_rt;
            fsp->saved_rt->ctx = fsp->saved_ctx;
            __tlr_ts->cur_len_atom = fsp->saved_len_atom;
        }
        if (TLR_UNLIKELY(JS_IsException(jret)))
            return 1;
        if (sub == TBC_TY_VOID) {
            JS_FreeValue(ctx, jret);
            return 0;
        }
        if (TLR_UNLIKELY(!tbc_reg_valid(w, sub, dst))) {
            JS_FreeValue(ctx, jret);
            return -1;
        }
        if (sub == TBC_TY_I32) {
            bool ok = tlr_try_unbox_i32(jret, &ef->ri[dst]);
            JS_FreeValue(ctx, jret);
            return ok ? 0 : -1;
        }
        if (sub == TBC_TY_F64) {
            bool ok = tlr_try_unbox_f64(jret, &ef->rf[dst]);
            JS_FreeValue(ctx, jret);
            return ok ? 0 : -1;
        }
        if (sub == TBC_TY_BOOL) {
            bool ok = (JS_VALUE_GET_TAG(jret) == JS_TAG_BOOL);
            if (ok)
                ef->ri[dst] = JS_VALUE_GET_BOOL(jret);
            JS_FreeValue(ctx, jret);
            return ok ? 0 : -1;
        }
        if (JS_VALUE_HAS_REF_COUNT(jret) && TLR_UNLIKELY(!tlr_frame_keep_val(fsp, jret))) {
            JS_FreeValue(ctx, jret);
            return -1;
        }
        if (sub == TBC_TY_STR) {
            if (JS_IsNull(jret)) {
                ef->rst[dst] = NULL;
                return 0;
            }
            if (JS_IsUndefined(jret)) {
                ef->rst[dst] = &__tlr_undef_sentinel_str;
                return 0;
            }
            TlrStrDesc *sd = tlr_bind_str(ctx, fsp, jret);
            if (TLR_UNLIKELY(!sd))
                return -1;
            ef->rst[dst] = sd;
            return 0;
        }
        if (sub == TBC_TY_PLAIN_OBJ) {
            if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(jret))))
                return -1;
            ef->rv[dst] = jret;
            return 0;
        }
        ef->rv[dst] = jret;
        return 0;
    }

    default:
        return -1;
    }
}

#include "tbc_jit_wx.inc"
#if TBC_HAS_NATIVE_JIT
static TLR_NOINLINE int TBC_JIT_CALLCONV tbc_jit_call_worker_fast(TbcExecFrame *ef, uint32_t pc);
#endif
#include "tbc_jit_x86_64.inc"
#include "tbc_jit_aarch64.inc"
#include "tbc_jit_wasm32.inc"

/* ---------- Tier-A Portable Computed-Goto Typed Register VM ---------- */

static TLR_NOINLINE int tbc_trace_body_deopt(const TbcExecFrame *ef, uint32_t pc, uint64_t inst)
{
    static int8_t enabled = -1;
    if (enabled < 0) {
        const char *e = getenv("TALARIA_TRACE_DEOPT");
        enabled = (e && e[0] == '1') ? 1 : 0;
    }
    if (TLR_UNLIKELY(enabled == 1)) {
        uint32_t widx = (uint32_t)(ef->w - ef->img->workers);
        uint8_t op = TBC_INST_OP(inst);
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t a = TBC_INST_A(inst), b = TBC_INST_B(inst), dst = TBC_INST_DST(inst);
        const char *aname = "";
        if ((op == TBC_OP_GET_PROP || op == TBC_OP_SET_PROP || op == TBC_OP_GUARD_PROTO) &&
            b < ef->img->n_atoms && ef->img->atom_slices && ef->img->atom_slices[b].str)
            aname = ef->img->atom_slices[b].str;
        fprintf(stderr, "[Talaria BodyDeopt] widx=%u pc=%u op=0x%02x sub=%u dst=%u a=%u b=%u(%s)\n",
                widx, pc, op, sub, dst, a, b, aname);
    }
    return -1;
}

static int tbc_interp_worker(TbcExecFrame *ef)
{
    const TbcWorker *w = ef->w;
    const uint64_t *code = w->code;
    int32_t *ri = ef->ri;
    double *rf = ef->rf;
    TlrSeqDesc **rs = ef->rs;
    TlrStrDesc **rst = ef->rst;
    const double *f64_pool = ef->f64_pool;
    const int32_t cid_base = (int32_t)ef->img->cid_base;
    uint32_t pc = 0;

#if !defined(TBC_FORCE_C11_SWITCH) && (defined(__GNUC__) || defined(__clang__))
    static const void *const kDisp[64] = {
        [TBC_OP_NOP] = &&L_NOP,
        [TBC_OP_LOOP_TICK] = &&L_LOOP_TICK,
        [TBC_OP_ASSERT_STD_ITER] = &&L_HELPER,
        [TBC_OP_DEOPT] = &&L_DEOPT,
        [TBC_OP_JUMP] = &&L_JUMP,
        [TBC_OP_BRANCH] = &&L_BRANCH,
        [TBC_OP_RETURN] = &&L_RETURN,
        [TBC_OP_RETURN_AGG] = &&L_RETURN,
        [TBC_OP_MOV_I32] = &&L_MOV_I32,
        [TBC_OP_MOV_F64] = &&L_MOV_F64,
        [TBC_OP_MOV_PTR] = &&L_MOV_PTR,
        [TBC_OP_BOX_VAL] = &&L_HELPER,
        [TBC_OP_CONST_I32] = &&L_CONST_I32,
        [TBC_OP_CONST_F64] = &&L_CONST_F64,
        [TBC_OP_CONST_SPECIAL] = &&L_CONST_SPECIAL,
        [TBC_OP_CONST_STR] = &&L_CONST_STR,
        [TBC_OP_TO_BOOL] = &&L_TO_BOOL,
        [TBC_OP_F64_TO_I32] = &&L_F64_TO_I32,
        [TBC_OP_UNARY_I32] = &&L_UNARY_I32,
        [TBC_OP_UNARY_F64] = &&L_UNARY_F64,
        [TBC_OP_I32_WRAP] = &&L_I32_WRAP,
        [TBC_OP_I32_OVF] = &&L_I32_OVF,
        [TBC_OP_BIT_OP] = &&L_BIT_OP,
        [TBC_OP_F64_BIN] = &&L_F64_BIN,
        [TBC_OP_MATH] = &&L_MATH,
        [TBC_OP_PRED] = &&L_HELPER,
        [TBC_OP_CMP_I32] = &&L_CMP_I32,
        [TBC_OP_CMP_F64] = &&L_CMP_F64,
        [TBC_OP_CMP_REF] = &&L_CMP_REF,
        [TBC_OP_GET_LEN] = &&L_GET_LEN,
        [TBC_OP_SEQ_GET] = &&L_SEQ_GET,
        [TBC_OP_SEQ_SET] = &&L_SEQ_SET,
        [TBC_OP_STR_OP] = &&L_STR_OP,
        [TBC_OP_GET_PROP] = &&L_GET_PROP,
        [TBC_OP_SET_PROP] = &&L_SET_PROP,
        [TBC_OP_SROA_LOAD] = &&L_SROA_LOAD,
        [TBC_OP_SROA_STORE] = &&L_SROA_STORE,
        [TBC_OP_CALL_WORKER] = &&L_HELPER,
        [TBC_OP_CALL_CMP] = &&L_HELPER,
        [TBC_OP_OBJ_ALLOC] = &&L_HELPER,
        [TBC_OP_ARR_ALLOC] = &&L_HELPER,
        [TBC_OP_NEW_TA] = &&L_HELPER,
        [TBC_OP_GUARD_PROTO] = &&L_HELPER,
        [TBC_OP_CALL_METHOD_KERNEL] = &&L_HELPER,
        [TBC_OP_COLLECTION_OP] = &&L_HELPER,
        [TBC_OP_DYN_PROP] = &&L_HELPER,
        [TBC_OP_CALL_JS] = &&L_HELPER,
        [0x2F ... 0x3F] = &&L_DEOPT,
    };
    uint64_t inst;
#define TBC_DISPATCH()                                                                             \
    do {                                                                                           \
        inst = code[pc];                                                                           \
        goto *kDisp[inst & 0x3Fu];                                                                 \
    } while (0)
#define TBC_CASE(op, lbl) lbl
#define TBC_CASE2(op1, op2, lbl) lbl
#define TBC_DEFAULT_HELPER(lbl) lbl
#define TBC_INTERP_END()
    TBC_DISPATCH();
#else
    uint64_t inst;
#define TBC_DISPATCH() break
#define TBC_CASE(op, lbl)                                                                          \
    case op:                                                                                       \
        lbl
#define TBC_CASE2(op1, op2, lbl)                                                                   \
    case op1:                                                                                      \
    case op2:                                                                                      \
        lbl
#define TBC_DEFAULT_HELPER(lbl)                                                                    \
    default:                                                                                       \
        lbl
#define TBC_INTERP_END()                                                                           \
    }                                                                                              \
    }                                                                                              \
    goto L_DEOPT;
    while (pc < w->code_len) {
        inst = code[pc];
        switch (inst & 0x3Fu) {
#endif

    TBC_CASE(TBC_OP_NOP, L_NOP) : pc++;
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_LOOP_TICK, L_LOOP_TICK) : if (TLR_UNLIKELY(((++(*ef->iters_acc)) & 63u) == 0u))
    {
        int irc = JS_TalariaPollInterrupt(ef->ctx);
        if (ef->fsp->saved_rt) {
            __tlr_ts->cur_rt = ef->fsp->saved_rt;
            ef->fsp->saved_rt->ctx = ef->fsp->saved_ctx;
            __tlr_ts->cur_len_atom = ef->fsp->saved_len_atom;
        }
        if (TLR_UNLIKELY(irc != 0))
            return 1;
    }
    pc++;
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_JUMP, L_JUMP) : pc = TBC_INST_DST(inst);
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_BRANCH, L_BRANCH)
        : pc = (ri[TBC_INST_DST(inst)] != 0) ? TBC_INST_A(inst) : TBC_INST_B(inst);
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_MOV_I32, L_MOV_I32) : ri[TBC_INST_DST(inst)] = ri[TBC_INST_A(inst)];
    pc++;
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_MOV_F64, L_MOV_F64)
        : if (TBC_INST_SUB(inst) == 0u) rf[TBC_INST_DST(inst)] = rf[TBC_INST_A(inst)];
    else rf[TBC_INST_DST(inst)] = (double)ri[TBC_INST_A(inst)];
    pc++;
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_CONST_I32, L_CONST_I32) :
    {
        int32_t imm = (int32_t)((uint32_t)TBC_INST_A(inst) | ((uint32_t)TBC_INST_B(inst) << 16));
        if (TBC_INST_SUB(inst) == 1u && imm != 0)
            imm += cid_base;
        ri[TBC_INST_DST(inst)] = imm;
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_CONST_F64, L_CONST_F64) : rf[TBC_INST_DST(inst)] = f64_pool[TBC_INST_A(inst)];
    pc++;
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_MOV_PTR, L_MOV_PTR) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t dst = TBC_INST_DST(inst), a = TBC_INST_A(inst);
        if (sub == 0u)
            rs[dst] = rs[a];
        else if (sub == 1u)
            rst[dst] = rst[a];
        else
            ef->rv[dst] = ef->rv[a];
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_CONST_SPECIAL, L_CONST_SPECIAL) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t dst = TBC_INST_DST(inst);
        if (sub == 0u)
            ef->rv[dst] = JS_NULL;
        else if (sub == 1u)
            ef->rv[dst] = JS_UNDEFINED;
        else if (sub == 2u)
            rst[dst] = NULL;
        else if (sub == 3u)
            rs[dst] = NULL;
        else if (sub == 4u)
            ef->rv[dst] = ef->ts->cur_rt->global_obj;
        else if (sub == 5u)
            ef->rv[dst] = ef->ts->cur_rt->global_var_obj;
        else
            rst[dst] = &__tlr_undef_sentinel_str;
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_CONST_STR, L_CONST_STR) :
    {
        uint16_t a = TBC_INST_A(inst);
        if (TLR_UNLIKELY(a >= ef->img->n_strs))
            goto L_DEOPT;
        rst[TBC_INST_DST(inst)] = &ef->img->cstrs[a];
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_TO_BOOL, L_TO_BOOL) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t dst = TBC_INST_DST(inst), a = TBC_INST_A(inst);
        if (sub == 0u) {
            ri[dst] = (ri[a] != 0) ? 1 : 0;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 1u) {
            double d = rf[a];
            ri[dst] = (d != 0.0 && !isnan(d)) ? 1 : 0;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 2u) {
            ri[dst] = (rst[a] != NULL && rst[a]->len != 0u) ? 1 : 0;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 3u) {
            ri[dst] = (rs[a] != NULL) ? 1 : 0;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 4u) {
            ri[dst] = (JS_VALUE_GET_TAG(ef->rv[a]) == JS_TAG_OBJECT) ? 1 : 0;
            pc++;
            TBC_DISPATCH();
        }
        goto L_HELPER;
    }

    TBC_CASE(TBC_OP_F64_TO_I32, L_F64_TO_I32) :
    {
        double d = rf[TBC_INST_A(inst)];
        int32_t i = tlr_f64_to_i32(d);
        if (TBC_INST_SUB(inst) == 1u && TLR_UNLIKELY((double)i != d || i < 0))
            goto L_DEOPT;
        ri[TBC_INST_DST(inst)] = i;
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_STR_OP, L_STR_OP) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        if (sub == TBC_STR_CHAR_CODE_I32) {
            TlrStrDesc *st = rst[TBC_INST_A(inst)];
            if (TLR_UNLIKELY(
                    !st || (st->is_wide & 0x80u) != 0u ||
                    !tlr_str_char_code_at(st, ri[TBC_INST_B(inst)], &ri[TBC_INST_DST(inst)])))
                goto L_DEOPT;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == TBC_STR_CHAR_CODE_OOB_NEG1) {
            TlrStrDesc *st = rst[TBC_INST_A(inst)];
            if (TLR_UNLIKELY(!st || (st->is_wide & 0x80u) != 0u))
                goto L_DEOPT;
            if (!tlr_str_char_code_at(st, ri[TBC_INST_B(inst)], &ri[TBC_INST_DST(inst)]))
                ri[TBC_INST_DST(inst)] = -1;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == TBC_STR_ELEM_AT) {
            TlrStrDesc *ch = tlr_str_elem_at(rst[TBC_INST_A(inst)], ri[TBC_INST_B(inst)]);
            if (TLR_UNLIKELY(!ch))
                goto L_DEOPT;
            rst[TBC_INST_DST(inst)] = ch;
            pc++;
            TBC_DISPATCH();
        }
        goto L_HELPER;
    }

    TBC_CASE(TBC_OP_MATH, L_MATH) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        if (sub == TBC_MATH_ABS) {
            rf[TBC_INST_DST(inst)] = fabs(rf[TBC_INST_A(inst)]);
            pc++;
            TBC_DISPATCH();
        }
        if (sub == TBC_MATH_SQRT) {
            rf[TBC_INST_DST(inst)] = sqrt(rf[TBC_INST_A(inst)]);
            pc++;
            TBC_DISPATCH();
        }
        if (sub == TBC_MATH_FLOOR) {
            rf[TBC_INST_DST(inst)] = floor(rf[TBC_INST_A(inst)]);
            pc++;
            TBC_DISPATCH();
        }
        if (sub == TBC_MATH_MIN || sub == TBC_MATH_MAX) {
            double x = rf[TBC_INST_A(inst)], y = rf[TBC_INST_B(inst)];
            if (TLR_UNLIKELY(isnan(x) || isnan(y))) {
                rf[TBC_INST_DST(inst)] = NAN;
            } else if (TLR_UNLIKELY(x == 0.0 && y == 0.0)) {
                rf[TBC_INST_DST(inst)] = (sub == TBC_MATH_MIN)
                                             ? ((signbit(x) || signbit(y)) ? -0.0 : 0.0)
                                             : ((signbit(x) && signbit(y)) ? -0.0 : 0.0);
            } else {
                rf[TBC_INST_DST(inst)] = (sub == TBC_MATH_MIN) ? (x < y ? x : y) : (x > y ? x : y);
            }
            pc++;
            TBC_DISPATCH();
        }
        goto L_HELPER;
    }

    TBC_CASE(TBC_OP_GET_PROP, L_GET_PROP) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        if (sub == TBC_TY_F64 || sub == TBC_TY_I32 || sub == TBC_TY_PLAIN_OBJ ||
            sub == TBC_TY_BOOL || sub == TBC_TY_BOXED) {
            JSValue obj = ef->rv[TBC_INST_A(inst)];
            if (TLR_UNLIKELY(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
                goto L_DEOPT;
            uint16_t pic_idx = (uint16_t)(code[pc + 1u] & 0xFFFFu);
            JSValue pv;
            uint16_t seq_fl = (uint16_t)((code[pc + 1u] >> 16) & 0xFFFFu);
            int rc =
                tlr_frame_get_prop_ic_flags(ef->ctx, ef->fsp, obj, ef->img->atoms[TBC_INST_B(inst)],
                                            &ef->pics[pic_idx], seq_fl, &pv);
            if (TLR_UNLIKELY(rc <= 0))
                return (rc < 0) ? 1 : -1;
            uint16_t dst = TBC_INST_DST(inst);
            if (sub == TBC_TY_F64) {
                if (TLR_UNLIKELY(!tlr_try_unbox_f64(pv, &rf[dst])))
                    goto L_DEOPT;
            } else if (sub == TBC_TY_I32) {
                if (TLR_UNLIKELY(!tlr_try_unbox_i32(pv, &ri[dst])))
                    goto L_DEOPT;
            } else if (sub == TBC_TY_BOOL) {
                if (TLR_UNLIKELY(JS_VALUE_GET_TAG(pv) != JS_TAG_BOOL))
                    goto L_DEOPT;
                ri[dst] = JS_VALUE_GET_BOOL(pv);
            } else if (sub == TBC_TY_BOXED) {
                ef->rv[dst] = pv;
            } else {
                if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(pv))))
                    goto L_DEOPT;
                ef->rv[dst] = pv;
            }
            pc += 2u;
            TBC_DISPATCH();
        }
        goto L_HELPER;
    }

    TBC_CASE(TBC_OP_SET_PROP, L_SET_PROP) :
    {
        JSValue obj = ef->rv[TBC_INST_DST(inst)];
        if (TLR_UNLIKELY(JS_VALUE_GET_TAG(obj) != JS_TAG_OBJECT))
            goto L_DEOPT;
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t pic_idx = (uint16_t)(code[pc + 1u] & 0xFFFFu);
        uint16_t set_fl = (uint16_t)((code[pc + 1u] >> 16) & 0xFFFFu);
        JSValue bval =
            tbc_box_owned_any(ef->ctx, ef->fsp, sub, tbc_read_reg_any(ef, sub, TBC_INST_A(inst)));
        int drc = tlr_fast_set_prop_val_ex(ef->ctx, ef->fsp, obj, ef->img->atoms[TBC_INST_B(inst)],
                                           &ef->pics[pic_idx], (set_fl & 1u) != 0u, bval);
        if (TLR_UNLIKELY(drc <= 0))
            return (drc < 0) ? 1 : -1;
        pc += 2u;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_UNARY_I32, L_UNARY_I32) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        int32_t v = ri[TBC_INST_A(inst)];
        if (sub == 0u) {
            ri[TBC_INST_DST(inst)] = (v == 0) ? 1 : 0;
        } else if (sub == 1u) {
            ri[TBC_INST_DST(inst)] = ~v;
        } else if (sub == 3u) {
            ri[TBC_INST_DST(inst)] = (int32_t)(0u - (uint32_t)v);
        } else {
            if (TLR_UNLIKELY(v == 0 || v == INT32_MIN))
                goto L_DEOPT;
            ri[TBC_INST_DST(inst)] = -v;
        }
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_UNARY_F64, L_UNARY_F64) : rf[TBC_INST_DST(inst)] = -rf[TBC_INST_A(inst)];
    pc++;
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_I32_WRAP, L_I32_WRAP) :
    {
        uint32_t l = (uint32_t)ri[TBC_INST_A(inst)];
        uint32_t r = (uint32_t)ri[TBC_INST_B(inst)];
        uint8_t sub = TBC_INST_SUB(inst);
        ri[TBC_INST_DST(inst)] = (int32_t)((sub == 0u) ? (l + r) : (sub == 1u) ? (l - r) : (l * r));
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_I32_OVF, L_I32_OVF) :
    {
        int32_t l = ri[TBC_INST_A(inst)], r = ri[TBC_INST_B(inst)];
        uint8_t sub = TBC_INST_SUB(inst);
        if (sub == 3u) {
            if (TLR_UNLIKELY(r == 0 || l <= 0))
                goto L_DEOPT;
            ri[TBC_INST_DST(inst)] = l % r;
        } else {
            int64_t t = (sub == 0u)   ? ((int64_t)l + (int64_t)r)
                        : (sub == 1u) ? ((int64_t)l - (int64_t)r)
                                      : ((int64_t)l * (int64_t)r);
            if (TLR_UNLIKELY(t < INT32_MIN || t > INT32_MAX ||
                             (sub == 2u && t == 0 && (l < 0 || r < 0))))
                goto L_DEOPT;
            ri[TBC_INST_DST(inst)] = (int32_t)t;
        }
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_BIT_OP, L_BIT_OP) :
    {
        int32_t l = ri[TBC_INST_A(inst)], r = ri[TBC_INST_B(inst)];
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t dst = TBC_INST_DST(inst);
        switch (sub) {
        case 0u:
            ri[dst] = (int32_t)((uint32_t)l << ((uint32_t)r & 31u));
            break;
        case 1u:
            ri[dst] = l >> ((uint32_t)r & 31u);
            break;
        case 2u:
            ri[dst] = (int32_t)((uint32_t)l >> ((uint32_t)r & 31u));
            break;
        case 3u:
            ri[dst] = (int32_t)((uint32_t)l | (uint32_t)r);
            break;
        case 4u:
            ri[dst] = (int32_t)((uint32_t)l & (uint32_t)r);
            break;
        case 5u:
            ri[dst] = (int32_t)((uint32_t)l ^ (uint32_t)r);
            break;
        default:
            rf[dst] = (double)((uint32_t)l >> ((uint32_t)r & 31u));
            break;
        }
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_F64_BIN, L_F64_BIN) :
    {
        double l = rf[TBC_INST_A(inst)], r = rf[TBC_INST_B(inst)];
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t dst = TBC_INST_DST(inst);
        if (sub == 0u)
            rf[dst] = l + r;
        else if (sub == 1u)
            rf[dst] = l - r;
        else if (sub == 2u)
            rf[dst] = l * r;
        else if (sub == 3u)
            rf[dst] = l / r;
        else
            rf[dst] = tlr_js_fmod(l, r);
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_CMP_I32, L_CMP_I32) :
    {
        int32_t l = ri[TBC_INST_A(inst)], r = ri[TBC_INST_B(inst)];
        uint8_t sub = TBC_INST_SUB(inst);
        ri[TBC_INST_DST(inst)] = (sub == 0u)   ? (l == r)
                                 : (sub == 1u) ? (l != r)
                                 : (sub == 2u) ? (l < r)
                                 : (sub == 3u) ? (l <= r)
                                 : (sub == 4u) ? (l > r)
                                               : (l >= r);
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_CMP_F64, L_CMP_F64) :
    {
        double l = rf[TBC_INST_A(inst)], r = rf[TBC_INST_B(inst)];
        uint8_t sub = TBC_INST_SUB(inst);
        ri[TBC_INST_DST(inst)] = (sub == 0u)   ? (l == r)
                                 : (sub == 1u) ? (l != r)
                                 : (sub == 2u) ? (l < r)
                                 : (sub == 3u) ? (l <= r)
                                 : (sub == 4u) ? (l > r)
                                               : (l >= r);
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_CMP_REF, L_CMP_REF) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        uint16_t dst = TBC_INST_DST(inst), a = TBC_INST_A(inst);
        if (sub <= 1u) {
            int eq = tlr_str_eq(rst[a], rst[TBC_INST_B(inst)]);
            ri[dst] = (sub == 0u) ? eq : !eq;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 6u || sub == 7u) {
            ri[dst] = (sub == 6u) ? (rst[a] == NULL) : (rst[a] != NULL);
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 8u || sub == 9u) {
            uint16_t b = TBC_INST_B(inst);
            void *pa =
                (JS_VALUE_GET_TAG(ef->rv[a]) == JS_TAG_OBJECT) ? JS_VALUE_GET_PTR(ef->rv[a]) : NULL;
            void *pb =
                (JS_VALUE_GET_TAG(ef->rv[b]) == JS_TAG_OBJECT) ? JS_VALUE_GET_PTR(ef->rv[b]) : NULL;
            ri[dst] = (sub == 8u) ? (pa == pb) : (pa != pb);
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 10u || sub == 11u) {
            bool is_n = (JS_VALUE_GET_TAG(ef->rv[a]) == JS_TAG_NULL);
            ri[dst] = (sub == 10u) ? is_n : !is_n;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 14u || sub == 15u) {
            ri[dst] = (sub == 14u) ? (rs[a] == NULL) : (rs[a] != NULL);
            pc++;
            TBC_DISPATCH();
        }
        goto L_HELPER;
    }

    TBC_CASE(TBC_OP_GET_LEN, L_GET_LEN) : if (TBC_INST_SUB(inst) == 0u)
    {
        TlrSeqDesc *s = rs[TBC_INST_A(inst)];
        if (TLR_UNLIKELY(!s))
            goto L_DEOPT;
        ri[TBC_INST_DST(inst)] = (int32_t)s->cur_len;
    }
    else
    {
        TlrStrDesc *st = rst[TBC_INST_A(inst)];
        if (TLR_UNLIKELY(!st || st->is_wide == 0xFFu))
            goto L_DEOPT;
        ri[TBC_INST_DST(inst)] = (int32_t)st->len;
    }
    pc++;
    TBC_DISPATCH();

    TBC_CASE(TBC_OP_SEQ_GET, L_SEQ_GET) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        if (sub == 0u) {
            if (TLR_UNLIKELY(!tlr_seq_get_i32_bit_cached(
                    ef->ctx, rs[TBC_INST_A(inst)], ri[TBC_INST_B(inst)], &ri[TBC_INST_DST(inst)])))
                goto L_DEOPT;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 1u) {
            if (TLR_UNLIKELY(!tlr_seq_get_f64_cached(
                    ef->ctx, rs[TBC_INST_A(inst)], ri[TBC_INST_B(inst)], &rf[TBC_INST_DST(inst)])))
                goto L_DEOPT;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 2u) {
            if (TLR_UNLIKELY(!tlr_seq_get_obj(ef->ctx, ef->fsp, rs[TBC_INST_A(inst)],
                                              ri[TBC_INST_B(inst)], &ef->rv[TBC_INST_DST(inst)])))
                goto L_DEOPT;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 3u) {
            if (TLR_UNLIKELY(!tlr_seq_get_any(ef->ctx, rs[TBC_INST_A(inst)], ri[TBC_INST_B(inst)],
                                              &ef->rv[TBC_INST_DST(inst)])))
                goto L_DEOPT;
            pc++;
            TBC_DISPATCH();
        }
        goto L_HELPER;
    }

    TBC_CASE(TBC_OP_SEQ_SET, L_SEQ_SET) :
    {
        uint8_t sub = TBC_INST_SUB(inst);
        if (sub == 0u) {
            if (TLR_UNLIKELY(!tlr_seq_set_i32_cached(ef->ctx, ef->fsp, rs[TBC_INST_DST(inst)],
                                                     ri[TBC_INST_A(inst)], ri[TBC_INST_B(inst)])))
                goto L_DEOPT;
            pc++;
            TBC_DISPATCH();
        }
        if (sub == 1u) {
            if (TLR_UNLIKELY(!tlr_seq_set_f64_cached(ef->ctx, ef->fsp, rs[TBC_INST_DST(inst)],
                                                     ri[TBC_INST_A(inst)], rf[TBC_INST_B(inst)])))
                goto L_DEOPT;
            pc++;
            TBC_DISPATCH();
        }
        goto L_HELPER;
    }

    TBC_CASE(TBC_OP_SROA_LOAD, L_SROA_LOAD) :
    {
        uint16_t sidx = TBC_INST_A(inst);
        if (TLR_UNLIKELY(sidx >= w->n_sroa || ef->sroa_st[sidx] == 0u))
            goto L_HELPER;
        uint8_t vty = w->sroa_descs[sidx].val_ty;
        uint16_t dst = TBC_INST_DST(inst);
        if (vty == TBC_TY_F64)
            rf[dst] = ef->sroa_vals[sidx].f64;
        else if (vty == TBC_TY_I32 || vty == TBC_TY_BOOL)
            ri[dst] = ef->sroa_vals[sidx].i32;
        else if (vty == TBC_TY_STR)
            rst[dst] = ef->sroa_vals[sidx].str;
        else
            ef->rv[dst] = ef->sroa_vals[sidx].val;
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_SROA_STORE, L_SROA_STORE) :
    {
        uint16_t sidx = TBC_INST_DST(inst);
        if (TLR_UNLIKELY(sidx >= w->n_sroa || ef->sroa_st[sidx] != 2u))
            goto L_HELPER;
        uint8_t vty = w->sroa_descs[sidx].val_ty;
        uint16_t a = TBC_INST_A(inst);
        if (vty == TBC_TY_F64)
            ef->sroa_vals[sidx].f64 = rf[a];
        else if (vty == TBC_TY_I32 || vty == TBC_TY_BOOL)
            ef->sroa_vals[sidx].i32 = ri[a];
        else if (vty == TBC_TY_STR)
            ef->sroa_vals[sidx].str = rst[a];
        else
            ef->sroa_vals[sidx].val = ef->rv[a];
        pc++;
        TBC_DISPATCH();
    }

    TBC_CASE2(TBC_OP_RETURN, TBC_OP_RETURN_AGG, L_RETURN) :
    {
        int rrc = tbc_jit_helper_op(ef, pc);
        return (rrc == 2) ? 0 : rrc;
    }

    TBC_DEFAULT_HELPER(L_HELPER) :
    {
        int hrc = tbc_jit_helper_op(ef, pc);
        if (TLR_UNLIKELY(hrc != 0))
            return (hrc == 2) ? 0 : ((hrc < 0) ? tbc_trace_body_deopt(ef, pc, inst) : hrc);
        pc += 1u + tbc_inst_ext_words(inst);
        TBC_DISPATCH();
    }

    TBC_CASE(TBC_OP_DEOPT, L_DEOPT) : return tbc_trace_body_deopt(ef, pc, inst);

    TBC_INTERP_END()
#undef TBC_DISPATCH
#undef TBC_CASE
#undef TBC_CASE2
#undef TBC_DEFAULT_HELPER
#undef TBC_INTERP_END
}

static int tbc_exec_worker(JSContext *ctx, TlrFrameState *fsp, uint32_t *iters_acc, TbcImage *img,
                           TbcWorker *w, const TbcAnyVal *args, TbcAnyVal *out_ret,
                           TbcAnyVal *out_agg, TbcAnyVal *out_caps, uint32_t rec_depth)
{
    if (TLR_UNLIKELY(rec_depth >= 128u))
        return -1;
    if (rec_depth > 0u && TLR_UNLIKELY(((++(*iters_acc)) & 63u) == 0u)) {
        int irc = JS_TalariaPollInterrupt(ctx);
        if (fsp->saved_rt) {
            __tlr_ts->cur_rt = fsp->saved_rt;
            fsp->saved_rt->ctx = fsp->saved_ctx;
            __tlr_ts->cur_len_atom = fsp->saved_len_atom;
        }
        if (TLR_UNLIKELY(irc != 0))
            return 1;
    }

    TlrThreadState *ts = __tlr_ts;
    size_t saved_reg_top = ts->reg_top;
    uint32_t need_qw = w->frame_qwords;
    void *heap_blk = NULL;
    uint64_t *cur;
    if (TLR_LIKELY(saved_reg_top + need_qw <= TLR_REG_ARENA_QWORDS)) {
        cur = &ts->reg_arena[saved_reg_top];
        ts->reg_top = saved_reg_top + need_qw;
    } else {
        heap_blk = calloc(need_qw + 2u, sizeof(uint64_t));
        if (!heap_blk)
            return -1;
        cur = (uint64_t *)heap_blk;
    }

    TbcExecFrame ef;
    tbc_init_exec_frame_banks(&ef, ctx, fsp, iters_acc, img, w, cur);
    ef.out_ret = out_ret;
    ef.out_agg = out_agg;
    ef.out_caps = out_caps;
    ef.rec_depth = rec_depth + 1u;
    ef.ts = ts;

    for (uint8_t pi = 0; pi < w->n_params; pi++)
        tbc_write_reg_any(&ef, w->params[pi].ty, w->params[pi].dst_reg, args[pi]);

    int rc;
#if TBC_HAS_NATIVE_JIT
    uint32_t jit_thresh = (w->has_loop && w->n_val == 0u && w->code_len >= 16u)
                              ? ((w->code_len >= 24u) ? 0u : 2u)
                              : ((!__tlr_ts->jit_mode && w->has_loop) ? 4u : 8u);
    if (!__tlr_ts->interp_only && tbc_native_jit_ready() &&
        (w->jit_fn != NULL || (w->ok_calls >= jit_thresh && tbc_compile_worker_native(img, w)))) {
        img->jit_exec_depth++;
        rc = w->jit_fn(&ef);
        img->jit_exec_depth--;
        if (rc == 0 && w->ok_calls < 16u)
            w->ok_calls++;
    } else
#endif
    {
        uint32_t iters_before = *iters_acc;
        rc = tbc_interp_worker(&ef);
        if (rc == 0) {
            uint32_t ran_iters = *iters_acc - iters_before;
            uint32_t fast_iters = __tlr_ts->jit_mode ? 64u : 16u;
            if (ran_iters >= fast_iters ||
                (ran_iters == 0u && w->code_len >= 96u && w->ok_calls >= 6u))
                w->ok_calls = 8u;
            else if (w->ok_calls < 16u)
                w->ok_calls++;
        }
    }

    ts->reg_top = saved_reg_top;
    if (TLR_UNLIKELY(heap_blk != NULL))
        free(heap_blk);
    return rc;
}

#if TBC_HAS_NATIVE_JIT
static TLR_NOINLINE int TBC_JIT_CALLCONV tbc_jit_call_worker_fast(TbcExecFrame *ef, uint32_t pc)
{
    TbcWorker *caller_w = ef->w;
    TbcImage *img = ef->img;
    uint64_t inst = caller_w->code[pc];
    uint8_t sub = TBC_INST_SUB(inst);
    uint16_t dst = TBC_INST_DST(inst);
    uint16_t a = TBC_INST_A(inst);
    uint16_t b = TBC_INST_B(inst);
    if (TLR_UNLIKELY(a >= img->n_workers || b > 32u || ef->rec_depth >= 128u))
        return -1;
    if (TLR_UNLIKELY(((++(*ef->iters_acc)) & 63u) == 0u)) {
        int irc = JS_TalariaPollInterrupt(ef->ctx);
        if (ef->fsp->saved_rt) {
            ef->ts->cur_rt = ef->fsp->saved_rt;
            ef->fsp->saved_rt->ctx = ef->fsp->saved_ctx;
            ef->ts->cur_len_atom = ef->fsp->saved_len_atom;
        }
        if (TLR_UNLIKELY(irc != 0))
            return 1;
    }
    TbcWorker *cw = &img->workers[a];
    TlrThreadState *ts = ef->ts;
    size_t saved_reg_top = ts->reg_top;
    uint32_t need_qw = cw->frame_qwords;
    if (TLR_UNLIKELY(saved_reg_top + need_qw > TLR_REG_ARENA_QWORDS))
        return tbc_jit_helper_op(ef, pc);
    uint64_t *cur = &ts->reg_arena[saved_reg_top];
    ts->reg_top = saved_reg_top + need_qw;

    TbcAnyVal cret;
    cret.val = JS_NULL;
    TbcExecFrame cef;
    tbc_init_exec_frame_banks(&cef, ef->ctx, ef->fsp, ef->iters_acc, img, cw, cur);

    const uint64_t *extp = &caller_w->code[pc + 1u];
    for (uint16_t ix = 0; ix < b; ix++) {
        uint16_t areg = tbc_ext_u16(extp, ix);
        uint16_t dreg = cw->params[ix].dst_reg;
        switch (cw->params[ix].ty) {
        case TBC_TY_I32:
        case TBC_TY_BOOL:
        case TBC_TY_CMP_FN:
            cef.ri[dreg] = ef->ri[areg];
            break;
        case TBC_TY_F64:
            cef.rf[dreg] = ef->rf[areg];
            break;
        case TBC_TY_SEQ:
            cef.rs[dreg] = ef->rs[areg];
            break;
        case TBC_TY_STR:
            cef.rst[dreg] = ef->rst[areg];
            break;
        default:
            cef.rv[dreg] = ef->rv[areg];
            break;
        }
    }
    cef.out_ret = &cret;
    cef.out_agg = NULL;
    cef.out_caps = NULL;
    cef.rec_depth = ef->rec_depth + 1u;
    cef.ts = ts;

    int crc;
    if (!ts->interp_only && tbc_native_jit_ready() &&
        (cw->jit_fn != NULL || (cw->ok_calls >= 2u && tbc_compile_worker_native(img, cw)))) {
        img->jit_exec_depth++;
        crc = cw->jit_fn(&cef);
        img->jit_exec_depth--;
        if (crc == 0 && cw->ok_calls < 16u)
            cw->ok_calls++;
    } else {
        crc = tbc_interp_worker(&cef);
        if (crc == 0 && cw->ok_calls < 16u)
            cw->ok_calls++;
    }
    ts->reg_top = saved_reg_top;
    if (TLR_UNLIKELY(crc != 0))
        return (crc > 0) ? 1 : -1;
    if (sub != 0u)
        tbc_write_reg_any(ef, cw->ret_ty, dst, cret);
    return 0;
}
#endif

/* ---------- Lazy ES2022 Private Field & Brand Atom Resolution ---------- */

static JSAtom tbc_find_priv_atom_in_fn(JSContext *ctx, const uint8_t *fn_p, JSAtom field_atom,
                                       int depth)
{
    if (!fn_p || *(const uint16_t *)(fn_p + QJS_ABI_OFF_JSObject_class_id) !=
                     QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION)
        return JS_ATOM_NULL;
    const uint8_t *bc =
        *(const uint8_t *const *)(fn_p + QJS_ABI_OFF_JSObject_u_func_function_bytecode);
    if (!bc)
        return JS_ATOM_NULL;
    uint16_t cv_cnt = *(const uint16_t *)(bc + QJS_ABI_OFF_JSFunctionBytecode_closure_var_count);
    const uint8_t *cvs = *(const uint8_t *const *)(bc + QJS_ABI_OFF_JSFunctionBytecode_closure_var);
    if (cv_cnt == 0u || !cvs)
        return JS_ATOM_NULL;
    for (uint16_t i = 0; i < cv_cnt; i++) {
        JSAtom vn = *(const JSAtom *)(cvs + (size_t)i * 8u + 4u);
        JSValue sv;
        if (!tlr_read_capture(fn_p, i, 0, &sv))
            continue;
        if (vn == field_atom && JS_VALUE_GET_TAG(sv) == JS_TAG_SYMBOL) {
            JSAtom pa = JS_ValueToAtom(ctx, sv);
            if (pa == JS_ATOM_NULL)
                JS_FreeValue(ctx, JS_GetException(ctx));
            return pa;
        }
        if (depth == 0 && JS_VALUE_GET_TAG(sv) == JS_TAG_OBJECT) {
            JSAtom sub =
                tbc_find_priv_atom_in_fn(ctx, (const uint8_t *)JS_VALUE_GET_PTR(sv), field_atom, 1);
            if (sub != JS_ATOM_NULL)
                return sub;
        }
    }
    return JS_ATOM_NULL;
}

static JSAtom tbc_find_priv_atom_in_obj_methods(JSContext *ctx, const uint8_t *obj_p,
                                                JSAtom field_atom)
{
    if (!obj_p || (obj_p[QJS_ABI_OFF_JSObject_flags] & 0x08u))
        return JS_ATOM_NULL;
    const uint8_t *sh = *(const uint8_t *const *)(obj_p + QJS_ABI_OFF_JSObject_shape);
    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
    const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
    const JSValue *props = *(const JSValue *const *)(obj_p + QJS_ABI_OFF_JSObject_prop);
    for (uint32_t k = 0; k < pcnt; k++) {
        const uint8_t *sp = sp_base + ((size_t)k << 3);
        if (*(const JSAtom *)(sp + 4) == JS_ATOM_NULL)
            continue;
        uint32_t ptype = (*(const uint32_t *)sp >> 26) & 0x30u;
        if (ptype == 0u) {
            if (JS_VALUE_GET_TAG(props[k]) == JS_TAG_OBJECT) {
                JSAtom pa = tbc_find_priv_atom_in_fn(
                    ctx, (const uint8_t *)JS_VALUE_GET_PTR(props[k]), field_atom, 0);
                if (pa != JS_ATOM_NULL)
                    return pa;
            }
        } else if (ptype == 0x10u) {
            const uint8_t *const *gs = (const uint8_t *const *)&props[k];
            if (gs[0]) {
                JSAtom pa = tbc_find_priv_atom_in_fn(ctx, gs[0], field_atom, 0);
                if (pa != JS_ATOM_NULL)
                    return pa;
            }
            if (gs[1]) {
                JSAtom pa = tbc_find_priv_atom_in_fn(ctx, gs[1], field_atom, 0);
                if (pa != JS_ATOM_NULL)
                    return pa;
            }
        }
    }
    return JS_ATOM_NULL;
}

static JSAtom tbc_find_brand_atom_on_obj(JSContext *ctx, const uint8_t *obj_p)
{
    if (!obj_p || (obj_p[QJS_ABI_OFF_JSObject_flags] & 0x08u))
        return JS_ATOM_NULL;
    const uint8_t *sh = *(const uint8_t *const *)(obj_p + QJS_ABI_OFF_JSObject_shape);
    uint32_t pcnt = (uint32_t)*(const int *)(sh + QJS_ABI_OFF_JSShape_prop_count);
    uint32_t mask = *(const uint32_t *)(sh + QJS_ABI_OFF_JSShape_prop_hash_mask);
    const uint8_t *sp_base = sh + QJS_ABI_OFF_JSShape_hash_table + ((size_t)(mask + 1u) << 2);
    const JSValue *props = *(const JSValue *const *)(obj_p + QJS_ABI_OFF_JSObject_prop);
    for (uint32_t k = 0; k < pcnt; k++) {
        const uint8_t *sp = sp_base + ((size_t)k << 3);
        JSAtom pa = *(const JSAtom *)(sp + 4);
        uint32_t ptype = (*(const uint32_t *)sp >> 26) & 0x30u;
        if (pa != JS_ATOM_NULL && pa < 512u && ptype == 0u &&
            JS_VALUE_GET_TAG(props[k]) == JS_TAG_SYMBOL) {
            const char *cs = JS_AtomToCString(ctx, pa);
            bool is_br = (cs && strcmp(cs, "<brand>") == 0);
            if (cs)
                JS_FreeCString(ctx, cs);
            if (is_br) {
                JSAtom ba = JS_ValueToAtom(ctx, props[k]);
                if (ba == JS_ATOM_NULL)
                    JS_FreeValue(ctx, JS_GetException(ctx));
                return ba;
            }
        }
    }
    return JS_ATOM_NULL;
}

static JSValue tbc_locate_class_ctor(JSContext *ctx, const TbcRtRegistry *reg,
                                     const void *func_obj_ptr, JSAtom class_atom)
{
    if (func_obj_ptr) {
        const uint8_t *fp = (const uint8_t *)func_obj_ptr;
        if (*(const uint16_t *)(fp + QJS_ABI_OFF_JSObject_class_id) ==
            QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION) {
            const uint8_t *bc =
                *(const uint8_t *const *)(fp + QJS_ABI_OFF_JSObject_u_func_function_bytecode);
            if (bc) {
                uint16_t cv_cnt =
                    *(const uint16_t *)(bc + QJS_ABI_OFF_JSFunctionBytecode_closure_var_count);
                const uint8_t *cvs =
                    *(const uint8_t *const *)(bc + QJS_ABI_OFF_JSFunctionBytecode_closure_var);
                for (uint16_t i = 0; i < cv_cnt && cvs; i++) {
                    if (*(const JSAtom *)(cvs + (size_t)i * 8u + 4u) == class_atom) {
                        JSValue cv;
                        if (tlr_read_capture(fp, i, 0, &cv) && JS_IsObject(cv))
                            return JS_DupValue(ctx, cv);
                    }
                }
            }
            const void *hptr = *(const void *const *)(fp + QJS_ABI_OFF_JSObject_u_func_home_object);
            if (hptr) {
                JSValue hv = JS_MKPTR(JS_TAG_OBJECT, (void *)hptr);
                JSValue cands[2] = {hv, JS_GetProperty(ctx, hv, reg->ctor_atom)};
                if (JS_IsException(cands[1])) {
                    JS_FreeValue(ctx, JS_GetException(ctx));
                    cands[1] = JS_UNDEFINED;
                }
                for (int ci = 0; ci < 2; ci++) {
                    if (JS_IsObject(cands[ci])) {
                        JSValue nv = JS_GetProperty(ctx, cands[ci], reg->name_atom);
                        if (!JS_IsException(nv)) {
                            JSAtom na = JS_IsString(nv) ? JS_ValueToAtom(ctx, nv) : JS_ATOM_NULL;
                            JS_FreeValue(ctx, nv);
                            if (na != JS_ATOM_NULL) {
                                bool match = (na == class_atom);
                                JS_FreeAtom(ctx, na);
                                if (match) {
                                    JSValue ret = JS_DupValue(ctx, cands[ci]);
                                    JS_FreeValue(ctx, cands[1]);
                                    return ret;
                                }
                            }
                        } else {
                            JS_FreeValue(ctx, JS_GetException(ctx));
                        }
                    }
                }
                JS_FreeValue(ctx, cands[1]);
            }
        }
    }
    JSValue roots[2] = {reg->global_var_obj, reg->global_obj};
    for (int ri = 0; ri < 2; ri++) {
        if (JS_IsObject(roots[ri])) {
            int has = JS_HasProperty(ctx, roots[ri], class_atom);
            if (has > 0) {
                JSValue cv = JS_GetProperty(ctx, roots[ri], class_atom);
                if (!JS_IsException(cv)) {
                    if (JS_IsObject(cv))
                        return cv;
                    JS_FreeValue(ctx, cv);
                } else {
                    JS_FreeValue(ctx, JS_GetException(ctx));
                }
            } else if (has < 0) {
                JS_FreeValue(ctx, JS_GetException(ctx));
            }
        }
    }
    return JS_UNDEFINED;
}

static TLR_NOINLINE bool tbc_ensure_image_atoms(JSContext *ctx, TbcImage *img)
{
    for (uint32_t i = 0; i < img->n_atoms; i++) {
        if (img->atoms[i] == JS_ATOM_NULL) {
            img->atoms[i] = JS_NewAtomLen(ctx, img->atom_slices[i].str, img->atom_slices[i].len);
            if (TLR_UNLIKELY(img->atoms[i] == JS_ATOM_NULL)) {
                JS_FreeValue(ctx, JS_GetException(ctx));
                return false;
            }
        }
    }
    for (uint32_t i = 0; i < img->n_priv_specs; i++) {
        TbcPrivAtomSpec *sp = &img->priv_specs[i];
        const char *astr = img->atom_slices[sp->atom_idx].str;
        uint16_t alen = img->atom_slices[sp->atom_idx].len;
        if (sp->is_brand) {
            if (sp->class_atom == JS_ATOM_NULL)
                sp->class_atom = JS_NewAtomLen(ctx, astr + 8u, (size_t)(alen - 8u));
            if (TLR_UNLIKELY(sp->class_atom == JS_ATOM_NULL)) {
                JS_FreeValue(ctx, JS_GetException(ctx));
                return false;
            }
        } else {
            if (sp->class_atom == JS_ATOM_NULL)
                sp->class_atom = JS_NewAtomLen(ctx, astr + 7u, sp->clen);
            if (sp->field_atom == JS_ATOM_NULL)
                sp->field_atom =
                    JS_NewAtomLen(ctx, astr + 8u + sp->clen, (size_t)alen - 8u - sp->clen);
            if (TLR_UNLIKELY(sp->class_atom == JS_ATOM_NULL || sp->field_atom == JS_ATOM_NULL)) {
                JS_FreeValue(ctx, JS_GetException(ctx));
                return false;
            }
        }
    }
    img->atoms_ready = 1u;
    return true;
}

static TLR_NOINLINE void tbc_resolve_priv_atoms(JSContext *ctx, const TbcRtRegistry *reg,
                                                TbcImage *img, const void *func_obj_ptr)
{
    for (uint32_t i = 0; i < img->n_priv_specs && img->n_priv_unresolved > 0u; i++) {
        TbcPrivAtomSpec *sp = &img->priv_specs[i];
        if (sp->resolved)
            continue;
        JSValue ctor_v = tbc_locate_class_ctor(ctx, reg, func_obj_ptr, sp->class_atom);
        if (!JS_IsObject(ctor_v))
            continue;
        const uint8_t *ctor_p = (const uint8_t *)JS_VALUE_GET_PTR(ctor_v);
        JSValue proto_v = JS_GetProperty(ctx, ctor_v, reg->proto_atom);
        if (JS_IsException(proto_v)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            proto_v = JS_UNDEFINED;
        }
        const uint8_t *proto_p =
            JS_IsObject(proto_v) ? (const uint8_t *)JS_VALUE_GET_PTR(proto_v) : NULL;
        JSAtom resolved = JS_ATOM_NULL;
        if (sp->is_brand) {
            if (proto_p)
                resolved = tbc_find_brand_atom_on_obj(ctx, proto_p);
            if (resolved == JS_ATOM_NULL)
                resolved = tbc_find_brand_atom_on_obj(ctx, ctor_p);
        } else {
            resolved = tbc_find_priv_atom_in_fn(ctx, ctor_p, sp->field_atom, 0);
            if (resolved == JS_ATOM_NULL && proto_p)
                resolved = tbc_find_priv_atom_in_obj_methods(ctx, proto_p, sp->field_atom);
            if (resolved == JS_ATOM_NULL)
                resolved = tbc_find_priv_atom_in_obj_methods(ctx, ctor_p, sp->field_atom);
        }
        JS_FreeValue(ctx, proto_v);
        JS_FreeValue(ctx, ctor_v);
        if (resolved != JS_ATOM_NULL) {
            if (img->atoms[sp->atom_idx] != JS_ATOM_NULL)
                JS_FreeAtom(ctx, img->atoms[sp->atom_idx]);
            img->atoms[sp->atom_idx] = resolved;
            sp->resolved = 1u;
            img->n_priv_unresolved--;
        }
    }
}

/* ---------- Universal Zero-Frame Kernel Entry Point ---------- */

static int tbc_zf_kernel_entry(JSContext *ctx, void *b_ptr, void *func_obj_ptr, JSValue this_val,
                               int argc, const JSValue *argv, const uint16_t *cap_map,
                               JSValue *out_ret)
{
    uint16_t kid1 = JS_TalariaGetKernelId(b_ptr);
    if (TLR_UNLIKELY(kid1 == 0u || !ctx))
        return -1;

    if (TLR_UNLIKELY(!__tlr_ts || !__tlr_ts->cur_rt || __tlr_ts->cur_rt->rt != JS_GetRuntime(ctx) ||
                     __tlr_ts->cur_rt->ctx != ctx)) {
        if (!tbc_ensure_ctx_reg(ctx, NULL))
            return -1;
    }
    TbcRtRegistry *reg = __tlr_ts->cur_rt;
    if (TLR_UNLIKELY((uint32_t)(kid1 - 1u) >= reg->kern_count))
        return -1;
    if (TLR_UNLIKELY(__tlr_fs_depth >= 32u))
        return -1;

    TbcImage *img = reg->krefs[kid1 - 1u].img;
    if (TLR_UNLIKELY(!img->atoms_ready && !tbc_ensure_image_atoms(ctx, img)))
        return -1;
    if (TLR_UNLIKELY(img->n_priv_unresolved > 0u))
        tbc_resolve_priv_atoms(ctx, reg, img, func_obj_ptr);
    TbcKernel *k = &img->kernels[reg->krefs[kid1 - 1u].local_kidx];
    TbcWorker *w = &img->workers[k->worker_idx];
    __tlr_ts->cur_len_atom = reg->len_atom;

    TlrThreadState *ts = __tlr_ts;
    TlrFrameState *fsp = &ts->fs_pool[ts->fs_depth++];
    tlr_frame_begin(fsp);
    size_t saved_reg_top = ts->reg_top;

    if (TLR_UNLIKELY(k->n_shell_params > 32u ||
                     saved_reg_top + w->frame_qwords > TLR_REG_ARENA_QWORDS))
        goto shell_deopt;

    uint64_t *cur = &ts->reg_arena[saved_reg_top];
    ts->reg_top = saved_reg_top + w->frame_qwords;
    uint32_t iters = 0;
    TbcExecFrame ef;
    tbc_init_exec_frame_banks(&ef, ctx, fsp, &iters, img, w, cur);
    double *rf = ef.rf;
    JSValue *rv = ef.rv;
    TlrSeqDesc **rs = ef.rs;
    TlrStrDesc **rst = ef.rst;
    int32_t *ri = ef.ri;

    for (uint8_t ix = 0; ix < k->n_shell_params; ix++) {
        const TbcShellParam *sp = &k->shell_params[ix];
        uint16_t dreg = w->params[ix].dst_reg;
        if (sp->src_kind == TBC_PSRC_ARG_PRESENT) {
            ri[dreg] = ((int)sp->src_idx < argc && !JS_IsUndefined(argv[sp->src_idx])) ? 1 : 0;
            continue;
        }
        if (sp->src_kind == TBC_PSRC_ARG_NON_NULLISH) {
            ri[dreg] = ((int)sp->src_idx < argc && !JS_IsUndefined(argv[sp->src_idx]) &&
                        !JS_IsNull(argv[sp->src_idx]))
                           ? 1
                           : 0;
            continue;
        }
        JSValue p_src;
        if (sp->src_kind == TBC_PSRC_THIS) {
            p_src = this_val;
        } else if (sp->src_kind == TBC_PSRC_CAPTURE) {
            int req_mut = (sp->p_flags & TBC_PFLAG_REQ_MUT_CAP) ? 1 : 0;
            if (TLR_UNLIKELY(!cap_map || !tlr_read_capture(func_obj_ptr, cap_map[sp->src_idx],
                                                           req_mut, &p_src)))
                goto shell_deopt;
        } else {
            p_src = ((int)sp->src_idx < argc) ? argv[sp->src_idx] : JS_UNDEFINED;
            if (TLR_UNLIKELY(JS_IsUndefined(p_src) ||
                             ((sp->ext_flags & (TBC_PEXT_NULLISH_DEF | TBC_PEXT_NULLABLE_OPT)) &&
                              JS_IsNull(p_src)))) {
                if (sp->p_flags & TBC_PFLAG_DYN_DEFAULT) {
                    if (sp->unbox_ty == TBC_TY_I32 || sp->unbox_ty == TBC_TY_BOOL ||
                        sp->unbox_ty == TBC_TY_CMP_FN)
                        ri[dreg] = 0;
                    else if (sp->unbox_ty == TBC_TY_F64)
                        rf[dreg] = 0.0;
                    else if (sp->unbox_ty == TBC_TY_SEQ)
                        rs[dreg] = NULL;
                    else if (sp->unbox_ty == TBC_TY_STR)
                        rst[dreg] = NULL;
                    else
                        rv[dreg] = JS_NULL;
                    continue;
                }
                if (sp->p_flags & TBC_PFLAG_CONST_DEFAULT) {
                    if (sp->def_kind == TBC_PDEF_I32) {
                        ri[dreg] = (sp->unbox_ty == TBC_TY_CMP_FN && sp->def_val != 0)
                                       ? (sp->def_val + (int32_t)img->cid_base)
                                       : sp->def_val;
                    } else if (sp->def_kind == TBC_PDEF_F64) {
                        rf[dreg] = img->f64_pool[(uint32_t)sp->def_val];
                    } else if (sp->def_kind == TBC_PDEF_CSTR) {
                        rst[dreg] = &img->cstrs[(uint32_t)sp->def_val];
                    } else if (sp->unbox_ty == TBC_TY_SEQ) {
                        rs[dreg] = NULL;
                    } else if (sp->unbox_ty == TBC_TY_STR) {
                        rst[dreg] = NULL;
                    } else {
                        rv[dreg] = JS_NULL;
                    }
                    continue;
                }
                if (sp->ext_flags & TBC_PEXT_NULLABLE_OPT) {
                    if (sp->unbox_ty == TBC_TY_SEQ)
                        rs[dreg] = NULL;
                    else if (sp->unbox_ty == TBC_TY_STR)
                        rst[dreg] = NULL;
                    else
                        rv[dreg] = JS_NULL;
                    continue;
                }
            }
        }
        switch (sp->unbox_ty) {
        case TBC_TY_I32:
            if (sp->ext_flags & TBC_PEXT_BIT_I32) {
                if (TLR_UNLIKELY(!tlr_try_unbox_i32_bit(p_src, &ri[dreg])))
                    goto shell_deopt;
            } else if (sp->ext_flags & TBC_PEXT_ALLOW_BOOL) {
                if (TLR_UNLIKELY(!tlr_try_unbox_i32_or_bool(p_src, &ri[dreg])))
                    goto shell_deopt;
            } else {
                if (TLR_UNLIKELY(!tlr_try_unbox_i32(p_src, &ri[dreg])))
                    goto shell_deopt;
            }
            break;
        case TBC_TY_F64:
            if (sp->ext_flags & TBC_PEXT_ALLOW_BOOL) {
                if (TLR_UNLIKELY(!tlr_try_unbox_f64_or_bool(p_src, &rf[dreg])))
                    goto shell_deopt;
            } else {
                if (TLR_UNLIKELY(!tlr_try_unbox_f64(p_src, &rf[dreg])))
                    goto shell_deopt;
            }
            break;
        case TBC_TY_BOOL:
            if (sp->p_flags & TBC_PFLAG_TRUTHY_BOOL) {
                int tb = JS_ToBool(ctx, p_src);
                if (TLR_UNLIKELY(tb < 0))
                    goto shell_deopt;
                ri[dreg] = tb;
            } else {
                if (TLR_UNLIKELY(JS_VALUE_GET_TAG(p_src) != JS_TAG_BOOL))
                    goto shell_deopt;
                ri[dreg] = JS_VALUE_GET_BOOL(p_src);
            }
            break;
        case TBC_TY_SEQ:
            if (JS_VALUE_GET_TAG(p_src) == JS_TAG_NULL) {
                rs[dreg] = NULL;
            } else {
                rs[dreg] = tlr_bind_seq(ctx, fsp, p_src, (sp->p_flags & TBC_PFLAG_SEQ_RO) ? 1 : 0,
                                        (sp->p_flags & TBC_PFLAG_SEQ_REQ_ITER) ? 1 : 0,
                                        (sp->p_flags & TBC_PFLAG_SEQ_SNAP) ? 1 : 0,
                                        (sp->p_flags & TBC_PFLAG_SEQ_BOXED) ? 1 : 0);
                if (TLR_UNLIKELY(!rs[dreg]))
                    goto shell_deopt;
            }
            break;
        case TBC_TY_STR:
            if (JS_VALUE_GET_TAG(p_src) == JS_TAG_NULL) {
                rst[dreg] = NULL;
            } else {
                rst[dreg] = (sp->ext_flags & TBC_PEXT_COERCE_STR)
                                ? tlr_bind_str_or_prim(ctx, fsp, p_src)
                                : tlr_bind_str(ctx, fsp, p_src);
                if (TLR_UNLIKELY(!rst[dreg]))
                    goto shell_deopt;
            }
            break;
        case TBC_TY_CMP_FN:
            if (JS_IsUndefined(p_src)) {
                ri[dreg] = 0;
            } else {
                ri[dreg] = tlr_extract_cmp_id(p_src);
                if (TLR_UNLIKELY(ri[dreg] == 0))
                    goto shell_deopt;
            }
            break;
        case TBC_TY_BOXED:
            rv[dreg] = p_src;
            break;
        default:
            if (TLR_UNLIKELY(!tlr_is_plain_obj_tag(JS_VALUE_GET_TAG(p_src))))
                goto shell_deopt;
            rv[dreg] = p_src;
            break;
        }
    }

    TbcAnyVal raw_ret;
    TbcAnyVal agg_vals[16];
    TbcAnyVal cap_vals[24];
    raw_ret.val = JS_NULL;
    if (TLR_UNLIKELY(w->n_agg_fields > 0u)) {
        for (uint8_t fi = 0; fi < w->n_agg_fields && fi < 16u; fi++)
            agg_vals[fi].val = JS_NULL;
    }
    if (TLR_UNLIKELY(k->n_mut_caps > 0u)) {
        for (uint8_t ci = 0; ci < k->n_mut_caps && ci < 24u; ci++)
            cap_vals[ci].val = JS_NULL;
    }
    ef.out_ret = &raw_ret;
    ef.out_agg = agg_vals;
    ef.out_caps = cap_vals;
    ef.rec_depth = 1u;
    ef.ts = ts;

    int wrc;
#if TBC_HAS_NATIVE_JIT
    uint32_t jit_thresh = (w->has_loop && w->n_val == 0u && w->code_len >= 16u)
                              ? ((w->code_len >= 24u) ? 0u : 2u)
                              : ((!ts->jit_mode && w->has_loop) ? 4u : 8u);
    if (!ts->interp_only && tbc_native_jit_ready() &&
        (w->jit_fn != NULL || (w->ok_calls >= jit_thresh && tbc_compile_worker_native(img, w)))) {
        img->jit_exec_depth++;
        wrc = w->jit_fn(&ef);
        img->jit_exec_depth--;
        if (wrc == 0 && w->ok_calls < 16u)
            w->ok_calls++;
    } else
#endif
    {
        wrc = tbc_interp_worker(&ef);
        if (wrc == 0) {
            uint32_t fast_iters = ts->jit_mode ? 64u : 16u;
            if (iters >= fast_iters || (iters == 0u && w->code_len >= 96u && w->ok_calls >= 6u))
                w->ok_calls = 8u;
            else if (w->ok_calls < 16u)
                w->ok_calls++;
        }
    }
    ts->reg_top = saved_reg_top;
    if (fsp->saved_rt) {
        __tlr_ts->cur_rt = fsp->saved_rt;
        fsp->saved_rt->ctx = fsp->saved_ctx;
        __tlr_ts->cur_len_atom = fsp->saved_len_atom;
    }
    if (TLR_UNLIKELY(wrc != 0)) {
        if (wrc > 0) {
            tlr_frame_abort(ctx, fsp);
            TLR_INC64(&__tbc_aot_hits);
            *out_ret = JS_EXCEPTION;
            return 1;
        }
        TLR_INC64(&__tbc_body_deopts);
        goto shell_deopt;
    }

    JSValue boxed_ret;
    if (w->ret_ty == TBC_TY_AGG) {
        JSValue fvals[16];
        for (uint8_t fi = 0; fi < w->n_agg_fields; fi++) {
            fvals[fi] = tbc_box_owned_any(ctx, fsp, w->agg_fields[fi].ty, agg_vals[fi]);
            if (TLR_UNLIKELY(JS_IsException(fvals[fi]))) {
                for (uint8_t j = 0; j < fi; j++)
                    JS_FreeValue(ctx, fvals[j]);
                tlr_frame_abort(ctx, fsp);
                *out_ret = JS_EXCEPTION;
                return 1;
            }
        }
        if (w->agg_is_tuple) {
            boxed_ret = (w->n_agg_fields == 0u) ? JS_NewArray(ctx)
                                                : JS_NewArrayFrom(ctx, (int)w->n_agg_fields, fvals);
        } else if (w->n_agg_fields == 0u) {
            boxed_ret = JS_NewObject(ctx);
        } else {
            JSAtom fatoms[16];
            for (uint8_t fi = 0; fi < w->n_agg_fields; fi++)
                fatoms[fi] = img->atoms[w->agg_fields[fi].atom_idx];
            boxed_ret = JS_TalariaNewShapedObject(ctx, &w->ret_agg_tmpl, (int)w->n_agg_fields,
                                                  fatoms, fvals);
        }
        if (TLR_UNLIKELY(JS_IsException(boxed_ret))) {
            tlr_frame_abort(ctx, fsp);
            *out_ret = JS_EXCEPTION;
            return 1;
        }
    } else if (w->ret_ty == TBC_TY_VOID) {
        boxed_ret = JS_UNDEFINED;
    } else {
        boxed_ret = tbc_box_owned_any(ctx, fsp, w->ret_ty, raw_ret);
        if (TLR_UNLIKELY(JS_IsException(boxed_ret))) {
            tlr_frame_abort(ctx, fsp);
            *out_ret = JS_EXCEPTION;
            return 1;
        }
    }

    JSValue boxed_caps[24];
    for (uint8_t ci = 0; ci < k->n_mut_caps; ci++) {
        boxed_caps[ci] = tbc_box_owned_any(ctx, fsp, w->mut_cap_tys[ci], cap_vals[ci]);
        if (TLR_UNLIKELY(JS_IsException(boxed_caps[ci]))) {
            JS_FreeValue(ctx, boxed_ret);
            for (uint8_t j = 0; j < ci; j++)
                JS_FreeValue(ctx, boxed_caps[j]);
            tlr_frame_abort(ctx, fsp);
            *out_ret = JS_EXCEPTION;
            return 1;
        }
    }

    bool is_pub_img = !tbc_require_hits_cached();
    bool has_rw_arr = (k->flags & 1u) ? false : fsp->has_rw_jsarray;
    bool has_prop_commit = (fsp->prop_write_count > 0) || (is_pub_img && w->has_set_prop &&
                                                           (__tlr_undo_top > fsp->saved_undo_top));
    bool is_self_rec_ro =
        !__tlr_jit_mode && ((w->flags & 1u) != 0u) && !w->has_set_prop && !fsp->has_rw_jsarray;
    bool is_pub_obj_kern = is_pub_img && ((k->flags & 6u) != 0u) && !is_self_rec_ro &&
                           !(!__tlr_jit_mode && w->has_sub_arr) &&
                           !(!__tlr_jit_mode && fsp->ext_called);
    bool has_commit_cost =
        has_rw_arr || has_prop_commit || ((__tlr_kept_top - fsp->saved_kept_top) > 8u);
    if (TLR_UNLIKELY(!tlr_frame_commit(ctx, fsp))) {
        JS_FreeValue(ctx, boxed_ret);
        for (uint8_t ci = 0; ci < k->n_mut_caps; ci++)
            JS_FreeValue(ctx, boxed_caps[ci]);
        *out_ret = JS_EXCEPTION;
        return 1;
    }

    for (uint8_t ci = 0; ci < k->n_mut_caps; ci++)
        tlr_write_capture(ctx, func_obj_ptr, cap_map[k->mut_cap_slots[ci]], boxed_caps[ci]);

    TLR_INC64(&__tbc_aot_hits);
    int rc_ok = 0;
    bool has_loop_or_rec = (w->has_loop != 0u) || ((w->flags & 1u) != 0u);
    uint32_t win = __tlr_jit_mode ? (has_loop_or_rec ? 8u : 2u) : (has_loop_or_rec ? 12u : 4u);
    bool has_cmp_undo_mut = is_pub_img && w->has_call_cmp &&
                            (fsp->has_rw_jsarray || (__tlr_undo_top > fsp->saved_undo_top + 4u));
    if (TLR_UNLIKELY(
            has_cmp_undo_mut ||
            (fsp->js_call_count > 0u && !tbc_require_hits_cached() &&
             (__tlr_jit_mode ? (fsp->js_call_count >= 8u || iters < 32u)
                             : (fsp->js_call_count >= 16u &&
                                (uint64_t)fsp->js_call_count * 8ULL >= (uint64_t)iters))) ||
            (!(!__tlr_jit_mode && w->has_sub_arr) && k->prof_calls < win &&
             tlr_prof_should_unbind(has_loop_or_rec, is_pub_obj_kern, has_rw_arr, has_prop_commit,
                                    has_commit_cost, &k->prof_calls, &k->prof_work, &k->prof_iters,
                                    iters, k->body_weight, k->entry_weight)))) {
        tbc_record_prof_unbound_kid(reg, b_ptr, kid1);
        TLR_INC64(&__tbc_prof_unbinds);
        rc_ok = -2;
    }
    *out_ret = boxed_ret;
    return rc_ok;

shell_deopt:
    ts->reg_top = saved_reg_top;
    tlr_frame_abort(ctx, fsp);
    TLR_INC64(&__tbc_deopt_hits);
    return -1;
}

/* ---------- Binary Deserializer & Runtime Cleanup ---------- */

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
} TbcReader;

static inline bool tbc_rd_u8(TbcReader *r, uint8_t *out)
{
    if (TLR_UNLIKELY(r->end - r->p < 1))
        return false;
    *out = *r->p++;
    return true;
}

static inline bool tbc_rd_u16(TbcReader *r, uint16_t *out)
{
    if (TLR_UNLIKELY(r->end - r->p < 2))
        return false;
    *out = (uint16_t)r->p[0] | ((uint16_t)r->p[1] << 8);
    r->p += 2;
    return true;
}

static inline bool tbc_rd_u32(TbcReader *r, uint32_t *out)
{
    if (TLR_UNLIKELY(r->end - r->p < 4))
        return false;
    *out = (uint32_t)r->p[0] | ((uint32_t)r->p[1] << 8) | ((uint32_t)r->p[2] << 16) |
           ((uint32_t)r->p[3] << 24);
    r->p += 4;
    return true;
}

static inline bool tbc_rd_i32(TbcReader *r, int32_t *out)
{
    uint32_t u;
    if (!tbc_rd_u32(r, &u))
        return false;
    *out = (int32_t)u;
    return true;
}

static inline bool tbc_rd_align8(TbcReader *r, const uint8_t *base)
{
    size_t off = (size_t)(r->p - base);
    size_t pad = (8u - (off & 7u)) & 7u;
    if (TLR_UNLIKELY((size_t)(r->end - r->p) < pad))
        return false;
    r->p += pad;
    return true;
}

static void *tbc_arena_alloc(TbcImage *img, size_t bytes)
{
    size_t sz = (bytes + 7u) & ~(size_t)7u;
    if (sz == 0u)
        sz = 8u;
    TbcArenaChunk *ch = img->arena;
    if (!ch || ch->used + sz > ch->cap) {
        size_t ncap = (ch && ch->cap >= 4096u) ? ch->cap * 2u : 8192u;
        if (ncap < sz)
            ncap = sz;
        TbcArenaChunk *nc = (TbcArenaChunk *)calloc(1u, sizeof(TbcArenaChunk) + ncap);
        if (!nc)
            return NULL;
        nc->cap = ncap;
        nc->next = ch;
        img->arena = nc;
        ch = nc;
    }
    void *ptr = ch->data + ch->used;
    ch->used += sz;
    return ptr;
}

static void tbc_free_image(JSRuntime *rt, TbcImage *img)
{
    if (!img)
        return;
    if (img->atoms && rt) {
        for (uint32_t i = 0; i < img->n_atoms; i++) {
            if (img->atoms[i] != JS_ATOM_NULL)
                JS_FreeAtomRT(rt, img->atoms[i]);
        }
    }
    if (img->priv_specs && rt) {
        for (uint32_t i = 0; i < img->n_priv_specs; i++) {
            if (img->priv_specs[i].class_atom != JS_ATOM_NULL)
                JS_FreeAtomRT(rt, img->priv_specs[i].class_atom);
            if (img->priv_specs[i].field_atom != JS_ATOM_NULL)
                JS_FreeAtomRT(rt, img->priv_specs[i].field_atom);
        }
    }
    if (img->workers) {
        for (uint32_t i = 0; i < img->n_workers; i++) {
            TbcWorker *w = &img->workers[i];
            tbc_free_worker_jit(w);
            if (rt) {
                if (!JS_IsUndefined(w->ret_agg_tmpl))
                    JS_FreeValueRT(rt, w->ret_agg_tmpl);
                for (uint16_t si = 0; w->shape_tmpls && si < w->n_shape_ic; si++) {
                    if (!JS_IsUndefined(w->shape_tmpls[si]))
                        JS_FreeValueRT(rt, w->shape_tmpls[si]);
                }
            }
        }
    }
    tbc_free_image_jit_slabs(img);
    while (img->arena) {
        TbcArenaChunk *nx = img->arena->next;
        free(img->arena);
        img->arena = nx;
    }
    free(img);
}

static void tbc_on_rt_free(JSRuntime *rt)
{
    if (!rt)
        return;
    TbcRtRegistry *reg = NULL;
    tbc_lock();
    for (uint32_t i = 0; i < g_tbc_reg_cap; i++) {
        if (g_tbc_regs[i] && g_tbc_regs[i]->rt == rt) {
            reg = g_tbc_regs[i];
            g_tbc_regs[i] = NULL;
            if (g_tbc_reg_live > 0 && --g_tbc_reg_live == 0) {
                free(g_tbc_regs);
                g_tbc_regs = NULL;
                g_tbc_reg_cap = 0;
            }
            break;
        }
    }
    tbc_unlock();
    if (!reg)
        return;
    if (__tlr_ts && __tlr_ts->cur_rt == reg) {
        __tlr_ts->cur_rt = NULL;
        __tlr_ts->cur_len_atom = JS_ATOM_NULL;
    }
    if (reg->arr_push_atom != JS_ATOM_NULL)
        JS_FreeAtomRT(rt, reg->arr_push_atom);
    if (reg->arr_join_atom != JS_ATOM_NULL)
        JS_FreeAtomRT(rt, reg->arr_join_atom);
    if (reg->proto_atom != JS_ATOM_NULL)
        JS_FreeAtomRT(rt, reg->proto_atom);
    if (reg->ctor_atom != JS_ATOM_NULL)
        JS_FreeAtomRT(rt, reg->ctor_atom);
    if (reg->name_atom != JS_ATOM_NULL)
        JS_FreeAtomRT(rt, reg->name_atom);
    if (reg->len_atom != JS_ATOM_NULL)
        JS_FreeAtomRT(rt, reg->len_atom);
    for (uint32_t i = 0; i < reg->img_count; i++)
        tbc_free_image(rt, reg->images[i]);
    free(reg->images);
    free(reg->descs);
    free(reg->krefs);
    free(reg);
}

TLR_HIDDEN int JS_TalariaRegisterTbcBlob(JSContext *ctx, const uint8_t *buf, size_t len,
                                         uint16_t *out_kid_base, uint16_t *out_cid_base)
{
    if (out_kid_base)
        *out_kid_base = 0;
    if (out_cid_base)
        *out_cid_base = 0;
    if (TLR_UNLIKELY(!ctx || !buf || len < 32u))
        return -1;
    if (buf[0] != TBC_MAGIC0 || buf[1] != TBC_MAGIC1 || buf[2] != TBC_MAGIC2 ||
        buf[3] != TBC_VERSION)
        return -1;

    TLR_STORE32(&__tbc_any_registered, 1);
    tlr_init_ascii_once();
    JSRuntime *rt = JS_GetRuntime(ctx);

    TbcReader r = {buf + 4u, buf + len};
    uint32_t flags = 0, n_atoms = 0, n_strs = 0, n_f64 = 0, n_workers = 0, n_kernels = 0,
             n_cmps = 0;
    if (!tbc_rd_u32(&r, &flags) || !tbc_rd_u32(&r, &n_atoms) || !tbc_rd_u32(&r, &n_strs) ||
        !tbc_rd_u32(&r, &n_f64) || !tbc_rd_u32(&r, &n_workers) || !tbc_rd_u32(&r, &n_kernels) ||
        !tbc_rd_u32(&r, &n_cmps))
        return -1;
    if (n_kernels == 0u || n_kernels > 32767u || n_workers == 0u || n_workers > 65535u ||
        n_atoms > 65535u || n_strs > 65535u || n_f64 > 262144u || n_cmps > 32767u)
        return -1;

    TbcImage *img = (TbcImage *)calloc(1, sizeof(TbcImage));
    if (!img)
        return -1;
    size_t init_arena = len + (size_t)n_workers * sizeof(TbcWorker) +
                        (size_t)n_kernels * sizeof(TbcKernel) +
                        (size_t)n_atoms * (sizeof(JSAtom) + sizeof(TbcAtomSlice)) +
                        (size_t)n_strs * sizeof(TlrStrDesc) + 1024u;
    img->arena = (TbcArenaChunk *)calloc(1u, sizeof(TbcArenaChunk) + init_arena);
    if (!img->arena)
        goto fail;
    img->arena->cap = init_arena;
    img->n_atoms = n_atoms;
    img->n_strs = n_strs;
    img->n_f64 = n_f64;
    img->n_workers = n_workers;
    img->n_kernels = n_kernels;
    img->n_cmps = n_cmps;

    /* 1. Atoms (deferred JSAtom interning until first kernel execution) */
    if (n_atoms > 0u) {
        img->atoms = (JSAtom *)tbc_arena_alloc(img, (size_t)n_atoms * sizeof(JSAtom));
        img->atom_slices =
            (TbcAtomSlice *)tbc_arena_alloc(img, (size_t)n_atoms * sizeof(TbcAtomSlice));
        if (!img->atoms || !img->atom_slices)
            goto fail;
        uint32_t priv_cnt = 0;
        for (uint32_t i = 0; i < n_atoms; i++) {
            uint16_t alen = 0;
            if (!tbc_rd_u16(&r, &alen) || (size_t)(r.end - r.p) < alen)
                goto fail;
            char *acopy = (char *)tbc_arena_alloc(img, (size_t)alen + 1u);
            if (!acopy)
                goto fail;
            if (alen > 0u)
                memcpy(acopy, r.p, alen);
            r.p += alen;
            img->atom_slices[i].str = acopy;
            img->atom_slices[i].len = alen;
            if ((alen > 8u && memcmp(acopy, "@@priv:", 7u) == 0) ||
                (alen > 8u && memcmp(acopy, "@@brand:", 8u) == 0))
                priv_cnt++;
        }
        if (priv_cnt > 0u) {
            img->priv_specs =
                (TbcPrivAtomSpec *)tbc_arena_alloc(img, (size_t)priv_cnt * sizeof(TbcPrivAtomSpec));
            if (!img->priv_specs)
                goto fail;
            for (uint32_t i = 0; i < n_atoms; i++) {
                const char *astr = img->atom_slices[i].str;
                uint16_t alen = img->atom_slices[i].len;
                if (alen > 8u && memcmp(astr, "@@brand:", 8u) == 0) {
                    TbcPrivAtomSpec *sp = &img->priv_specs[img->n_priv_specs++];
                    sp->atom_idx = (uint16_t)i;
                    sp->is_brand = 1u;
                    img->n_priv_unresolved++;
                } else if (alen > 8u && memcmp(astr, "@@priv:", 7u) == 0) {
                    const char *sep = (const char *)memchr(astr + 7u, ':', (size_t)(alen - 7u));
                    if (!sep || (size_t)(sep - (astr + 7u)) == 0u)
                        goto fail;
                    size_t clen = (size_t)(sep - (astr + 7u));
                    size_t flen = (size_t)alen - 7u - clen - 1u;
                    if (flen < 2u || sep[1] != '#')
                        goto fail;
                    TbcPrivAtomSpec *sp = &img->priv_specs[img->n_priv_specs++];
                    sp->atom_idx = (uint16_t)i;
                    sp->clen = (uint16_t)clen;
                    sp->is_brand = 0u;
                    img->n_priv_unresolved++;
                }
            }
        }
    } else {
        img->atoms_ready = 1u;
    }

    /* 2. Static String Pool */
    if (n_strs > 0u) {
        img->cstrs = (TlrStrDesc *)tbc_arena_alloc(img, (size_t)n_strs * sizeof(TlrStrDesc));
        if (!img->cstrs)
            goto fail;
        for (uint32_t i = 0; i < n_strs; i++) {
            uint8_t kind = 0;
            uint32_t slen = 0;
            if (!tbc_rd_u8(&r, &kind) || !tbc_rd_u32(&r, &slen) || slen > (16u << 20))
                goto fail;
            size_t bsz = (kind == 2u) ? ((size_t)slen * 2u) : (size_t)slen;
            if ((size_t)(r.end - r.p) < bsz)
                goto fail;
            uint8_t *cp = (uint8_t *)tbc_arena_alloc(img, bsz + 2u);
            if (!cp)
                goto fail;
            if (bsz > 0u) {
                memcpy(cp, r.p, bsz);
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) &&                                    \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
                if (kind == 2u) {
                    for (uint32_t ci = 0; ci < slen; ci++) {
                        uint8_t t0 = cp[ci * 2u];
                        cp[ci * 2u] = cp[ci * 2u + 1u];
                        cp[ci * 2u + 1u] = t0;
                    }
                }
#endif
            }
            r.p += bsz;
            img->cstrs[i].obj = JS_UNDEFINED;
            img->cstrs[i].raw = cp;
            img->cstrs[i].len = slen;
            img->cstrs[i].lazy_utf8 = (kind == 0u) ? (const char *)cp : NULL;
            img->cstrs[i].lazy_blen = (kind == 0u) ? slen : 0xFFFFFFFFu;
            img->cstrs[i].is_wide = (kind == 2u) ? 1u : 0u;
        }
    }

    /* 3. Float64 Pool */
    if (!tbc_rd_align8(&r, buf))
        goto fail;
    if (n_f64 > 0u) {
        size_t fbytes = (size_t)n_f64 * sizeof(double);
        if ((size_t)(r.end - r.p) < fbytes)
            goto fail;
        img->f64_pool = (double *)tbc_arena_alloc(img, fbytes);
        if (!img->f64_pool)
            goto fail;
        memcpy(img->f64_pool, r.p, fbytes);
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) &&                                    \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
        for (uint32_t fi = 0; fi < n_f64; fi++) {
            const uint8_t *sp = r.p + (size_t)fi * 8u;
            uint64_t u = (uint64_t)sp[0] | ((uint64_t)sp[1] << 8) | ((uint64_t)sp[2] << 16) |
                         ((uint64_t)sp[3] << 24) | ((uint64_t)sp[4] << 32) |
                         ((uint64_t)sp[5] << 40) | ((uint64_t)sp[6] << 48) |
                         ((uint64_t)sp[7] << 56);
            memcpy(&img->f64_pool[fi], &u, 8u);
        }
#endif
        r.p += fbytes;
    }

    /* 4. Comparator Table */
    if (n_cmps > 0u) {
        img->cmps = (TbcCmpEntry *)tbc_arena_alloc(img, (size_t)n_cmps * sizeof(TbcCmpEntry));
        if (!img->cmps)
            goto fail;
        for (uint32_t i = 0; i < n_cmps; i++) {
            if (!tbc_rd_i32(&r, &img->cmps[i].worker_idx) || !tbc_rd_u8(&r, &img->cmps[i].arity) ||
                !tbc_rd_u8(&r, &img->cmps[i].p0_ty) || !tbc_rd_u8(&r, &img->cmps[i].p1_ty) ||
                !tbc_rd_u8(&r, &img->cmps[i].ret_ty))
                goto fail;
        }
    }

    /* 5. Workers */
    img->workers = (TbcWorker *)tbc_arena_alloc(img, (size_t)n_workers * sizeof(TbcWorker));
    if (!img->workers)
        goto fail;
    for (uint32_t wi = 0; wi < n_workers; wi++) {
        TbcWorker *w = &img->workers[wi];
        w->ret_agg_tmpl = JS_UNDEFINED;
        if (!tbc_rd_u8(&r, &w->flags) || !tbc_rd_u8(&r, &w->ret_ty) ||
            !tbc_rd_u8(&r, &w->n_params) || !tbc_rd_u8(&r, &w->n_mut_caps) ||
            !tbc_rd_u8(&r, &w->n_agg_fields) || !tbc_rd_u8(&r, &w->agg_is_tuple) ||
            !tbc_rd_u16(&r, &w->n_i32) || !tbc_rd_u16(&r, &w->n_f64) ||
            !tbc_rd_u16(&r, &w->n_seq) || !tbc_rd_u16(&r, &w->n_str) ||
            !tbc_rd_u16(&r, &w->n_val) || !tbc_rd_u16(&r, &w->n_pic) ||
            !tbc_rd_u16(&r, &w->n_sroa) || !tbc_rd_u32(&r, &w->code_len))
            goto fail;
        if (w->code_len == 0u || w->code_len > (1u << 20) || w->n_agg_fields > 16u ||
            w->n_mut_caps > 24u || w->n_params > 32u)
            goto fail;
        w->frame_qwords = (uint32_t)w->n_f64 +
                          (uint32_t)(((size_t)w->n_val * sizeof(JSValue) + 7u) >> 3) +
                          (uint32_t)(((size_t)w->n_sroa * sizeof(TbcAnyVal) + 7u) >> 3) +
                          (uint32_t)w->n_seq + (uint32_t)w->n_str +
                          (((uint32_t)w->n_i32 + 1u) >> 1) + (((uint32_t)w->n_sroa + 7u) >> 3);
        if (w->n_params > 0u) {
            w->params =
                (TbcParamDesc *)tbc_arena_alloc(img, (size_t)w->n_params * sizeof(TbcParamDesc));
            if (!w->params)
                goto fail;
            for (uint8_t pi = 0; pi < w->n_params; pi++) {
                uint8_t pad = 0;
                if (!tbc_rd_u8(&r, &w->params[pi].ty) || !tbc_rd_u8(&r, &pad) ||
                    !tbc_rd_u16(&r, &w->params[pi].dst_reg))
                    goto fail;
            }
        }
        if (w->n_mut_caps > 0u) {
            w->mut_cap_tys = (uint8_t *)tbc_arena_alloc(img, w->n_mut_caps);
            if (!w->mut_cap_tys || (size_t)(r.end - r.p) < w->n_mut_caps)
                goto fail;
            memcpy(w->mut_cap_tys, r.p, w->n_mut_caps);
            r.p += w->n_mut_caps;
        }
        if (w->n_agg_fields > 0u) {
            w->agg_fields = (TbcAggFieldDesc *)tbc_arena_alloc(img, (size_t)w->n_agg_fields *
                                                                        sizeof(TbcAggFieldDesc));
            if (!w->agg_fields)
                goto fail;
            for (uint8_t ai = 0; ai < w->n_agg_fields; ai++) {
                uint8_t pad = 0;
                if (!tbc_rd_u8(&r, &w->agg_fields[ai].ty) || !tbc_rd_u8(&r, &pad) ||
                    !tbc_rd_u16(&r, &w->agg_fields[ai].atom_idx))
                    goto fail;
                if (!w->agg_is_tuple && w->agg_fields[ai].atom_idx >= n_atoms)
                    goto fail;
            }
        }
        if (w->n_sroa > 0u) {
            w->sroa_descs =
                (TbcSroaDesc *)tbc_arena_alloc(img, (size_t)w->n_sroa * sizeof(TbcSroaDesc));
            if (!w->sroa_descs)
                goto fail;
            for (uint16_t si = 0; si < w->n_sroa; si++) {
                uint8_t pad = 0;
                if (!tbc_rd_u16(&r, &w->sroa_descs[si].obj_reg) ||
                    !tbc_rd_u16(&r, &w->sroa_descs[si].atom_idx) ||
                    !tbc_rd_u8(&r, &w->sroa_descs[si].val_ty) || !tbc_rd_u8(&r, &pad) ||
                    !tbc_rd_u16(&r, &w->sroa_descs[si].pic_idx))
                    goto fail;
            }
        }
        if (w->n_pic > 0u) {
            w->pics = (TlrPropIC *)tbc_arena_alloc(img, (size_t)w->n_pic * sizeof(TlrPropIC));
            if (!w->pics)
                goto fail;
        }
        if (!tbc_rd_align8(&r, buf))
            goto fail;
        size_t cbytes = (size_t)w->code_len * sizeof(uint64_t);
        if ((size_t)(r.end - r.p) < cbytes)
            goto fail;
        w->code = (uint64_t *)tbc_arena_alloc(img, cbytes);
        if (!w->code)
            goto fail;
        memcpy(w->code, r.p, cbytes);
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) &&                                    \
    (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
        for (uint32_t ci = 0; ci < w->code_len; ci++) {
            const uint8_t *sp = r.p + (size_t)ci * 8u;
            w->code[ci] = (uint64_t)sp[0] | ((uint64_t)sp[1] << 8) | ((uint64_t)sp[2] << 16) |
                          ((uint64_t)sp[3] << 24) | ((uint64_t)sp[4] << 32) |
                          ((uint64_t)sp[5] << 40) | ((uint64_t)sp[6] << 48) |
                          ((uint64_t)sp[7] << 56);
        }
#endif
        r.p += cbytes;
        int32_t max_shape_ic = -1;
        uint64_t global_val_defs = 0ULL;
        uint64_t other_val_defs = 0ULL;
        for (uint8_t pi = 0; pi < w->n_params; pi++) {
            uint8_t pty = w->params[pi].ty;
            if ((pty == TBC_TY_PLAIN_OBJ || pty == TBC_TY_BOXED || pty == TBC_TY_NULL) &&
                w->params[pi].dst_reg < 64u)
                other_val_defs |= (1ULL << w->params[pi].dst_reg);
        }
        bool sroa_leaf_cand = true;
        for (uint32_t pc = 0; pc < w->code_len;) {
            uint64_t inst = w->code[pc];
            uint32_t ext = tbc_inst_ext_words(inst);
            if (TLR_UNLIKELY(pc + 1u + ext > w->code_len))
                goto fail;
            uint8_t op = TBC_INST_OP(inst);
            uint8_t sub = TBC_INST_SUB(inst);
            uint16_t dst = TBC_INST_DST(inst);
            if (op == TBC_OP_CONST_SPECIAL && (sub == 4u || sub == 5u)) {
                if (dst < 64u)
                    global_val_defs |= (1ULL << dst);
                else
                    sroa_leaf_cand = false;
            } else if ((op == TBC_OP_CONST_SPECIAL && (sub == 0u || sub == 1u)) ||
                       (op == TBC_OP_MOV_PTR && sub == 2u) || op == TBC_OP_BOX_VAL ||
                       op == TBC_OP_OBJ_ALLOC ||
                       (op == TBC_OP_GET_PROP &&
                        (sub == TBC_TY_PLAIN_OBJ || sub == TBC_TY_BOXED)) ||
                       (op == TBC_OP_DYN_PROP &&
                        (sub == TBC_TY_PLAIN_OBJ || sub == TBC_TY_BOXED)) ||
                       (op == TBC_OP_SEQ_GET && (sub == 2u || sub == 3u)) ||
                       (op == TBC_OP_SROA_LOAD && dst < 64u && w->n_sroa > TBC_INST_A(inst) &&
                        (w->sroa_descs[TBC_INST_A(inst)].val_ty == TBC_TY_PLAIN_OBJ ||
                         w->sroa_descs[TBC_INST_A(inst)].val_ty == TBC_TY_BOXED))) {
                if (dst < 64u)
                    other_val_defs |= (1ULL << dst);
            }
            if (op == TBC_OP_LOOP_TICK)
                w->has_loop = 1u;
            else if (op == TBC_OP_SET_PROP || op == TBC_OP_SROA_STORE || op == TBC_OP_CALL_JS ||
                     (op == TBC_OP_DYN_PROP && sub == 0u) ||
                     (op == TBC_OP_COLLECTION_OP && sub >= 3u && sub <= 6u))
                w->has_set_prop = 1u;
            else if (op == TBC_OP_CALL_CMP)
                w->has_call_cmp = 1u;
            else if (op == TBC_OP_OBJ_ALLOC &&
                     (TBC_INST_SUB(inst) == 0u || TBC_INST_SUB(inst) == 2u)) {
                uint16_t sic = TBC_INST_A(inst);
                if (TLR_UNLIKELY(sic >= 4096u))
                    goto fail;
                if ((int32_t)sic > max_shape_ic)
                    max_shape_ic = (int32_t)sic;
            } else if (op == TBC_OP_ARR_ALLOC && TBC_INST_SUB(inst) == 2u) {
                w->has_sub_arr = 1u;
                uint16_t sic = TBC_INST_B(inst);
                if (TLR_UNLIKELY(sic >= 4096u))
                    goto fail;
                if ((int32_t)sic > max_shape_ic)
                    max_shape_ic = (int32_t)sic;
            }
            pc += 1u + ext;
        }
        if (sroa_leaf_cand && !w->has_call_cmp) {
            uint64_t pure_glob = global_val_defs & ~other_val_defs;
            bool leaf_ok = true;
            for (uint32_t pc = 0; pc < w->code_len;) {
                uint64_t inst = w->code[pc];
                uint8_t op = TBC_INST_OP(inst);
                if (op == TBC_OP_CALL_WORKER || op == TBC_OP_CALL_METHOD_KERNEL ||
                    op == TBC_OP_CALL_JS || op == TBC_OP_COLLECTION_OP || op == TBC_OP_DYN_PROP ||
                    op == TBC_OP_GUARD_PROTO || op == TBC_OP_SROA_LOAD || op == TBC_OP_SROA_STORE) {
                    leaf_ok = false;
                    break;
                }
                if (op == TBC_OP_GET_PROP) {
                    uint16_t oreg = TBC_INST_A(inst);
                    if (oreg >= 64u || !(pure_glob & (1ULL << oreg))) {
                        leaf_ok = false;
                        break;
                    }
                } else if (op == TBC_OP_SET_PROP) {
                    uint16_t oreg = TBC_INST_DST(inst);
                    if (oreg >= 64u || !(pure_glob & (1ULL << oreg))) {
                        leaf_ok = false;
                        break;
                    }
                }
                pc += 1u + tbc_inst_ext_words(inst);
            }
            if (leaf_ok)
                w->sroa_safe_leaf = 1u;
        }
        if (max_shape_ic >= 0) {
            w->n_shape_ic = (uint16_t)(max_shape_ic + 1);
            w->shape_tmpls =
                (JSValue *)tbc_arena_alloc(img, (size_t)w->n_shape_ic * sizeof(JSValue));
            if (!w->shape_tmpls)
                goto fail;
            for (uint16_t si = 0; si < w->n_shape_ic; si++)
                w->shape_tmpls[si] = JS_UNDEFINED;
        }
    }

    /* Propagate has_set_prop across TBC_OP_CALL_WORKER call edges */
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t wi = 0; wi < n_workers; wi++) {
            TbcWorker *w = &img->workers[wi];
            if (w->has_set_prop)
                continue;
            for (uint32_t pc = 0; pc < w->code_len;) {
                uint64_t inst = w->code[pc];
                if (TBC_INST_OP(inst) == TBC_OP_CALL_WORKER) {
                    uint16_t cw = TBC_INST_A(inst);
                    if (cw < n_workers && img->workers[cw].has_set_prop) {
                        w->has_set_prop = 1u;
                        break;
                    }
                }
                pc += 1u + tbc_inst_ext_words(inst);
            }
        }
    }

    /* 6. Zero-Frame Kernels */
    img->kernels = (TbcKernel *)tbc_arena_alloc(img, (size_t)n_kernels * sizeof(TbcKernel));
    if (!img->kernels)
        goto fail;
    for (uint32_t ki = 0; ki < n_kernels; ki++) {
        TbcKernel *k = &img->kernels[ki];
        if (!tbc_rd_u32(&r, &k->worker_idx) || k->worker_idx >= n_workers ||
            !tbc_rd_u16(&r, &k->body_weight) || !tbc_rd_u16(&r, &k->entry_weight) ||
            !tbc_rd_u8(&r, &k->flags) || !tbc_rd_u8(&r, &k->n_shell_params) ||
            !tbc_rd_u8(&r, &k->n_captures) || !tbc_rd_u8(&r, &k->n_mut_caps))
            goto fail;
        if (k->n_captures > 0u) {
            k->cap_names = (char **)tbc_arena_alloc(img, (size_t)k->n_captures * sizeof(char *));
            k->cap_map = (uint16_t *)tbc_arena_alloc(img, (size_t)k->n_captures * sizeof(uint16_t));
            if (!k->cap_names || !k->cap_map)
                goto fail;
            for (uint8_t ci = 0; ci < k->n_captures; ci++) {
                uint16_t clen = 0;
                if (!tbc_rd_u16(&r, &clen) || (size_t)(r.end - r.p) < clen)
                    goto fail;
                k->cap_names[ci] = (char *)tbc_arena_alloc(img, (size_t)clen + 1u);
                if (!k->cap_names[ci])
                    goto fail;
                if (clen > 0u)
                    memcpy(k->cap_names[ci], r.p, clen);
                k->cap_map[ci] = 65535u;
                r.p += clen;
            }
        }
        if (k->n_mut_caps > 0u) {
            k->mut_cap_slots =
                (uint16_t *)tbc_arena_alloc(img, (size_t)k->n_mut_caps * sizeof(uint16_t));
            if (!k->mut_cap_slots)
                goto fail;
            for (uint8_t mi = 0; mi < k->n_mut_caps; mi++) {
                if (!tbc_rd_u16(&r, &k->mut_cap_slots[mi]))
                    goto fail;
            }
        }
        if (k->n_shell_params > 0u) {
            k->shell_params = (TbcShellParam *)tbc_arena_alloc(img, (size_t)k->n_shell_params *
                                                                        sizeof(TbcShellParam));
            if (!k->shell_params)
                goto fail;
            for (uint8_t pi = 0; pi < k->n_shell_params; pi++) {
                uint32_t pad32 = 0;
                if (!tbc_rd_u8(&r, &k->shell_params[pi].src_kind) ||
                    !tbc_rd_u8(&r, &k->shell_params[pi].unbox_ty) ||
                    !tbc_rd_u8(&r, &k->shell_params[pi].p_flags) ||
                    !tbc_rd_u8(&r, &k->shell_params[pi].def_kind) ||
                    !tbc_rd_u16(&r, &k->shell_params[pi].src_idx) ||
                    !tbc_rd_u16(&r, &k->shell_params[pi].ext_flags) ||
                    !tbc_rd_i32(&r, &k->shell_params[pi].def_val) || !tbc_rd_u32(&r, &pad32))
                    goto fail;
                if (k->shell_params[pi].src_kind <= 1u &&
                    k->shell_params[pi].unbox_ty == TBC_TY_PLAIN_OBJ)
                    k->flags |= 4u;
            }
        }
    }

    /* Attach image to per-JSRuntime registry */
    TbcRtRegistry *reg = tbc_find_reg(rt);
    if (!reg) {
        reg = (TbcRtRegistry *)calloc(1, sizeof(TbcRtRegistry));
        if (!reg)
            goto fail;
        reg->rt = rt;
        reg->zf_table.ensure_ctx = tbc_ensure_ctx_cb;
        reg->zf_table.free_rt = tbc_on_rt_free;
        tbc_lock();
        int free_ix = -1;
        for (uint32_t i = 0; i < g_tbc_reg_cap; i++) {
            if (!g_tbc_regs[i]) {
                free_ix = (int)i;
                break;
            }
        }
        if (free_ix < 0) {
            uint32_t ncap = g_tbc_reg_cap ? g_tbc_reg_cap * 2u : 16u;
            TbcRtRegistry **nr = (TbcRtRegistry **)realloc(g_tbc_regs, (size_t)ncap * sizeof(*nr));
            if (!nr) {
                tbc_unlock();
                free(reg);
                goto fail;
            }
            memset(nr + g_tbc_reg_cap, 0, (size_t)(ncap - g_tbc_reg_cap) * sizeof(*nr));
            free_ix = (int)g_tbc_reg_cap;
            g_tbc_regs = nr;
            g_tbc_reg_cap = ncap;
        }
        g_tbc_regs[free_ix] = reg;
        g_tbc_reg_live++;
        tbc_unlock();
    }

    if (reg->kern_count + n_kernels > 32767u || (uint32_t)reg->next_cid_base + n_cmps > 32767u)
        goto fail;

    if (reg->img_count >= reg->img_cap) {
        uint32_t ncap = reg->img_cap ? reg->img_cap * 2u : 4u;
        TbcImage **ni = (TbcImage **)realloc(reg->images, (size_t)ncap * sizeof(*ni));
        if (!ni)
            goto fail;
        reg->images = ni;
        reg->img_cap = ncap;
    }
    if (reg->kern_count + n_kernels > reg->kern_cap) {
        uint32_t ncap = reg->kern_cap ? reg->kern_cap * 2u : 32u;
        while (ncap < reg->kern_count + n_kernels)
            ncap *= 2u;
        TlrZeroFrameDesc *nd = (TlrZeroFrameDesc *)realloc(reg->descs, (size_t)ncap * sizeof(*nd));
        if (!nd)
            goto fail;
        reg->descs = nd;
        TbcKernelRef *nk = (TbcKernelRef *)realloc(reg->krefs, (size_t)ncap * sizeof(*nk));
        if (!nk)
            goto fail;
        reg->krefs = nk;
        reg->kern_cap = ncap;
    }

    uint16_t kid_base = (uint16_t)reg->kern_count;
    uint16_t cid_base = reg->next_cid_base;
    img->kid_base = kid_base;
    img->cid_base = cid_base;

    for (uint32_t ki = 0; ki < n_kernels; ki++) {
        TbcKernel *k = &img->kernels[ki];
        uint32_t gidx = reg->kern_count + ki;
        reg->descs[gidx].fn = tbc_zf_kernel_entry;
        TbcWorker *kw = &img->workers[k->worker_idx];
        uint16_t tvm_only_fl =
            (!kw->has_loop && !(kw->flags & 1u) && k->entry_weight < 96u) ? 0x4000u : 0u;
        reg->descs[gidx].num_captures = (uint16_t)k->n_captures |
                                        ((k->flags & TBC_KFLAG_PASSIVE_C2C) ? 0x8000u : 0u) |
                                        tvm_only_fl;
        reg->descs[gidx].capture_names = (const char *const *)k->cap_names;
        reg->descs[gidx].cap_map = k->cap_map;
        reg->krefs[gidx].img = img;
        reg->krefs[gidx].local_kidx = ki;
    }

    reg->images[reg->img_count++] = img;
    reg->kern_count += n_kernels;
    reg->next_cid_base = (uint16_t)(cid_base + n_cmps);
    reg->zf_table.descs = reg->descs;
    reg->zf_table.count = reg->kern_count;

    if (!getenv("TALARIA_DISABLE_AOT"))
        JS_TalariaRegisterTableRT(rt, &reg->zf_table);

    if (out_kid_base)
        *out_kid_base = kid_base;
    if (out_cid_base)
        *out_cid_base = cid_base;
    return 0;

fail:
    tbc_free_image(rt, img);
    return -1;
}

/* ---------- Process Exit Stats Hook ---------- */

static void __tbc_atexit_stats(void)
{
    if (!TLR_LOAD32(&__tbc_any_registered))
        return;
    uint64_t hits = TLR_LOAD64(&__tbc_aot_hits);
    uint64_t deopts = TLR_LOAD64(&__tbc_deopt_hits);
    const char *sp = getenv("TALARIA_PRINT_STATS");
    if (sp && (sp[0] == '1' || sp[0] == '2')) {
        fprintf(stderr, "[Talaria v7 Stats (qbc_tbc)] aot_hits=%llu deopt_hits=%llu\n",
                (unsigned long long)hits, (unsigned long long)deopts);
        if (sp[0] == '2') {
            uint64_t body_d = TLR_LOAD64(&__tbc_body_deopts);
            uint64_t shell_d = (deopts >= body_d) ? (deopts - body_d) : 0ULL;
            uint64_t unbinds = TLR_LOAD64(&__tbc_prof_unbinds);
            fprintf(
                stderr,
                "[Talaria v7 Deopt Breakdown] shell_deopts=%llu body_deopts=%llu prof_unbinds=%llu\n",
                (unsigned long long)shell_d, (unsigned long long)body_d,
                (unsigned long long)unbinds);
        }
    }
    const char *rq = getenv("TALARIA_REQUIRE_HITS");
    if (rq && rq[0] == '1' && hits == 0 && !getenv("TALARIA_DISABLE_AOT")) {
        fprintf(stderr, "TALARIA_REQUIRE_HITS_FAILED (qbc_tbc): aot_hits=0\n");
        abort();
    }
}

#if defined(_MSC_VER)
static int __cdecl __tbc_msvc_init(void)
{
    atexit(__tbc_atexit_stats);
    return 0;
}
#pragma section(".CRT$XCU", read)
__declspec(allocate(".CRT$XCU")) static int(__cdecl *__tbc_msvc_init_p)(void) = __tbc_msvc_init;
#elif defined(__GNUC__) || defined(__clang__)
        __attribute__((destructor)) static void __tbc_dtor_wrap(void)
        {
            __tbc_atexit_stats();
        }
#endif
