/* Public runtime configuration and diagnostics API for QuickJS-Turbo.
 * Safe to include from both C11 and C++11 consumers; upstream quickjs.h
 * remains unmodified and ABI-compatible. */
#ifndef QUICKJS_TURBO_H
#define QUICKJS_TURBO_H

#include <stddef.h>
#include <stdint.h>
#include "quickjs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QJS_TURBO_API_VERSION 1u
#define QJS_TURBO_PROPERTY_IC_WARMUP_MAX 2047u

typedef enum QJSTurboTriState {
    QJS_TURBO_DEFAULT = -1,
    QJS_TURBO_OFF = 0,
    QJS_TURBO_ON = 1,
} QJSTurboTriState;

typedef enum QJSTurboBackend {
    QJS_TURBO_BACKEND_C_FALLBACK = 0,
    QJS_TURBO_BACKEND_LINUX_X86_64 = 1,
    QJS_TURBO_BACKEND_LINUX_AARCH64 = 2,
    QJS_TURBO_BACKEND_MACOS_X86_64 = 3,
    QJS_TURBO_BACKEND_WIN_X86_64 = 4,
    QJS_TURBO_BACKEND_MACOS_ARM64 = 5,
    QJS_TURBO_BACKEND_ANDROID_ARM64 = 6,
    QJS_TURBO_BACKEND_WASM32_TURBO = 7,
    QJS_TURBO_BACKEND_ANDROID_X86_64 = 8,
} QJSTurboBackend;

/* Optional bitmask flags for QJSTurboOptions.flags (0 = leave setting unchanged).
 * Fast value pools (QJSFastValuePools, warm empty-arena retention, and pre-sized
 * string/array/JSON buffers) default to ON for JS_NewRuntime() and OFF for
 * JS_NewRuntime2() custom allocators (preserving strict OOM/accounting harnesses).
 * A nonzero JS_SetMemoryLimit suspends new pool entries, buffer preallocation
 * and retention of newly emptied arenas. Setting the limit on an idle runtime
 * also drains cached values. Removing the limit restores the configured policy.
 * Builds without the core overlay reject FAST_POOLS_ON in both setters and
 * leave all settings unchanged. Query QJS_GetTurboInfo for the effective state.
 * At most one QJS_TURBO_OPT_FAST_POOLS_* bit and at most one QJS_TURBO_OPT_JIT_*
 * bit may be set in a single call:
 *   - QJS_TURBO_OPT_FAST_POOLS_ON:      enable fast pools even on JS_NewRuntime2()
 *                                       custom allocators (e.g. snmalloc, mimalloc,
 *                                       jemalloc). Never invokes glibc malloc_trim(0)
 *                                       on custom allocators.
 *   - QJS_TURBO_OPT_FAST_POOLS_OFF:     disable fast pools (drains cached pool
 *                                       entries when toggled on a live runtime).
 *   - QJS_TURBO_OPT_FAST_POOLS_DEFAULT: reset process default policy (in
 *                                       QJS_SetTurboDefaults) or restore the
 *                                       effective default policy for rt (in
 *                                       JS_SetRuntimeTurboOptions, honoring process
 *                                       defaults, env overrides, and allocator type).
 *   - QJS_TURBO_OPT_JIT_ON:             enable JIT (TJIT+RJIT or WJIT) when compiled
 *                                       in (follows active TVM on native backends, or
 *                                       WASM32_TURBO / PORTABLE Wasm32 builds).
 *   - QJS_TURBO_OPT_JIT_OFF:            disable JIT compilation (downgrade to the
 *                                       active TVM / WASM32_TURBO / PORTABLE interpreter
 *                                       without allocating executable JIT pages).
 *   - QJS_TURBO_OPT_JIT_DEFAULT:        reset process default JIT policy or restore
 *                                       the effective default policy for rt. */
#define QJS_TURBO_OPT_FAST_POOLS_ON (1u << 0)
#define QJS_TURBO_OPT_FAST_POOLS_OFF (1u << 1)
#define QJS_TURBO_OPT_FAST_POOLS_DEFAULT (1u << 2)
#define QJS_TURBO_OPT_FAST_POOLS_MASK                                                              \
    (QJS_TURBO_OPT_FAST_POOLS_ON | QJS_TURBO_OPT_FAST_POOLS_OFF | QJS_TURBO_OPT_FAST_POOLS_DEFAULT)
#define QJS_TURBO_OPT_JIT_ON (1u << 3)
#define QJS_TURBO_OPT_JIT_OFF (1u << 4)
#define QJS_TURBO_OPT_JIT_DEFAULT (1u << 5)
#define QJS_TURBO_OPT_JIT_MASK                                                                     \
    (QJS_TURBO_OPT_JIT_ON | QJS_TURBO_OPT_JIT_OFF | QJS_TURBO_OPT_JIT_DEFAULT)
#define QJS_TURBO_OPT_VALID_MASK (QJS_TURBO_OPT_FAST_POOLS_MASK | QJS_TURBO_OPT_JIT_MASK)

typedef struct QJSTurboOptions {
    uint32_t struct_size;       /* sizeof(QJSTurboOptions) or 0 */
    int32_t own_bytecode_tail;  /* QJS_TURBO_DEFAULT(-1), OFF(0 = PIC-only), ON(1) */
    int32_t property_ic;        /* QJS_TURBO_DEFAULT(-1), OFF(0), ON(1) */
    int32_t property_ic_warmup; /* <0: default; 0: eager; 1..2047: warmup threshold */
    int32_t frame_backend;      /* QJS_TURBO_DEFAULT(-1), OFF(0 = C VM), ON(1 = native if built) */
    int32_t hybrid_gc;          /* QJS_TURBO_DEFAULT(-1), OFF(0), ON(1) */
    int32_t binding_cell;       /* QJS_TURBO_DEFAULT(-1), OFF(0), ON(1) */
    uint32_t flags;             /* bitmask of QJS_TURBO_OPT_* (0 = leave unchanged) */
    uint32_t reserved[3];
} QJSTurboOptions;

typedef struct QJSTurboInfo {
    uint32_t struct_size;    /* caller sets sizeof(QJSTurboInfo) or 0 */
    uint32_t api_version;    /* QJS_TURBO_API_VERSION */
    QJSTurboBackend backend; /* effective compiled backend */
    /* "LINUX_X86_64", "LINUX_AARCH64", "MACOS_X86_64", "WIN_X86_64",
     * "MACOS_ARM64", "ANDROID_ARM64", "WASM32_TURBO", "ANDROID_X86_64", "C_FALLBACK" */
    const char *backend_name;
    uint8_t native_vm_compiled; /* 1 if native ASM VM compiled in, 0 if C_FALLBACK */
    uint8_t
        native_vm_active; /* 1 if native ASM VM enabled for rt (or process default if rt==NULL) */
    uint8_t
        own_bytecode_tail_on; /* 1 if own_bytecode tail allocation is active, 0 if off/PIC-only */
    uint8_t property_ic_compiled; /* 1 if QJS_PROPERTY_IC compiled in */
    uint8_t
        property_ic_enabled; /* 1 if property_ic active for rt (or process default if rt==NULL) */
    uint8_t hybrid_gc_compiled; /* 1 if QJS_HYBRID_GC compiled in */
    uint8_t pregenerated_asm;   /* 1 if built from pre-generated assembly */
    /* 1 if rt may populate fast pools (0 under a nonzero memory limit).
     * For rt == NULL this reports the JS_NewRuntime() process default. */
    uint8_t fast_value_pools_enabled;
    uint32_t property_ic_warmup;     /* effective warmup threshold (0 = eager) */
    uint32_t property_ic_slab_count; /* live IC slabs in rt (0 if rt==NULL) */
    uint8_t jit_compiled; /* 1 if Baseline JIT (TJIT+RJIT) or WASM-JIT (WJIT) compiled in */
    uint8_t jit_enabled;  /* 1 if JIT active for rt (or process default if rt==NULL) */
    uint8_t reserved_u8[2];
    size_t property_ic_bytes; /* live bytes in IC slabs + secondary arrays in rt */
} QJSTurboInfo;

static inline void QJS_TurboOptionsInit(QJSTurboOptions *opts)
{
    if (!opts)
        return;
    opts->struct_size = (uint32_t)sizeof(*opts);
    opts->own_bytecode_tail = QJS_TURBO_DEFAULT;
    opts->property_ic = QJS_TURBO_DEFAULT;
    opts->property_ic_warmup = -1;
    opts->frame_backend = QJS_TURBO_DEFAULT;
    opts->hybrid_gc = QJS_TURBO_DEFAULT;
    opts->binding_cell = QJS_TURBO_DEFAULT;
    opts->flags = 0;
    opts->reserved[0] = 0;
    opts->reserved[1] = 0;
    opts->reserved[2] = 0;
}

/* Write (source_len, source_offset) relative to the runtime's immutable source
 * buffer (registered via QJS_SetImmutableSource) instead of duplicating function
 * source strings into serialized bytecode (both standard wire and QBC v2).
 * In standard wire format, also enables 4-byte-aligned inline pc2line headers. */
#ifndef JS_WRITE_OBJ_SOURCE_OFFSETS
#define JS_WRITE_OBJ_SOURCE_OFFSETS (1 << 6)
#endif

/* Opt-in standard wire format flag to emit pc2line_len in the function header
 * so JS_ReadObject allocates pc2line_buf inline with JSFunctionBytecode.
 * Kept opt-in so default JS_WriteObject stays 100% QuickJS-NG 0.18.0 wire-compatible. */
#ifndef JS_WRITE_OBJ_INLINE_PC2LINE
#define JS_WRITE_OBJ_INLINE_PC2LINE (1 << 7)
#endif

/* Register a process-owned read-only source mapping whose lifetime outlives
 * JS_FreeRuntime(rt). Functions whose source lies in [base, base + len] skip
 * heap duplication at compile/load time and never free the borrowed pointer.
 * Bytecode deserialization (JS_ReadObject / QJS_ReadLazyBytecode) safely accepts
 * exact-length non-NUL-terminated mmap mappings; buffers passed directly to
 * JS_Eval() must still satisfy quickjs.h's base[len] == '\0' sentinel contract.
 * Pass (NULL, 0) to clear the active offset-resolution mapping (previously
 * registered spans remain tracked for safe function teardown until JS_FreeRuntime). */
JS_EXTERN void QJS_SetImmutableSource(JSRuntime *rt, const char *base, size_t len);

/* Enable or disable dynamic code generation (eval / Function / AsyncFunction /
 * GeneratorFunction / AsyncGeneratorFunction constructors) for ctx.
 * Default is allowed (true). When disallowed, dynamic code throws EvalError.
 * Requires the Turbo core overlay (QJS_ENABLE_TURBO_CORE_OVERLAY=ON, the default).
 * When built with QJS_TURBO_NO_CORE_OVERLAY, QJS_SetAllowDynamicCode(ctx, false)
 * raises an InternalError on ctx and leaves QJS_GetAllowDynamicCode(ctx) == true.
 * Because JS_Eval() does not halt on a pre-existing pending exception, security-critical
 * sandboxes MUST check !QJS_GetAllowDynamicCode(ctx) (and clear/abort on failure)
 * immediately after calling QJS_SetAllowDynamicCode(ctx, false). */
JS_EXTERN void QJS_SetAllowDynamicCode(JSContext *ctx, bool allow);
JS_EXTERN bool QJS_GetAllowDynamicCode(JSContext *ctx);

/* Query the original native Error creation location captured at backtrace time,
 * independent of user mutations to Error.prototype.stack or err.stack.
 * Skips frames without debug line info (e.g. stripped bootstrap bytecode).
 * *filename receives a caller-owned JSValue string (or JS_UNDEFINED if absent),
 * *line is 1-based (0 if absent), *column is 0-based (-1 if absent). */
JS_EXTERN void QJS_GetErrorSourceLocation(JSContext *ctx, JSValueConst error, JSValue *filename,
                                          int *line, int *column);

/* Set/query process-wide defaults without getenv() or constructor priority races.
 * Returns 0 on success, < 0 on invalid arguments. */
JS_EXTERN int QJS_SetTurboDefaults(const QJSTurboOptions *opts);
JS_EXTERN void QJS_GetTurboDefaults(QJSTurboOptions *opts);

/* Configure per-runtime turbo options (property_ic, property_ic_warmup, frame_backend,
 * hybrid_gc, binding_cell, flags). Process-wide own_bytecode_tail must be left as
 * QJS_TURBO_DEFAULT here and configured via QJS_SetTurboDefaults().
 * Note on hot-toggling binding_cell: ON->OFF invalidates cached cells immediately and
 * OFF->ON re-learns global read sites on subsequent calls; however, already-warmed global
 * write sites (OP_put_var) on an existing IC slab remain on hash fallback after an
 * ON->OFF->ON cycle until idle slabs are rebuilt (e.g. via JS_PurgePropertyIC(rt)).
 * Returns 0 on success, < 0 on invalid arguments. */
JS_EXTERN int JS_SetRuntimeTurboOptions(JSRuntime *rt, const QJSTurboOptions *opts);

/* Reclaim Property IC slabs, skipping active frames. An idle runtime also
 * drops cached fast values and shapes without changing its pool policy.
 * The return value counts only reclaimed Property IC bytes. */
JS_EXTERN size_t JS_PurgePropertyIC(JSRuntime *rt);

/* Structured read-only diagnostics. rt may be NULL for process-level info.
 * Callers should initialize info->struct_size = sizeof(*info) (or 0 for exact
 * header-matched builds); the implementation never writes past info->struct_size.
 * Returns 0 on success, < 0 on invalid arguments. */
JS_EXTERN int QJS_GetTurboInfo(JSRuntime *rt, QJSTurboInfo *info);

/* Safely read the [[DateValue]] internal slot without invoking user-overridable
 * Date.prototype methods. Returns 0 on success (writing *epoch_ms, which may be
 * NaN for an invalid Date), or -1 with a TypeError thrown if v is not a Date. */
JS_EXTERN int QJS_GetDateValue(JSContext *ctx, JSValueConst v, double *epoch_ms);

/* Create an ordinary fixed-length ArrayBuffer sharing the backing store of obj.
 * Both wrappers keep the backing allocation alive via reference counting; detaching
 * either wrapper is independent. Rejects detached, immutable, shared, and resizable
 * source buffers with a TypeError.
 *
 * Host-borrowed storage: if the source buffer was created with a NULL realloc/free
 * callback, reference counting tracks wrapper lifetime only and cannot extend the
 * host memory's lifetime; the host must keep the borrowed storage alive until every
 * wrapper sharing it is detached or finalized.
 *
 * Transfer semantics: non-zero same-length mutable transfer()/transferToFixedLength()
 * hands off the shared wrapper reference without copying (so the underlying free
 * callback fires only when the last surviving wrapper, including the transferred
 * result, is detached or finalized); resizing transfers, zero-length transfers
 * (including 0 -> 0, which detaches the receiver before returning), and
 * transferToImmutable() allocate a fresh engine-owned buffer and detach only the
 * receiver, leaving surviving sibling aliases intact. */
JS_EXTERN JSValue QJS_NewArrayBufferAlias(JSContext *ctx, JSValueConst obj);

/* Zero-heap-allocation diagnostics captured on an engine hard unwind
 * (interrupt handler timeout or debugger terminate-from-pause). */
typedef struct JSHardUnwindDiag {
    int has_frame;      /* 1 = valid bytecode frame & PC found; 0 = no bytecode frame */
    int has_line_info;  /* 1 = non-empty pc2line_buf decoded; 0 = no line table (line=-1, col=-1) */
    uint32_t script_id; /* unique non-zero debugger scriptId if registered, else 0 */
    int line_num;       /* 1-based line when has_line_info == 1; strictly -1 otherwise */
    int col_num;        /* 1-based col when has_line_info == 1; strictly -1 otherwise */
    uint32_t filename_utf8_len; /* full untruncated UTF-8 byte length (incl. int atom text) */
    uint64_t filename_fnv1a64;  /* streaming FNV-1a 64-bit digest of full untruncated filename */
    uint8_t filename_truncated; /* 1 = full UTF-8 len > 255; prefix stops before overflowing cp */
    char filename[256];         /* NUL-terminated valid UTF-8 prefix */
} JSHardUnwindDiag;

/* Returns 1 if rt->hard_unwind_active is currently set, 0 otherwise. */
JS_EXTERN int JS_IsHardUnwindActive(JSRuntime *rt);

/* Consume an active hard-unwind exception without allocating JS heap memory or
 * invoking JS callbacks.
 * Returns 1 if a hard unwind was active and consumed (populating *out_diag when non-NULL
 * and draining rt->current_exception), 0 if no hard unwind is active (leaving ordinary
 * exceptions untouched), or -1 on invalid arguments. */
JS_EXTERN int JS_ConsumeHardUnwindException(JSContext *ctx, JSHardUnwindDiag *out_diag);

/* Opt-in GUI frame-budget GC scheduling layer (default disabled: sync_free_budget == 0). */
typedef enum QJSGCIdleStatus {
    QJS_GC_IDLE_DONE = 0,         /* Deferred queue empty & no pending Full GC */
    QJS_GC_IDLE_MORE_WORK = 1,    /* Budget hit while draining deferred_free_stack */
    QJS_GC_IDLE_FULL_PENDING = 2, /* Deferred queue drained, but Full GC estimate > budget_us */
} QJSGCIdleStatus;

typedef struct QJSGCSchedulerConfig {
    uint32_t struct_size;       /* sizeof(QJSGCSchedulerConfig) or 0 */
    uint32_t sync_free_budget;  /* Max objects freed synchronously per root (0 = unlimited/OFF) */
    uint32_t max_deferred_objs; /* Backlog cap before synchronous progress (0 = default 65536) */
    uint32_t reserved[2];       /* Must be 0 */
} QJSGCSchedulerConfig;

static inline void QJS_GCSchedulerConfigInit(QJSGCSchedulerConfig *cfg)
{
    if (!cfg)
        return;
    cfg->struct_size = (uint32_t)sizeof(*cfg);
    cfg->sync_free_budget = 0;
    cfg->max_deferred_objs = 0;
    cfg->reserved[0] = 0;
    cfg->reserved[1] = 0;
}

/* Configure per-runtime GUI frame-budget GC scheduler.
 * Requires QJS_HYBRID_GC=ON with Hybrid GC / Fast RC active on the runtime.
 * Setting sync_free_budget == 0 immediately drains any pending deferred_free_stack.
 * Lowering max_deferred_objs drains excess queued nodes down to the new cap.
 * Disabling hybrid_gc via JS_SetRuntimeTurboOptions(..., QJS_TURBO_OFF) drains pending
 * deferred nodes and symmetrically resets sync_free_budget, max_deferred_objs, and in_frame.
 * Returns 0 on success, < 0 on invalid arguments, re-entrant GC/finalizer call, or if
 * sync_free_budget > 0 while Hybrid GC / Fast RC is disabled. */
JS_EXTERN int QJS_SetGCScheduler(JSRuntime *rt, const QJSGCSchedulerConfig *cfg);

/* Mark start (in_frame != 0) or end (in_frame == 0) of a latency-critical render frame.
 * Requires QJS_HYBRID_GC=ON with Hybrid GC active (no-op when disabled).
 * While in_frame != 0, automatic GC stays on Minor GC and defers Full GC escalation
 * (unless near malloc_limit or hitting the emergency heap safety ceiling). */
JS_EXTERN void QJS_SetGCFrameMode(JSRuntime *rt, int in_frame);

/* Drive deferred subtree teardown + Minor/Full GC within a monotonic microsecond budget.
 * Requires QJS_HYBRID_GC=ON with Hybrid GC active (returns QJS_GC_IDLE_DONE when disabled).
 * budget_us > 0: VSync idle slice (e.g., 1500 us); skips Full GC when estimate > remaining budget.
 * budget_us == 0: Unbounded quiescent idle sweep (drains all deferred frees + runs pending Full GC). */
JS_EXTERN QJSGCIdleStatus QJS_RunGCIdle(JSRuntime *rt, uint64_t budget_us);

/* Define an absent global as a deferred data property. The runtime retains the
 * loader and calls it with the property name on first value/descriptor access.
 * A thrown exception allows a retry. Deletion, assignment or redefinition by
 * the loader takes precedence over its result, subject to property attributes.
 * Pass only JS_PROP_C_W_E bits. Returns 1 on success, -1 on exception or NULL ctx.
 * Requires the Turbo core overlay. */
JS_EXTERN int QJS_DefineLazyGlobal(JSContext *ctx, JSAtom atom, JSValueConst loader, int flags);

/* QBC v2 lazy bytecode container:
 * - Header magic 'Q','B','C','\0' + version 2 (supports compiled classic scripts,
 *   non-capturing bytecode closures, multi-entry bundles, and unevaluated ES modules).
 * - Functions and atoms stay in the mapped/static image until actually called/referenced.
 * - JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY) writes QBC v2 for compiled
 *   scripts, non-capturing functions, and eligible ES modules (falling back to standard .qbc
 *   for modules with import attributes or non-bytecode objects), while keeping default
 *   JS_WriteObject 100% QuickJS-NG wire-compatible.
 * - QJS_WriteLazyBytecode() auto-detects compiled functions/closures vs unevaluated JS_TAG_MODULE.
 *   Module dependencies are resolved by the reader's module loader (call JS_ResolveModule before
 *   JS_EvalFunction); import attributes are rejected with TypeError.
 * - JS_ReadObject(..., JS_READ_OBJ_BYTECODE) reads legacy .qbc and QBC v2 (including read-only
 *   compatibility with turbo.4 version-3 module blobs), making a runtime-owned copy unless
 *   QJS_READ_OBJ_STATIC_BUF is passed.
 * - QJS_ReadLazyBytecode() borrows a QBC buffer until release_fn runs and falls back to
 *   JS_ReadObject() for legacy .qbc (invoking release_fn once).
 * - Intended for trusted local compilation caches (same trust boundary as JS_ReadObject);
 *   Function.prototype.toString() source text is stripped unless written with
 *   JS_WRITE_OBJ_SOURCE_OFFSETS against a QJS_SetImmutableSource() mapping. */
#define QJS_WRITE_OBJ_LAZY (1 << 16)

/* Deprecated no-op kept for source compatibility: QJS_WriteLazyBytecode() and
 * JS_WriteObject(..., JS_WRITE_OBJ_BYTECODE | QJS_WRITE_OBJ_LAZY) now auto-detect JS_TAG_MODULE
 * and emit unified QBC v2 module images directly. */
#define QJS_WRITE_OBJ_LAZY_MODULE 0

/* Opt in at read time with QJS_ReadLazyBytecode or JS_ReadObject. Applies to
 * QBC v2 modules and scripts. Trade first access time for less retained memory
 * when many non-capturing class methods go unused. The image must stay alive until release. */
#define QJS_READ_OBJ_LAZY_METHODS (1 << 16)

/* Opt in with JS_ReadObject(..., JS_READ_OBJ_BYTECODE | QJS_READ_OBJ_STATIC_BUF) when buf points
 * to immutable static storage (e.g. qjsc-generated C .rodata arrays) that outlives the JSRuntime,
 * avoiding the internal heap copy and borrowing pc2line tables zero-copy. */
#define QJS_READ_OBJ_STATIC_BUF (1 << 17)

typedef void QJSBufferReleaseFunc(void *opaque, const uint8_t *buf, size_t len);

typedef struct QJSLazyBytecodeStats {
    uint32_t funcs_total;
    uint32_t funcs_materialized;
    uint32_t atoms_total;
    uint32_t atoms_interned;
} QJSLazyBytecodeStats;

typedef struct QJSLazyImage QJSLazyImage;

/* Write a compiled script, non-capturing closure, or unevaluated ES module as unified QBC v2.
 * The returned buffer is allocated via the runtime allocator (js_malloc); caller owns it
 * and MUST release it with js_free(ctx, buf) / js_free_rt(rt, buf) (never libc free()). */
JS_EXTERN uint8_t *QJS_WriteLazyBytecode(JSContext *ctx, size_t *psize, JSValueConst obj,
                                         int flags);
/* Serialize one or more compiled functions / non-capturing bytecode closures into a single shared
 * QBC v2 image (funcs[0] becomes the primary root returned by QJS_ReadLazyBytecode;
 * out_func_ids[0..count-1], if non-NULL, receives each entry's func_id for on-demand instantiation
 * via QJS_NewLazyClosure). Top-level entry functions must have closure_var_count == 0 (JS_TAG_MODULE
 * is rejected with TypeError). The returned buffer is allocated via the runtime allocator
 * (js_malloc); caller owns it and MUST release it with js_free(ctx, buf) / js_free_rt(rt, buf)
 * (never libc free()).
 * Call QJS_RetainLazyImage() on the unmaterialized root (or closure) returned by
 * QJS_ReadLazyBytecode() before JS_EvalFunction(), and release the retained handle via
 * QJS_ReleaseLazyImage() before JS_FreeRuntime(). Note: QJS_RetainLazyImage() returns NULL when
 * QJS_ReadLazyBytecode() transparently loaded a legacy .qbc blob, and QJS_NewLazyClosure()
 * allocates a fresh lazy closure per call (module loaders should invoke it once per func_id). */
JS_EXTERN uint8_t *QJS_WriteLazyBytecodeEntries(JSContext *ctx, size_t *psize, uint32_t count,
                                                const JSValueConst *funcs, uint32_t *out_func_ids,
                                                int flags);
JS_EXTERN JSValue QJS_ReadLazyBytecode(JSContext *ctx, const uint8_t *buf, size_t buf_len,
                                       QJSBufferReleaseFunc *release_fn, void *opaque, int flags);
JS_EXTERN QJSLazyImage *QJS_RetainLazyImage(JSContext *ctx, JSValueConst lazy_func);
JS_EXTERN void QJS_ReleaseLazyImage(JSRuntime *rt, QJSLazyImage *img);
JS_EXTERN JSValue QJS_NewLazyClosure(JSContext *ctx, QJSLazyImage *img, uint32_t func_id);
JS_EXTERN void QJS_GetLazyBytecodeStats(JSRuntime *rt, QJSLazyBytecodeStats *out);

/* Cold-start working-set window: suppresses redundant intermediate GC sweeps while monotonically
 * building the initial heap (up to budget_bytes, clamped safely below malloc_limit) and restores
 * normal dynamic 1.5x GC threshold in O(1) time upon completion.
 * Temporarily enables frame-mode Full-GC suppression (QJS_SetGCFrameMode(rt, 1)) while active;
 * nested calls are reference-counted and QJS_EndStartupGCWindow(rt) restores the prior in_frame
 * state captured by the outermost QJS_BeginStartupGCWindow(rt, ...) rather than forcing it to 0. */
JS_EXTERN void QJS_BeginStartupGCWindow(JSRuntime *rt, size_t budget_bytes);
JS_EXTERN void QJS_EndStartupGCWindow(JSRuntime *rt);

#ifdef __cplusplus
}
#endif

#endif /* QUICKJS_TURBO_H */
