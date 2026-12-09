/* Flat WebAssembly/WASI host bridge over quickjs-turbo::qjs-cdp-core.
 *
 * Host imports (module "env"):
 *   - qjs_cdp_host_send(ptr, len): deliver one UTF-8 CDP response/event JSON payload to the host.
 *   - qjs_cdp_host_pump(wait_ms): wait up to wait_ms while paused, feeding incoming CDP JSON
 *     commands into QJS_WasmCdpDispatch, and return >= 0 normally or < 0 on client disconnect.
 */
#include "wasi-cdp-bridge.h"

#include <stddef.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

#if defined(__wasi__) || defined(__EMSCRIPTEN__)
#define QJS_WASM_CDP_EXPORT(name) __attribute__((export_name(#name)))
__attribute__((import_module("env"), import_name("qjs_cdp_host_send"))) extern void
qjs_cdp_host_send(const char *json, uint32_t len);

__attribute__((import_module("env"), import_name("qjs_cdp_host_pump"))) extern int32_t
qjs_cdp_host_pump(int32_t wait_ms);
#else
#define QJS_WASM_CDP_EXPORT(name)
extern void qjs_cdp_host_send(const char *json, uint32_t len);
extern int32_t qjs_cdp_host_pump(int32_t wait_ms);
#endif

typedef struct WasiCdpBridgeState {
    QJSCdpSession *session;
    JSRuntime *rt;
    QJSDebugSignal *sig;
    int owns_interrupt_cb;
    int sampling_active;
    uint32_t sampling_interval_us;
    uint64_t last_sample_us;
} WasiCdpBridgeState;

static uint64_t wasi_cdp_now_us(void)
{
#if defined(CLOCK_MONOTONIC)
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * UINT64_C(1000000) + (uint64_t)(ts.tv_nsec / 1000);
    }
#endif
    {
        struct timeval tv;
        if (gettimeofday(&tv, NULL) == 0) {
            return (uint64_t)tv.tv_sec * UINT64_C(1000000) + (uint64_t)tv.tv_usec;
        }
    }
    return 0;
}

static void wasi_cdp_send_trampoline(const char *json, size_t len, void *opaque)
{
    (void)opaque;
    qjs_cdp_host_send(json, (uint32_t)len);
}

static int wasi_cdp_pump_trampoline(QJSCdpSession *session, int wait_ms, void *opaque)
{
    (void)session;
    (void)opaque;
    return (int)qjs_cdp_host_pump((int32_t)wait_ms);
}

static void wasi_cdp_interrupt_cb(JSContext *ctx, void *opaque);

static void wasi_cdp_release_interrupt_owner(WasiCdpBridgeState *st)
{
    if (!st) {
        return;
    }
    st->sampling_active = 0;
    if (st->owns_interrupt_cb) {
        if (st->rt) {
            (void)QJS_DebugClearInterruptCallbackIfOwner(st->rt, wasi_cdp_interrupt_cb, st);
        }
        st->owns_interrupt_cb = 0;
    }
}

static void wasi_cdp_on_signal_update(QJSDebugSignal *new_sig, void *opaque)
{
    WasiCdpBridgeState *st = (WasiCdpBridgeState *)opaque;

    if (!st) {
        return;
    }
    if (st->sig) {
        QJS_DebugReleaseSignal(st->sig);
        st->sig = NULL;
    }
    if (new_sig) {
        st->sig = QJS_CdpAcquireSignal(st->session);
        if (st->rt && QJS_DebugSetInterruptCallback(st->rt, wasi_cdp_interrupt_cb, st) == 0) {
            st->owns_interrupt_cb = 1;
        }
    } else {
        wasi_cdp_release_interrupt_owner(st);
    }
}

static void wasi_cdp_on_sampling_change(int active, uint32_t interval_us, void *opaque)
{
    WasiCdpBridgeState *st = (WasiCdpBridgeState *)opaque;

    if (!st) {
        return;
    }
    if (active && st->owns_interrupt_cb) {
        st->sampling_interval_us = interval_us > 0 ? interval_us : 1000u;
        st->last_sample_us = wasi_cdp_now_us();
        st->sampling_active = 1;
        if (st->rt) {
            QJS_DebugSignalInterrupt(st->rt);
        }
    } else {
        st->sampling_active = 0;
    }
}

/* Cooperative safepoint CPU sampler for single-threaded WASI/Wasm hosts.
 * Runs only while Profiler.start is active; stops re-arming immediately on Profiler.stop. */
static void wasi_cdp_interrupt_cb(JSContext *ctx, void *opaque)
{
    WasiCdpBridgeState *st = (WasiCdpBridgeState *)opaque;
    uint64_t now_us;

    (void)ctx;
    if (!st || !st->owns_interrupt_cb || !st->sampling_active || !st->rt) {
        return;
    }
    now_us = wasi_cdp_now_us();
    if (now_us >= st->last_sample_us &&
        (now_us - st->last_sample_us) >= (uint64_t)st->sampling_interval_us) {
        st->last_sample_us = now_us;
        if (!st->sig && st->session) {
            st->sig = QJS_CdpAcquireSignal(st->session);
        }
        if (st->sig) {
            (void)QJS_DebugSignalSample(st->sig);
        }
    }
    QJS_DebugSignalInterrupt(st->rt);
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpAttach)
QJS_CDP_EXTERN QJSCdpSession *QJS_WasmCdpAttach(JSContext *ctx, int32_t break_on_start)
{
    QJSCdpSession *session;
    WasiCdpBridgeState *st;
    QJSCdpEmbedderHooks hooks;
    JSRuntime *rt;

    if (!ctx) {
        return NULL;
    }
    rt = JS_GetRuntime(ctx);
    st = (WasiCdpBridgeState *)calloc(1, sizeof(*st));
    if (!st) {
        return NULL;
    }
    session = QJS_CdpCreate(ctx, wasi_cdp_send_trampoline, wasi_cdp_pump_trampoline, st);
    if (!session) {
        free(st);
        return NULL;
    }
    st->session = session;
    st->rt = rt;

    hooks.struct_size = sizeof(hooks);
    hooks.on_signal_update = wasi_cdp_on_signal_update;
    hooks.on_sampling_change = wasi_cdp_on_sampling_change;
    hooks.on_pause_state_change = NULL;
    hooks.should_abort_snapshot = NULL;
    hooks.max_snapshot_native_bytes = 0;
    hooks.snapshot_allocator = NULL;
    QJS_CdpSetEmbedderHooks(session, &hooks, st);

    QJS_CdpInstallConsoleHooks(session, QJS_CDP_CONSOLE_DEFAULT);
    QJS_CdpSetBreakOnStart(session, break_on_start ? 1 : 0);
    return session;
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpDetach)
QJS_CDP_EXTERN void QJS_WasmCdpDetach(QJSCdpSession *session)
{
    WasiCdpBridgeState *st;

    if (!session) {
        return;
    }
    st = (WasiCdpBridgeState *)QJS_CdpGetOpaque(session);
    QJS_CdpDestroy(session);
    if (st) {
        wasi_cdp_release_interrupt_owner(st);
        if (st->sig) {
            QJS_DebugReleaseSignal(st->sig);
            st->sig = NULL;
        }
        free(st);
    }
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpOnConnected)
QJS_CDP_EXTERN int32_t QJS_WasmCdpOnConnected(QJSCdpSession *session)
{
    if (!session) {
        return -1;
    }
    return (int32_t)QJS_CdpOnClientConnected(session);
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpOnDisconnected)
QJS_CDP_EXTERN void QJS_WasmCdpOnDisconnected(QJSCdpSession *session)
{
    WasiCdpBridgeState *st;

    if (!session) {
        return;
    }
    st = (WasiCdpBridgeState *)QJS_CdpGetOpaque(session);
    QJS_CdpOnClientDisconnected(session);
    if (st) {
        wasi_cdp_release_interrupt_owner(st);
        if (st->sig) {
            QJS_DebugReleaseSignal(st->sig);
            st->sig = NULL;
        }
    }
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpIsWaiting)
QJS_CDP_EXTERN int32_t QJS_WasmCdpIsWaiting(const QJSCdpSession *session)
{
    if (!session) {
        return 0;
    }
    return (int32_t)QJS_CdpIsWaitingForDebugger(session);
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpIsPaused)
QJS_CDP_EXTERN int32_t QJS_WasmCdpIsPaused(const QJSCdpSession *session)
{
    if (!session) {
        return 0;
    }
    return (int32_t)QJS_CdpIsPaused(session);
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpDispatch)
QJS_CDP_EXTERN int32_t QJS_WasmCdpDispatch(QJSCdpSession *session, const char *json, uint32_t len)
{
    if (!session || (!json && len > 0)) {
        return -1;
    }
    return (int32_t)QJS_CdpDispatch(session, json, (size_t)len);
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpRequestPause)
QJS_CDP_EXTERN int32_t QJS_WasmCdpRequestPause(QJSCdpSession *session)
{
    if (!session) {
        return -1;
    }
    return (int32_t)QJS_CdpRequestFastPause(session);
}

QJS_WASM_CDP_EXPORT(QJS_WasmCdpTerminateFromPause)
QJS_CDP_EXTERN void QJS_WasmCdpTerminateFromPause(QJSCdpSession *session)
{
    if (session) {
        QJS_CdpTerminateFromPause(session);
    }
}
