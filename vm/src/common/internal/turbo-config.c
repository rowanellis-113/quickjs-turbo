/* Process-wide explicit configuration defaults and fallback diagnostics. */
#include "src/common/internal/turbo-config.h"
#include "src/common/internal/interpreter-env.h"
#include "quickjs-turbo-debug.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#if !defined(__STDC_NO_ATOMICS__)
#include <stdatomic.h>
#define QJS_TURBO_ATOMIC_I32 _Atomic(int32_t)
#define QJS_TURBO_ATOMIC_U32 _Atomic(uint32_t)
#define QJS_TURBO_ATOMIC_PTR(T) _Atomic(T)
#define QJS_TURBO_LOAD_I32(p) atomic_load_explicit((p), memory_order_acquire)
#define QJS_TURBO_STORE_I32(p, v) atomic_store_explicit((p), (v), memory_order_release)
#define QJS_TURBO_LOAD_PTR(p) atomic_load_explicit((p), memory_order_acquire)
#define QJS_TURBO_STORE_PTR(p, v) atomic_store_explicit((p), (v), memory_order_release)
#elif defined(_WIN32)
#include <windows.h>
#define QJS_TURBO_ATOMIC_I32 volatile LONG
#define QJS_TURBO_ATOMIC_U32 volatile LONG
#define QJS_TURBO_ATOMIC_PTR(T) T volatile
#define QJS_TURBO_LOAD_I32(p) ((int32_t)InterlockedCompareExchange((LONG *)(p), 0, 0))
#define QJS_TURBO_STORE_I32(p, v) ((void)InterlockedExchange((LONG *)(p), (LONG)(v)))
#define QJS_TURBO_LOAD_PTR(p) (InterlockedCompareExchangePointer((PVOID volatile *)(p), NULL, NULL))
#define QJS_TURBO_STORE_PTR(p, v)                                                                  \
    ((void)InterlockedExchangePointer((PVOID volatile *)(p), (PVOID)(v)))
#else
#if !defined(__GNUC__) && !defined(__clang__)
#include <pthread.h>
#endif
#define QJS_TURBO_ATOMIC_I32 volatile int32_t
#define QJS_TURBO_ATOMIC_U32 uint32_t
#define QJS_TURBO_ATOMIC_PTR(T) T volatile
#define QJS_TURBO_LOAD_I32(p) (*(p))
#define QJS_TURBO_STORE_I32(p, v) (*(p) = (v))
#define QJS_TURBO_LOAD_PTR(p) (*(p))
#define QJS_TURBO_STORE_PTR(p, v) (*(p) = (v))
#endif

static QJS_TURBO_ATOMIC_I32 g_own_bytecode_tail = QJS_TURBO_DEFAULT;
static QJS_TURBO_ATOMIC_I32 g_property_ic = QJS_TURBO_DEFAULT;
static QJS_TURBO_ATOMIC_I32 g_property_ic_warmup = -1;
static QJS_TURBO_ATOMIC_I32 g_frame_backend = QJS_TURBO_DEFAULT;
static QJS_TURBO_ATOMIC_I32 g_hybrid_gc = QJS_TURBO_DEFAULT;
static QJS_TURBO_ATOMIC_I32 g_binding_cell = QJS_TURBO_DEFAULT;
static QJS_TURBO_ATOMIC_I32 g_fast_value_pools = QJS_TURBO_DEFAULT;
static QJS_TURBO_ATOMIC_U32 g_runtime_mega_serial = 0;
#if defined(__STDC_NO_ATOMICS__) && !defined(_WIN32) && !defined(__GNUC__) && !defined(__clang__)
static pthread_mutex_t g_runtime_mega_serial_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

static QJS_TURBO_ATOMIC_PTR(qjs_turbo_tail_apply_fn) g_tail_apply_hook;
static QJS_TURBO_ATOMIC_PTR(qjs_turbo_tail_query_fn) g_tail_query_hook;

void qjs_turbo_register_own_bytecode_hooks(qjs_turbo_tail_apply_fn apply_fn,
                                           qjs_turbo_tail_query_fn query_fn)
{
    int32_t tail_pref;
    QJS_TURBO_STORE_PTR(&g_tail_apply_hook, apply_fn);
    QJS_TURBO_STORE_PTR(&g_tail_query_hook, query_fn);
    tail_pref = QJS_TURBO_LOAD_I32(&g_own_bytecode_tail);
    if (apply_fn && tail_pref != QJS_TURBO_DEFAULT)
        apply_fn(tail_pref != QJS_TURBO_OFF);
}

static int valid_tristate(int32_t v)
{
    return v == QJS_TURBO_DEFAULT || v == QJS_TURBO_OFF || v == QJS_TURBO_ON;
}

static int valid_options_flags(uint32_t flags)
{
    uint32_t fp_bits = flags & QJS_TURBO_OPT_VALID_MASK;
    if ((flags & ~QJS_TURBO_OPT_VALID_MASK) != 0u)
        return 0;
#ifdef QJS_TURBO_NO_CORE_OVERLAY
    if (fp_bits & QJS_TURBO_OPT_FAST_POOLS_ON)
        return 0;
#endif
    if ((fp_bits & (fp_bits - 1u)) != 0u)
        return 0;
    return 1;
}

int qjs_turbo_own_bytecode_tail_disabled(void)
{
    int32_t v = QJS_TURBO_LOAD_I32(&g_own_bytecode_tail);
    if (v == QJS_TURBO_OFF)
        return 1;
    if (v == QJS_TURBO_ON)
        return 0;
    return getenv("QJS_DISABLE_OWN_BYTECODE_TAIL") != NULL;
}

int qjs_turbo_own_bytecode_tail_active(void)
{
    qjs_turbo_tail_query_fn fn = (qjs_turbo_tail_query_fn)QJS_TURBO_LOAD_PTR(&g_tail_query_hook);
    if (fn)
        return fn() != 0;
    return 0;
}

int qjs_turbo_default_property_ic_mode(void)
{
    int32_t v = QJS_TURBO_LOAD_I32(&g_property_ic);
    if (v == QJS_TURBO_OFF)
        return 2;
    if (v == QJS_TURBO_ON)
        return 1;
    return getenv("QJS_DISABLE_PROPERTY_IC") != NULL ? 2 : 1;
}

uint32_t qjs_turbo_default_property_ic_warmup(void)
{
    int32_t v = QJS_TURBO_LOAD_I32(&g_property_ic_warmup);
    if (v >= 0) {
        uint32_t u = (uint32_t)v;
        return u > QJS_TURBO_PROPERTY_IC_WARMUP_MAX ? QJS_TURBO_PROPERTY_IC_WARMUP_MAX : u;
    }
    const char *env = getenv("QJS_PROPERTY_IC_WARMUP");
    if (env && env[0] >= '0' && env[0] <= '9') {
        char *end = NULL;
        errno = 0;
        unsigned long parsed = strtoul(env, &end, 10);
        if (end && end != env && *end == '\0') {
            if (errno == ERANGE || parsed > QJS_TURBO_PROPERTY_IC_WARMUP_MAX)
                parsed = QJS_TURBO_PROPERTY_IC_WARMUP_MAX;
            return (uint32_t)parsed;
        }
    }
    return 0u;
}

int qjs_turbo_default_frame_backend_disabled(void)
{
    int32_t v = QJS_TURBO_LOAD_I32(&g_frame_backend);
    if (v == QJS_TURBO_OFF)
        return 1;
    if (v == QJS_TURBO_ON)
        return 0;
    return -1; /* defer to environment variable check */
}

int qjs_turbo_default_hybrid_gc_disabled(void)
{
    int32_t v = QJS_TURBO_LOAD_I32(&g_hybrid_gc);
    if (v == QJS_TURBO_OFF)
        return 1;
    if (v == QJS_TURBO_ON)
        return 0;
    return getenv("QJS_DISABLE_HYBRID_GC") != NULL;
}

int qjs_turbo_default_binding_cell_disabled(void)
{
    int32_t v = QJS_TURBO_LOAD_I32(&g_binding_cell);
    if (v == QJS_TURBO_OFF)
        return 1;
    if (v == QJS_TURBO_ON)
        return 0;
    return getenv("QJS_DISABLE_FRAME_BINDING_CELL") != NULL;
}

int qjs_turbo_default_fast_value_pools(void)
{
    int32_t v = QJS_TURBO_LOAD_I32(&g_fast_value_pools);
    if (v == QJS_TURBO_OFF || v == QJS_TURBO_ON)
        return v;
    if (getenv("QJS_DISABLE_FAST_VALUE_POOLS") != NULL)
        return QJS_TURBO_OFF;
    if (getenv("QJS_ENABLE_CUSTOM_ALLOC_FAST_POOLS") != NULL)
        return QJS_TURBO_ON;
    return QJS_TURBO_DEFAULT;
}

JS_EXTERN int QJS_SetTurboDefaults(const QJSTurboOptions *opts)
{
    if (!opts)
        return -1;
    if (opts->struct_size != 0 && opts->struct_size != sizeof(*opts))
        return -1;
    if (!valid_tristate(opts->own_bytecode_tail) || !valid_tristate(opts->property_ic) ||
        !valid_tristate(opts->frame_backend) || !valid_tristate(opts->hybrid_gc) ||
        !valid_tristate(opts->binding_cell) || opts->property_ic_warmup < QJS_TURBO_DEFAULT ||
        !valid_options_flags(opts->flags))
        return -1;

    if (opts->own_bytecode_tail != QJS_TURBO_DEFAULT) {
        qjs_turbo_tail_apply_fn fn;
        QJS_TURBO_STORE_I32(&g_own_bytecode_tail, opts->own_bytecode_tail);
        fn = (qjs_turbo_tail_apply_fn)QJS_TURBO_LOAD_PTR(&g_tail_apply_hook);
        if (fn)
            fn(opts->own_bytecode_tail != QJS_TURBO_OFF);
    }
    if (opts->property_ic != QJS_TURBO_DEFAULT)
        QJS_TURBO_STORE_I32(&g_property_ic, opts->property_ic);
    if (opts->property_ic_warmup >= 0) {
        int32_t clamped = opts->property_ic_warmup;
        if ((uint32_t)clamped > QJS_TURBO_PROPERTY_IC_WARMUP_MAX)
            clamped = (int32_t)QJS_TURBO_PROPERTY_IC_WARMUP_MAX;
        QJS_TURBO_STORE_I32(&g_property_ic_warmup, clamped);
    }
    if (opts->frame_backend != QJS_TURBO_DEFAULT)
        QJS_TURBO_STORE_I32(&g_frame_backend, opts->frame_backend);
    if (opts->hybrid_gc != QJS_TURBO_DEFAULT)
        QJS_TURBO_STORE_I32(&g_hybrid_gc, opts->hybrid_gc);
    if (opts->binding_cell != QJS_TURBO_DEFAULT)
        QJS_TURBO_STORE_I32(&g_binding_cell, opts->binding_cell);
    if (opts->flags & QJS_TURBO_OPT_FAST_POOLS_ON)
        QJS_TURBO_STORE_I32(&g_fast_value_pools, QJS_TURBO_ON);
    else if (opts->flags & QJS_TURBO_OPT_FAST_POOLS_OFF)
        QJS_TURBO_STORE_I32(&g_fast_value_pools, QJS_TURBO_OFF);
    else if (opts->flags & QJS_TURBO_OPT_FAST_POOLS_DEFAULT)
        QJS_TURBO_STORE_I32(&g_fast_value_pools, QJS_TURBO_DEFAULT);
    return 0;
}

JS_EXTERN void QJS_GetTurboDefaults(QJSTurboOptions *opts)
{
    int32_t fp;
    if (!opts)
        return;
    QJS_TurboOptionsInit(opts);
    opts->own_bytecode_tail = QJS_TURBO_LOAD_I32(&g_own_bytecode_tail);
    opts->property_ic = QJS_TURBO_LOAD_I32(&g_property_ic);
    opts->property_ic_warmup = QJS_TURBO_LOAD_I32(&g_property_ic_warmup);
    opts->frame_backend = QJS_TURBO_LOAD_I32(&g_frame_backend);
    opts->hybrid_gc = QJS_TURBO_LOAD_I32(&g_hybrid_gc);
    opts->binding_cell = QJS_TURBO_LOAD_I32(&g_binding_cell);
    fp = QJS_TURBO_LOAD_I32(&g_fast_value_pools);
    if (fp == QJS_TURBO_ON)
        opts->flags |= QJS_TURBO_OPT_FAST_POOLS_ON;
    else if (fp == QJS_TURBO_OFF)
        opts->flags |= QJS_TURBO_OPT_FAST_POOLS_OFF;
}

JS_EXTERN int QJS_DebugIsSupported(void)
{
#ifdef QJS_DEBUGGER
    return 1;
#else
    return 0;
#endif
}

static uint32_t turbo_alloc_runtime_mega_serial(void)
{
#if !defined(__STDC_NO_ATOMICS__)
    uint32_t cur = atomic_load_explicit(&g_runtime_mega_serial, memory_order_relaxed);
    for (;;) {
        if (cur == UINT32_MAX)
            return 0u;
        if (atomic_compare_exchange_weak_explicit(&g_runtime_mega_serial, &cur, cur + 1u,
                                                  memory_order_relaxed, memory_order_relaxed))
            return cur + 1u;
    }
#elif defined(_WIN32)
    for (;;) {
        uint32_t cur = (uint32_t)InterlockedCompareExchange(&g_runtime_mega_serial, 0, 0);
        if (cur == UINT32_MAX)
            return 0u;
        uint32_t next = cur + 1u;
        if ((uint32_t)InterlockedCompareExchange(&g_runtime_mega_serial, (LONG)next, (LONG)cur) ==
            cur)
            return next;
    }
#elif defined(__GNUC__) || defined(__clang__)
    uint32_t cur = __atomic_load_n(&g_runtime_mega_serial, __ATOMIC_RELAXED);
    for (;;) {
        if (cur == UINT32_MAX)
            return 0u;
        if (__atomic_compare_exchange_n(&g_runtime_mega_serial, &cur, cur + 1u, 1, __ATOMIC_RELAXED,
                                        __ATOMIC_RELAXED))
            return cur + 1u;
    }
#else
    uint32_t res = 0u;
    pthread_mutex_lock(&g_runtime_mega_serial_lock);
    if (g_runtime_mega_serial < UINT32_MAX)
        res = ++g_runtime_mega_serial;
    pthread_mutex_unlock(&g_runtime_mega_serial_lock);
    return res;
#endif
}

uint64_t qjs_turbo_next_runtime_mega_epoch(void)
{
    uint32_t serial = turbo_alloc_runtime_mega_serial();
    if (!serial)
        return 0ull;
    return ((uint64_t)serial << 32) | 1ull;
}

#ifdef QJS_TEST_CTOR_CACHE_PROBES
#if defined(_MSC_VER)
#define QJS_TEST_TLS __declspec(thread)
#else
#define QJS_TEST_TLS _Thread_local
#endif

static QJS_TEST_TLS uint64_t g_test_ctor_hits = 0;
static QJS_TEST_TLS uint64_t g_test_ctor_misses = 0;
static QJS_TEST_TLS uint64_t g_test_ctor_declines = 0;

void qjs_test_ctor_cache_record_hit(void)
{
    g_test_ctor_hits++;
}

void qjs_test_ctor_cache_record_miss(void)
{
    g_test_ctor_misses++;
}

void qjs_test_ctor_cache_record_decline(void)
{
    g_test_ctor_declines++;
}

void qjs_test_ctor_cache_get_stats(uint64_t out[3])
{
    out[0] = g_test_ctor_hits;
    out[1] = g_test_ctor_misses;
    out[2] = g_test_ctor_declines;
}

void qjs_test_ctor_cache_reset_stats(void)
{
    g_test_ctor_hits = 0;
    g_test_ctor_misses = 0;
    g_test_ctor_declines = 0;
}

uint32_t qjs_test_runtime_mega_serial_swap(uint32_t new_val)
{
#if !defined(__STDC_NO_ATOMICS__)
    return atomic_exchange_explicit(&g_runtime_mega_serial, new_val, memory_order_acq_rel);
#elif defined(_WIN32)
    return (uint32_t)InterlockedExchange(&g_runtime_mega_serial, (LONG)new_val);
#elif defined(__GNUC__) || defined(__clang__)
    return __atomic_exchange_n(&g_runtime_mega_serial, new_val, __ATOMIC_ACQ_REL);
#else
    uint32_t prev;
    pthread_mutex_lock(&g_runtime_mega_serial_lock);
    prev = g_runtime_mega_serial;
    g_runtime_mega_serial = new_val;
    pthread_mutex_unlock(&g_runtime_mega_serial_lock);
    return prev;
#endif
}
#endif

#ifdef QJS_TURBO_NO_CORE_OVERLAY
/* Fallback definitions when built without the declared core overlay. */
JS_EXTERN int JS_SetRuntimeTurboOptions(JSRuntime *rt, const QJSTurboOptions *opts)
{
    if (!rt || !opts)
        return -1;
    if (opts->struct_size != 0 && opts->struct_size != sizeof(*opts))
        return -1;
    if (!valid_tristate(opts->own_bytecode_tail) || !valid_tristate(opts->property_ic) ||
        !valid_tristate(opts->frame_backend) || !valid_tristate(opts->hybrid_gc) ||
        !valid_tristate(opts->binding_cell) || opts->property_ic_warmup < QJS_TURBO_DEFAULT ||
        !valid_options_flags(opts->flags))
        return -1;
    if (opts->own_bytecode_tail != QJS_TURBO_DEFAULT)
        return -1;
    return 0;
}

JS_EXTERN size_t JS_PurgePropertyIC(JSRuntime *rt)
{
    (void)rt;
    return 0;
}

JS_EXTERN int QJS_GetTurboInfo(JSRuntime *rt, QJSTurboInfo *info)
{
    QJSTurboInfo local;
    uint32_t caller_size;
    size_t copy_size;
    (void)rt;
    if (!info)
        return -1;
    caller_size = info->struct_size;
    if (caller_size == 0)
        caller_size = (uint32_t)sizeof(local);
    else if (caller_size < sizeof(uint32_t))
        return -1;
    memset(&local, 0, sizeof(local));
    copy_size = caller_size < sizeof(local) ? (size_t)caller_size : sizeof(local);
    local.struct_size = (uint32_t)copy_size;
    local.api_version = QJS_TURBO_API_VERSION;
    local.backend = (QJSTurboBackend)QJS_TURBO_EFFECTIVE_BACKEND_ID;
    local.backend_name = QJS_TURBO_EFFECTIVE_BACKEND_NAME;
    local.native_vm_compiled = (QJS_TURBO_EFFECTIVE_BACKEND_ID != 0) ? 1u : 0u;
    local.pregenerated_asm = (QJS_TURBO_PREGEN_ASM != 0) ? 1u : 0u;
    memcpy(info, &local, copy_size);
    return 0;
}

JS_EXTERN int QJS_GetDateValue(JSContext *ctx, JSValueConst v, double *epoch_ms)
{
    uint8_t *bc;
    size_t bc_len = 0;
    JSValue num;
    double d = 0.0;

    if (!ctx || !epoch_ms)
        return -1;
    if (!JS_IsDate(v)) {
        JS_ThrowTypeError(ctx, "not a Date object");
        return -1;
    }
    /* Pure-C internal [[DateValue]] extraction via wire format without invoking any JS or
     * user-overridable Date.prototype / globalThis.Date lookups:
     * JS_WriteObject emits [BC_VERSION(1), csum(4), atom_count=0(1), BC_TAG_DATE(1), <Number>]. */
    bc = JS_WriteObject(ctx, &bc_len, v, 0);
    if (!bc)
        return -1;
    if (bc_len < 8u || bc[5] != 0u) {
        js_free(ctx, bc);
        JS_ThrowTypeError(ctx, "not a Date object");
        return -1;
    }
    memset(bc + 1, 0xFF, 4);
    memmove(bc + 6, bc + 7, bc_len - 7u);
    num = JS_ReadObject(ctx, bc, bc_len - 1u, 0);
    js_free(ctx, bc);
    if (JS_IsException(num))
        return -1;
    if (!JS_IsNumber(num) || JS_ToFloat64(ctx, &d, num) < 0) {
        JS_FreeValue(ctx, num);
        JS_ThrowTypeError(ctx, "not a Date object");
        return -1;
    }
    JS_FreeValue(ctx, num);
    *epoch_ms = d;
    return 0;
}

JS_EXTERN JSValue QJS_NewArrayBufferAlias(JSContext *ctx, JSValueConst obj)
{
    (void)obj;
    return ctx ? JS_ThrowTypeError(ctx, "ArrayBuffer alias requires turbo core overlay")
               : JS_EXCEPTION;
}

JS_EXTERN int JS_IsHardUnwindActive(JSRuntime *rt)
{
    (void)rt;
    return 0;
}

JS_EXTERN int JS_ConsumeHardUnwindException(JSContext *ctx, JSHardUnwindDiag *out_diag)
{
    if (!ctx)
        return -1;
    if (out_diag)
        memset(out_diag, 0, sizeof(*out_diag));
    return 0;
}

JS_EXTERN int QJS_SetGCScheduler(JSRuntime *rt, const QJSGCSchedulerConfig *cfg)
{
    if (!rt || !cfg)
        return -1;
    if (cfg->struct_size != 0 && cfg->struct_size != sizeof(*cfg))
        return -1;
    if (cfg->reserved[0] != 0 || cfg->reserved[1] != 0)
        return -1;
    return (cfg->sync_free_budget > 0) ? -1 : 0;
}

JS_EXTERN void QJS_SetGCFrameMode(JSRuntime *rt, int in_frame)
{
    (void)rt;
    (void)in_frame;
}

JS_EXTERN QJSGCIdleStatus QJS_RunGCIdle(JSRuntime *rt, uint64_t budget_us)
{
    (void)rt;
    (void)budget_us;
    return QJS_GC_IDLE_DONE;
}

JS_EXTERN int QJS_DefineLazyGlobal(JSContext *ctx, JSAtom atom, JSValueConst loader, int flags)
{
    (void)atom;
    (void)loader;
    (void)flags;
    if (ctx)
        JS_ThrowTypeError(ctx, "lazy globals require the turbo core overlay");
    return -1;
}

JS_EXTERN uint8_t *QJS_WriteLazyBytecode(JSContext *ctx, size_t *psize, JSValueConst obj, int flags)
{
    if (psize)
        *psize = 0;
    if (!ctx)
        return NULL;
    if (flags & QJS_WRITE_OBJ_LAZY_MODULE) {
        JS_ThrowTypeError(ctx, "QBC modules require the turbo core overlay");
        return NULL;
    }
    return JS_WriteObject(ctx, psize, obj,
                          JS_WRITE_OBJ_BYTECODE |
                              (flags & (JS_WRITE_OBJ_STRIP_SOURCE | JS_WRITE_OBJ_STRIP_DEBUG |
                                        JS_WRITE_OBJ_SOURCE_OFFSETS)));
}

JS_EXTERN uint8_t *QJS_WriteLazyBytecodeEntries(JSContext *ctx, size_t *psize, uint32_t count,
                                                const JSValueConst *funcs, uint32_t *out_func_ids,
                                                int flags)
{
    if (psize)
        *psize = 0;
    if (!ctx)
        return NULL;
    if (count == 1u && funcs) {
        if (out_func_ids)
            out_func_ids[0] = 0u;
        return QJS_WriteLazyBytecode(ctx, psize, funcs[0], flags);
    }
    JS_ThrowTypeError(ctx, "multi-entry lazy bytecode requires turbo core overlay");
    return NULL;
}

JS_EXTERN JSValue QJS_ReadLazyBytecode(JSContext *ctx, const uint8_t *buf, size_t buf_len,
                                       QJSBufferReleaseFunc *release_fn, void *opaque, int flags)
{
    if (!ctx) {
        if (release_fn)
            release_fn(opaque, buf, buf_len);
        return JS_EXCEPTION;
    }
    JSValue res = JS_ReadObject(
        ctx, buf, buf_len,
        JS_READ_OBJ_BYTECODE |
            (flags & (JS_READ_OBJ_ROM_DATA | JS_READ_OBJ_SAB | JS_READ_OBJ_REFERENCE)));
    if (release_fn)
        release_fn(opaque, buf, buf_len);
    return res;
}

JS_EXTERN QJSLazyImage *QJS_RetainLazyImage(JSContext *ctx, JSValueConst lazy_func)
{
    (void)ctx;
    (void)lazy_func;
    return NULL;
}

JS_EXTERN void QJS_ReleaseLazyImage(JSRuntime *rt, QJSLazyImage *img)
{
    (void)rt;
    (void)img;
}

JS_EXTERN JSValue QJS_NewLazyClosure(JSContext *ctx, QJSLazyImage *img, uint32_t func_id)
{
    (void)img;
    (void)func_id;
    return ctx ? JS_ThrowTypeError(ctx, "lazy bytecode overlay disabled") : JS_EXCEPTION;
}

JS_EXTERN void QJS_GetLazyBytecodeStats(JSRuntime *rt, QJSLazyBytecodeStats *out)
{
    (void)rt;
    if (out)
        memset(out, 0, sizeof(*out));
}

JS_EXTERN void QJS_BeginStartupGCWindow(JSRuntime *rt, size_t budget_bytes)
{
    (void)rt;
    (void)budget_bytes;
}

JS_EXTERN void QJS_EndStartupGCWindow(JSRuntime *rt)
{
    (void)rt;
}

JS_EXTERN void QJS_SetImmutableSource(JSRuntime *rt, const char *base, size_t len)
{
    (void)rt;
    (void)base;
    (void)len;
}

JS_EXTERN void QJS_SetAllowDynamicCode(JSContext *ctx, bool allow)
{
    if (ctx && !allow) {
        (void)JS_ThrowInternalError(
            ctx, "QJS_SetAllowDynamicCode(false) requires QJS_ENABLE_TURBO_CORE_OVERLAY=ON");
    }
}

JS_EXTERN bool QJS_GetAllowDynamicCode(JSContext *ctx)
{
    (void)ctx;
    return true;
}

JS_EXTERN void QJS_GetErrorSourceLocation(JSContext *ctx, JSValueConst error, JSValue *filename,
                                          int *line, int *column)
{
    (void)ctx;
    (void)error;
    if (filename)
        *filename = JS_UNDEFINED;
    if (line)
        *line = 0;
    if (column)
        *column = -1;
}
#endif
