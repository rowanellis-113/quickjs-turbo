/* End-to-end WASI Reactor test harness exercising quickjs-turbo::qjs-wasi-cdp. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"
#include "wasi-cdp-bridge.h"

static JSRuntime *g_rt = NULL;
static JSContext *g_ctx = NULL;
static QJSCdpSession *g_cdp = NULL;

static JSRuntime *g_dual_rt[2] = {NULL, NULL};
static JSContext *g_dual_ctx[2] = {NULL, NULL};
static QJSCdpSession *g_dual_cdp[2] = {NULL, NULL};

__attribute__((export_name("wasm_alloc"))) void *wasm_alloc(uint32_t size)
{
    return malloc(size ? size : 1);
}

__attribute__((export_name("wasm_free"))) void wasm_free(void *ptr)
{
    free(ptr);
}

__attribute__((export_name("test_init"))) int32_t test_init(void)
{
    if (g_rt) {
        return 0;
    }
    g_rt = JS_NewRuntime();
    if (!g_rt) {
        return -1;
    }
    g_ctx = JS_NewContext(g_rt);
    if (!g_ctx) {
        return -2;
    }
    g_cdp = QJS_WasmCdpAttach(g_ctx, 0);
    if (!g_cdp) {
        return -3;
    }
    return QJS_WasmCdpOnConnected(g_cdp);
}

__attribute__((export_name("test_dispatch"))) int32_t test_dispatch(const char *json, uint32_t len)
{
    return QJS_WasmCdpDispatch(g_cdp, json, len);
}

__attribute__((export_name("test_eval_i32"))) int32_t test_eval_i32(const char *code,
                                                                    uint32_t code_len,
                                                                    const char *filename,
                                                                    uint32_t fname_len)
{
    char *src = (char *)malloc((size_t)code_len + 1);
    char *fname = (char *)malloc((size_t)fname_len + 1);
    JSValue val;
    int32_t out = 0;

    if (!src || !fname) {
        free(src);
        free(fname);
        return -999999;
    }
    memcpy(src, code, code_len);
    src[code_len] = '\0';
    memcpy(fname, filename, fname_len);
    fname[fname_len] = '\0';
    val = JS_Eval(g_ctx, src, (size_t)code_len, fname, JS_EVAL_TYPE_GLOBAL);
    free(src);
    free(fname);
    if (JS_IsException(val)) {
        JSValue exc = JS_GetException(g_ctx);
        JS_FreeValue(g_ctx, exc);
        return -888888;
    }
    JS_ToInt32(g_ctx, &out, val);
    JS_FreeValue(g_ctx, val);
    return out;
}

__attribute__((export_name("test_destroy"))) void test_destroy(void)
{
    if (g_cdp) {
        QJS_WasmCdpOnDisconnected(g_cdp);
        QJS_WasmCdpDetach(g_cdp);
        g_cdp = NULL;
    }
    if (g_ctx) {
        JS_FreeContext(g_ctx);
        g_ctx = NULL;
    }
    if (g_rt) {
        JS_FreeRuntime(g_rt);
        g_rt = NULL;
    }
}

__attribute__((export_name("test_dual_init"))) int32_t test_dual_init(int32_t slot)
{
    if (slot < 0 || slot >= 2) {
        return -10;
    }
    if (g_dual_rt[slot]) {
        return 0;
    }
    g_dual_rt[slot] = JS_NewRuntime();
    if (!g_dual_rt[slot]) {
        return -1;
    }
    g_dual_ctx[slot] = JS_NewContext(g_dual_rt[slot]);
    if (!g_dual_ctx[slot]) {
        return -2;
    }
    g_dual_cdp[slot] = QJS_WasmCdpAttach(g_dual_ctx[slot], 0);
    if (!g_dual_cdp[slot]) {
        return -3;
    }
    return QJS_WasmCdpOnConnected(g_dual_cdp[slot]);
}

__attribute__((export_name("test_dual_dispatch"))) int32_t test_dual_dispatch(int32_t slot,
                                                                              const char *json,
                                                                              uint32_t len)
{
    if (slot < 0 || slot >= 2 || !g_dual_cdp[slot]) {
        return -1;
    }
    return QJS_WasmCdpDispatch(g_dual_cdp[slot], json, len);
}

__attribute__((export_name("test_dual_destroy"))) void test_dual_destroy(int32_t slot)
{
    if (slot < 0 || slot >= 2) {
        return;
    }
    if (g_dual_cdp[slot]) {
        QJS_WasmCdpOnDisconnected(g_dual_cdp[slot]);
        QJS_WasmCdpDetach(g_dual_cdp[slot]);
        g_dual_cdp[slot] = NULL;
    }
    if (g_dual_ctx[slot]) {
        JS_FreeContext(g_dual_ctx[slot]);
        g_dual_ctx[slot] = NULL;
    }
    if (g_dual_rt[slot]) {
        JS_FreeRuntime(g_dual_rt[slot]);
        g_dual_rt[slot] = NULL;
    }
}
