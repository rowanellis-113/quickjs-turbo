/* Flat WebAssembly/WASI host bridge for QuickJS-Turbo Layer 2 serverless CDP (qjs-cdp-core).
 *
 * Designed for WASI Reactor, quickjs-wasi, and Emscripten embedders whose host owns the
 * WebSocket / postMessage / IPC transport and forwards CDP JSON strings across linear memory.
 */
#ifndef QUICKJS_TURBO_WASI_CDP_BRIDGE_H
#define QUICKJS_TURBO_WASI_CDP_BRIDGE_H

#include <stdint.h>
#include "quickjs-turbo-debug.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create and attach a serverless CDP session to `ctx`, installing console hooks.
 * Returns an opaque QJSCdpSession pointer, or NULL on error. */
QJS_CDP_EXTERN QJSCdpSession *QJS_WasmCdpAttach(JSContext *ctx, int32_t break_on_start);

/* Detach and destroy a session created by QJS_WasmCdpAttach. */
QJS_CDP_EXTERN void QJS_WasmCdpDetach(QJSCdpSession *session);

/* Notify the session that a DevTools client connected / disconnected. */
QJS_CDP_EXTERN int32_t QJS_WasmCdpOnConnected(QJSCdpSession *session);
QJS_CDP_EXTERN void QJS_WasmCdpOnDisconnected(QJSCdpSession *session);

/* Query pause / wait-for-debugger states. */
QJS_CDP_EXTERN int32_t QJS_WasmCdpIsWaiting(const QJSCdpSession *session);
QJS_CDP_EXTERN int32_t QJS_WasmCdpIsPaused(const QJSCdpSession *session);

/* Feed one complete UTF-8 JSON CDP command into the session. */
QJS_CDP_EXTERN int32_t QJS_WasmCdpDispatch(QJSCdpSession *session, const char *json, uint32_t len);

/* Request an asynchronous fast pause or hard-unwind termination from a paused state. */
QJS_CDP_EXTERN int32_t QJS_WasmCdpRequestPause(QJSCdpSession *session);
QJS_CDP_EXTERN void QJS_WasmCdpTerminateFromPause(QJSCdpSession *session);

#ifdef __cplusplus
}
#endif

#endif /* QUICKJS_TURBO_WASI_CDP_BRIDGE_H */
