/* Comprehensive M2 test suite for QuickJS-Turbo Layer 2+3 CDP library (qjs-cdp).
 * Covers:
 *  1. Pure C JSON + UTF-8 / UTF-16 lone surrogate round-trips (RFC 8259 validity).
 *  2. Stateful CDP commands (setSkipAllPauses, setBreakpointsActive, discardConsoleEntries,
 *     releaseObject/releaseObjectGroup, runIfWaitingForDebugger, -32601 unknown methods).
 *  3. RemoteObject & Runtime.getProperties (Proxy zero-trap, Promise pending guard,
 *     Map/Set read-only [[Entries]] zero-side-effect, returnByValue, generatePreview,
 *     callFunctionOn, getters non-invocation).
 *  4. Layer 1 chained Promise hook async call stack (preserving host JS_SetPromiseHook).
 *  5. Console hooks (idempotency, host pass-through, wrapper-frame omission, post-destroy safety)
 *     and paused frame Watch / setVariableValue isolation.
 *  6. Built-in loopback HTTP /json + RFC 6455 WS server (port=0, concurrent HTTP + WS,
 *     2nd WS 400 rejection, DNS Rebinding Host 403, CSWSH Origin 403, wrong UUID 404,
 *     fragmented frames + interleaved Ping/Pong, >64 KiB 64-bit frames, cross-thread pause,
 *     disconnect auto-detach, unmasked client 1002 close, dual-stack localhost, QJS_CdpStartFromEnv).
 */

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo-debug.h"
#include "quickjs-turbo.h"
#include "quickjs.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET test_sock_t;
#define TEST_INVALID_SOCK INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int test_sock_t;
#define TEST_INVALID_SOCK (-1)
#endif

static int g_failures = 0;

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg));                      \
            g_failures++;                                                                          \
        }                                                                                          \
    } while (0)

/* --- Strict RFC 3629 UTF-8 Validator (rejects surrogates ED A0 80..ED BF BF & overlongs) --- */

static int is_valid_strict_utf8(const char *s, size_t len)
{
    const uint8_t *p = (const uint8_t *)s;
    size_t i = 0;
    while (i < len) {
        uint8_t c = p[i];
        if (c < 0x80u) {
            i++;
        } else if ((c & 0xE0u) == 0xC0u) {
            uint32_t cp;
            if (i + 1 >= len || (p[i + 1] & 0xC0u) != 0x80u)
                return 0;
            cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(p[i + 1] & 0x3Fu);
            if (cp < 0x80u)
                return 0;
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            uint32_t cp;
            if (i + 2 >= len || (p[i + 1] & 0xC0u) != 0x80u || (p[i + 2] & 0xC0u) != 0x80u)
                return 0;
            cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(p[i + 1] & 0x3Fu) << 6) |
                 (uint32_t)(p[i + 2] & 0x3Fu);
            if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu))
                return 0;
            i += 3;
        } else if ((c & 0xF8u) == 0xF0u) {
            uint32_t cp;
            if (i + 3 >= len || (p[i + 1] & 0xC0u) != 0x80u || (p[i + 2] & 0xC0u) != 0x80u ||
                (p[i + 3] & 0xC0u) != 0x80u)
                return 0;
            cp = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(p[i + 1] & 0x3Fu) << 12) |
                 ((uint32_t)(p[i + 2] & 0x3Fu) << 6) | (uint32_t)(p[i + 3] & 0x3Fu);
            if (cp < 0x10000u || cp > 0x10FFFFu)
                return 0;
            i += 4;
        } else {
            return 0;
        }
    }
    return 1;
}

/* --- In-Memory Layer 2 Harness --- */

typedef struct MemMsg {
    char *json;
    size_t len;
} MemMsg;

typedef struct MemHarness {
    MemMsg *msgs;
    size_t count;
    size_t cap;
    /* Optional scripted commands fed during pump_fn (while paused). */
    const char **pause_cmds;
    size_t pause_cmd_count;
    size_t pause_cmd_idx;
    void (*on_pause_hook)(QJSCdpSession *s, struct MemHarness *h);
    int pause_hits;
    int all_valid_utf8;
} MemHarness;

static void harness_init(MemHarness *h)
{
    memset(h, 0, sizeof(*h));
    h->all_valid_utf8 = 1;
}

static void harness_clear_msgs(MemHarness *h)
{
    size_t i;
    for (i = 0; i < h->count; i++)
        free(h->msgs[i].json);
    h->count = 0;
}

static void harness_free(MemHarness *h)
{
    harness_clear_msgs(h);
    free(h->msgs);
    memset(h, 0, sizeof(*h));
}

static void harness_send_cb(const char *json, size_t len, void *opaque)
{
    MemHarness *h = (MemHarness *)opaque;
    if (!is_valid_strict_utf8(json, len))
        h->all_valid_utf8 = 0;
    if (h->count == h->cap) {
        size_t ncap = h->cap ? h->cap * 2 : 32;
        MemMsg *nm = (MemMsg *)realloc(h->msgs, ncap * sizeof(*nm));
        if (!nm)
            return;
        h->msgs = nm;
        h->cap = ncap;
    }
    h->msgs[h->count].json = (char *)malloc(len + 1);
    if (!h->msgs[h->count].json)
        return;
    memcpy(h->msgs[h->count].json, json, len);
    h->msgs[h->count].json[len] = '\0';
    h->msgs[h->count].len = len;
    h->count++;
}

static int harness_pump_cb(QJSCdpSession *s, int wait_ms, void *opaque)
{
    MemHarness *h = (MemHarness *)opaque;
    (void)wait_ms;
    h->pause_hits++;
    if (h->on_pause_hook) {
        h->on_pause_hook(s, h);
        return 0;
    }
    if (h->pause_cmd_idx < h->pause_cmd_count) {
        const char *cmd = h->pause_cmds[h->pause_cmd_idx++];
        (void)QJS_CdpDispatch(s, cmd, strlen(cmd));
        return 0;
    }
    /* Default safety resume so tests never hang. */
    {
        const char *res = "{\"id\":99999,\"method\":\"Debugger.resume\"}";
        (void)QJS_CdpDispatch(s, res, strlen(res));
    }
    return 0;
}

static const char *harness_find_response(const MemHarness *h, int id)
{
    char needle[32];
    size_t i;
    snprintf(needle, sizeof(needle), "\"id\":%d,", id);
    for (i = h->count; i > 0; i--) {
        if (strstr(h->msgs[i - 1].json, needle) != NULL)
            return h->msgs[i - 1].json;
    }
    return NULL;
}

static const char *harness_find_event(const MemHarness *h, const char *method)
{
    char needle[96];
    size_t i;
    snprintf(needle, sizeof(needle), "\"method\":\"%s\"", method);
    for (i = h->count; i > 0; i--) {
        if (strstr(h->msgs[i - 1].json, needle) != NULL)
            return h->msgs[i - 1].json;
    }
    return NULL;
}

static int harness_count_events(const MemHarness *h, const char *method)
{
    char needle[96];
    size_t i;
    int cnt = 0;
    snprintf(needle, sizeof(needle), "\"method\":\"%s\"", method);
    for (i = 0; i < h->count; i++) {
        if (strstr(h->msgs[i].json, needle) != NULL)
            cnt++;
    }
    return cnt;
}

static int extract_json_field_str(const char *json, const char *key, char *out, size_t out_cap)
{
    char needle[96];
    const char *p;
    size_t n = 0;
    snprintf(needle, sizeof(needle), "\"%s\":\"", key);
    p = strstr(json, needle);
    if (!p)
        return 0;
    p += strlen(needle);
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            if (n + 2 < out_cap) {
                out[n++] = *p++;
                out[n++] = *p++;
            } else {
                break;
            }
        } else {
            if (n + 1 < out_cap)
                out[n++] = *p;
            p++;
        }
    }
    out[n] = '\0';
    return (*p == '"') ? 1 : 0;
}

static const char *dispatch_and_get(QJSCdpSession *s, MemHarness *h, int id, const char *json)
{
    (void)QJS_CdpDispatch(s, json, strlen(json));
    return harness_find_response(h, id);
}

static JSValue eval_ok(JSContext *ctx, const char *code, const char *file)
{
    JSValue v = JS_Eval(ctx, code, strlen(code), file, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        const char *cs = JS_ToCString(ctx, exc);
        fprintf(stderr, "JS eval error in %s: %s\n", file, cs ? cs : "<exc>");
        if (cs)
            JS_FreeCString(ctx, cs);
        JS_FreeValue(ctx, exc);
        g_failures++;
    }
    return v;
}

/* ============================================================================
 * Test 1: Valid RFC 8259 UTF-8 JSON & UTF-16 Lone Surrogate Round-Trip
 * ============================================================================ */

static void test_json_utf8_surrogate_roundtrip(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    MemHarness h;
    QJSCdpSession *s;
    const char *resp;
    char raw_val[256];
    char call_cmd[512];

    harness_init(&h);
    s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
    CHECK(QJS_CdpOnClientConnected(s) == 0, "T1 connect");

    /* Create test strings covering: Chinese BMP, U+1F600 emoji, lone high, lone low, mixed. */
    {
        const char *setup =
            "globalThis.s_cn = '\\u4e2d\\u6587';\n"
            "globalThis.s_emoji = '\\uD83D\\uDE00';\n"
            "globalThis.s_hi = '\\uD800';\n"
            "globalThis.s_lo = '\\uDC00';\n"
            "globalThis.s_mix = '\\uD800\\u4e2d\\uD83D\\uDE00\\uDC00';\n"
            "globalThis.checkEq = function(name, v) { return globalThis[name] === v && globalThis[name].length === v.length; };\n";
        JSValue r = eval_ok(ctx, setup, "t1.js");
        JS_FreeValue(ctx, r);
    }

    /* 1a. Chinese BMP -> valid UTF-8 E4 B8 AD E6 96 87 */
    resp = dispatch_and_get(
        s, &h, 1,
        "{\"id\":1,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"s_cn\"}}");
    CHECK(resp != NULL && strstr(resp, "\xe4\xb8\xad\xe6\x96\x87") != NULL,
          "T1 Chinese emitted as valid UTF-8");
    CHECK(extract_json_field_str(resp, "value", raw_val, sizeof(raw_val)), "T1 extract s_cn");
    snprintf(call_cmd, sizeof(call_cmd),
             "{\"id\":2,\"method\":\"Runtime.callFunctionOn\",\"params\":"
             "{\"functionDeclaration\":\"function(a){return checkEq('s_cn',a);}\","
             "\"arguments\":[{\"value\":\"%s\"}]}}",
             raw_val);
    resp = dispatch_and_get(s, &h, 2, call_cmd);
    CHECK(resp != NULL && strstr(resp, "\"value\":true") != NULL, "T1 s_cn roundtrip exact");

    /* 1b. Supplementary plane U+1F600 -> valid 4-byte UTF-8 F0 9F 98 80 */
    resp = dispatch_and_get(
        s, &h, 3,
        "{\"id\":3,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"s_emoji\"}}");
    CHECK(resp != NULL && strstr(resp, "\xf0\x9f\x98\x80") != NULL,
          "T1 U+1F600 emitted as 4-byte UTF-8");
    CHECK(extract_json_field_str(resp, "value", raw_val, sizeof(raw_val)), "T1 extract s_emoji");
    snprintf(
        call_cmd, sizeof(call_cmd),
        "{\"id\":4,\"method\":\"Runtime.callFunctionOn\",\"params\":"
        "{\"functionDeclaration\":\"function(a){return checkEq('s_emoji',a) && a.codePointAt(0)===0x1F600;}\","
        "\"arguments\":[{\"value\":\"%s\"}]}}",
        raw_val);
    resp = dispatch_and_get(s, &h, 4, call_cmd);
    CHECK(resp != NULL && strstr(resp, "\"value\":true") != NULL, "T1 s_emoji roundtrip exact");

    /* 1c. Lone high surrogate \uD800 -> MUST be ASCII \ud800 (strictly legal UTF-8!) */
    resp = dispatch_and_get(
        s, &h, 5,
        "{\"id\":5,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"s_hi\"}}");
    CHECK(resp != NULL && strstr(resp, "\\ud800") != NULL,
          "T1 lone high surrogate escaped as \\ud800");
    CHECK(extract_json_field_str(resp, "value", raw_val, sizeof(raw_val)), "T1 extract s_hi");
    snprintf(
        call_cmd, sizeof(call_cmd),
        "{\"id\":6,\"method\":\"Runtime.callFunctionOn\",\"params\":"
        "{\"functionDeclaration\":\"function(a){return checkEq('s_hi',a) && a.charCodeAt(0)===0xD800;}\","
        "\"arguments\":[{\"value\":\"%s\"}]}}",
        raw_val);
    resp = dispatch_and_get(s, &h, 6, call_cmd);
    CHECK(resp != NULL && strstr(resp, "\"value\":true") != NULL, "T1 lone high roundtrip exact");

    /* 1d. Lone low surrogate \uDC00 -> MUST be ASCII \udc00 */
    resp = dispatch_and_get(
        s, &h, 7,
        "{\"id\":7,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"s_lo\"}}");
    CHECK(resp != NULL && strstr(resp, "\\udc00") != NULL,
          "T1 lone low surrogate escaped as \\udc00");
    CHECK(extract_json_field_str(resp, "value", raw_val, sizeof(raw_val)), "T1 extract s_lo");
    snprintf(
        call_cmd, sizeof(call_cmd),
        "{\"id\":8,\"method\":\"Runtime.callFunctionOn\",\"params\":"
        "{\"functionDeclaration\":\"function(a){return checkEq('s_lo',a) && a.charCodeAt(0)===0xDC00;}\","
        "\"arguments\":[{\"value\":\"%s\"}]}}",
        raw_val);
    resp = dispatch_and_get(s, &h, 8, call_cmd);
    CHECK(resp != NULL && strstr(resp, "\"value\":true") != NULL, "T1 lone low roundtrip exact");

    /* 1e. Mixed: lone high + Chinese + emoji pair + lone low -> lossless roundtrip */
    resp = dispatch_and_get(
        s, &h, 9,
        "{\"id\":9,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"s_mix\"}}");
    CHECK(resp != NULL && strstr(resp, "\\ud800\xe4\xb8\xad\xf0\x9f\x98\x80\\udc00") != NULL,
          "T1 mixed string valid UTF-8 + escaped lone surrogates");
    CHECK(extract_json_field_str(resp, "value", raw_val, sizeof(raw_val)), "T1 extract s_mix");
    snprintf(call_cmd, sizeof(call_cmd),
             "{\"id\":10,\"method\":\"Runtime.callFunctionOn\",\"params\":"
             "{\"functionDeclaration\":\"function(a){return checkEq('s_mix',a) && a.length===5;}\","
             "\"arguments\":[{\"value\":\"%s\"}]}}",
             raw_val);
    resp = dispatch_and_get(s, &h, 10, call_cmd);
    CHECK(resp != NULL && strstr(resp, "\"value\":true") != NULL, "T1 mixed roundtrip exact");

    CHECK(h.all_valid_utf8 == 1, "T1 every emitted CDP message is 100% legal UTF-8");

    QJS_CdpDestroy(s);
    harness_free(&h);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * Test 2: Stateful CDP Commands & Handle Group Lifecycle
 * ============================================================================ */

static void test_stateful_cdp_commands(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    MemHarness h;
    QJSCdpSession *s;
    const char *resp;
    char oid[64];
    int i;

    harness_init(&h);
    s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
    CHECK(QJS_CdpOnClientConnected(s) == 0, "T2 connect");
    CHECK(QJS_CdpInstallConsoleHooks(s, QJS_CDP_CONSOLE_DEFAULT) == 0, "T2 console hooks");

    /* 2a. Unknown method returns -32601; stateless probe returns {} */
    resp = dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"UnknownDomain.doStuff\"}");
    CHECK(resp != NULL && strstr(resp, "\"code\":-32601") != NULL, "T2 unknown method -32601");
    resp = dispatch_and_get(
        s, &h, 2,
        "{\"id\":2,\"method\":\"Runtime.setCustomObjectFormatterEnabled\",\"params\":{\"enabled\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T2 stateless probe {}");

    /* 2b. Debugger.setSkipAllPauses true/false changes subsequent pause behavior */
    (void)dispatch_and_get(s, &h, 3, "{\"id\":3,\"method\":\"Debugger.enable\"}");
    h.pause_hits = 0;
    {
        JSValue r = eval_ok(ctx, "function hitDbg() { debugger; return 7; } hitDbg();", "skip.js");
        JS_FreeValue(ctx, r);
    }
    CHECK(h.pause_hits == 1, "T2 baseline debugger; paused once");

    resp = dispatch_and_get(
        s, &h, 4, "{\"id\":4,\"method\":\"Debugger.setSkipAllPauses\",\"params\":{\"skip\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T2 setSkipAllPauses(true)");
    h.pause_hits = 0;
    {
        JSValue r = eval_ok(ctx, "hitDbg();", "skip2.js");
        JS_FreeValue(ctx, r);
    }
    CHECK(h.pause_hits == 0, "T2 setSkipAllPauses(true) suppressed pause");

    resp = dispatch_and_get(
        s, &h, 5,
        "{\"id\":5,\"method\":\"Debugger.setSkipAllPauses\",\"params\":{\"skip\":false}}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T2 setSkipAllPauses(false)");
    h.pause_hits = 0;
    {
        JSValue r = eval_ok(ctx, "hitDbg();", "skip3.js");
        JS_FreeValue(ctx, r);
    }
    CHECK(h.pause_hits == 1, "T2 setSkipAllPauses(false) resumed pausing");

    /* 2c. Debugger.setBreakpointsActive(false) suppresses breakpoints but keeps debugger; */
    {
        JSValue r =
            eval_ok(ctx, "function bpFn(x) {\n  let y = x + 1;\n  debugger;\n  return y;\n}\n",
                    "bp_active.js");
        JS_FreeValue(ctx, r);
    }
    resp = dispatch_and_get(
        s, &h, 6,
        "{\"id\":6,\"method\":\"Debugger.setBreakpointByUrl\",\"params\":{\"url\":\"bp_active.js\",\"lineNumber\":1}}");
    CHECK(resp != NULL && strstr(resp, "\"breakpointId\":\"bp:") != NULL, "T2 setBreakpointByUrl");
    h.pause_hits = 0;
    {
        JSValue r = eval_ok(ctx, "bpFn(10);", "bp_run1.js");
        JS_FreeValue(ctx, r);
    }
    CHECK(h.pause_hits == 2, "T2 bp + debugger; paused twice");

    (void)dispatch_and_get(
        s, &h, 7,
        "{\"id\":7,\"method\":\"Debugger.setBreakpointsActive\",\"params\":{\"active\":false}}");
    h.pause_hits = 0;
    {
        JSValue r = eval_ok(ctx, "bpFn(10);", "bp_run2.js");
        JS_FreeValue(ctx, r);
    }
    CHECK(h.pause_hits == 1, "T2 setBreakpointsActive(false) skipped bp but kept debugger;");
    (void)dispatch_and_get(
        s, &h, 8,
        "{\"id\":8,\"method\":\"Debugger.setBreakpointsActive\",\"params\":{\"active\":true}}");

    /* 2d. Runtime.discardConsoleEntries clears 256-ring + exceptions + "console" objectGroup */
    {
        /* Emit 300 logs (> 256 cap) + 1 object log + 1 unhandled rejection BEFORE Runtime.enable */
        JSValue r = eval_ok(ctx,
                            "for (let i = 0; i < 270; i++) console.log('m' + i);\n"
                            "console.log({ tag: 'consoleObj' });\n"
                            "Promise.reject(new Error('unhandled_exc'));\n",
                            "console_buf.js");
        JS_FreeValue(ctx, r);
        while (JS_IsJobPending(rt)) {
            JSContext *jctx = NULL;
            JS_ExecutePendingJob(rt, &jctx);
        }
    }
    harness_clear_msgs(&h);
    (void)dispatch_and_get(s, &h, 10, "{\"id\":10,\"method\":\"Runtime.enable\"}");
    {
        int log_cnt = harness_count_events(&h, "Runtime.consoleAPICalled");
        int exc_cnt = harness_count_events(&h, "Runtime.exceptionThrown");
        const char *last_log = harness_find_event(&h, "Runtime.consoleAPICalled");
        CHECK(log_cnt == 255 && exc_cnt == 1, "T2 256-entry ring replayed 255 logs + 1 exception");
        CHECK(last_log != NULL && extract_json_field_str(last_log, "objectId", oid, sizeof(oid)),
              "T2 extracted console group objectId");
    }
    /* Verify console objectId is live before discard. */
    {
        char cmd[256];
        snprintf(
            cmd, sizeof(cmd),
            "{\"id\":11,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
            oid);
        resp = dispatch_and_get(s, &h, 11, cmd);
        CHECK(resp != NULL && strstr(resp, "consoleObj") != NULL,
              "T2 console objectId valid before discard");
    }
    /* Call Runtime.discardConsoleEntries */
    resp = dispatch_and_get(s, &h, 12, "{\"id\":12,\"method\":\"Runtime.discardConsoleEntries\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T2 discardConsoleEntries ok");
    /* Console objectId MUST now be released! */
    {
        char cmd[256];
        snprintf(
            cmd, sizeof(cmd),
            "{\"id\":13,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
            oid);
        resp = dispatch_and_get(s, &h, 13, cmd);
        CHECK(resp != NULL && strstr(resp, "\"error\"") != NULL,
              "T2 console objectId invalidated by discardConsoleEntries");
    }
    /* Disable + re-enable Runtime -> 0 replayed logs & 0 exceptions! */
    (void)dispatch_and_get(s, &h, 14, "{\"id\":14,\"method\":\"Runtime.disable\"}");
    harness_clear_msgs(&h);
    (void)dispatch_and_get(s, &h, 15, "{\"id\":15,\"method\":\"Runtime.enable\"}");
    CHECK(harness_count_events(&h, "Runtime.consoleAPICalled") == 0 &&
              harness_count_events(&h, "Runtime.exceptionThrown") == 0,
          "T2 ring buffer empty after discardConsoleEntries");

    /* 2e. Runtime.releaseObject & Runtime.releaseObjectGroup long-session bounded handles */
    for (i = 0; i < 200; i++) {
        char cmd[256];
        resp = dispatch_and_get(
            s, &h, 100 + i * 2,
            "{\"id\":100,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"({a:1})\",\"objectGroup\":\"grpA\"}}");
        /* Check single release on first iteration */
        if (i == 0) {
            CHECK(resp != NULL && extract_json_field_str(resp, "objectId", oid, sizeof(oid)),
                  "T2 single objectId");
            snprintf(
                cmd, sizeof(cmd),
                "{\"id\":5000,\"method\":\"Runtime.releaseObject\",\"params\":{\"objectId\":\"%s\"}}",
                oid);
            (void)dispatch_and_get(s, &h, 5000, cmd);
            snprintf(
                cmd, sizeof(cmd),
                "{\"id\":5001,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
                oid);
            resp = dispatch_and_get(s, &h, 5001, cmd);
            CHECK(resp != NULL && strstr(resp, "\"error\"") != NULL,
                  "T2 releaseObject invalidated handle");
        }
        (void)QJS_CdpDispatch(
            s,
            "{\"id\":5002,\"method\":\"Runtime.releaseObjectGroup\",\"params\":{\"objectGroup\":\"grpA\"}}",
            strlen(
                "{\"id\":5002,\"method\":\"Runtime.releaseObjectGroup\",\"params\":{\"objectGroup\":\"grpA\"}}"));
        harness_clear_msgs(&h);
    }

    /* 2f. Runtime.runIfWaitingForDebugger (without initial breakpoints -> pauses line 1) */
    QJS_CdpSetBreakOnStart(s, 1);
    CHECK(QJS_CdpIsWaitingForDebugger(s) == 1, "T2 waiting_for_debugger set");
    resp = dispatch_and_get(s, &h, 6000,
                            "{\"id\":6000,\"method\":\"Runtime.runIfWaitingForDebugger\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T2 runIfWaitingForDebugger ok");
    CHECK(QJS_CdpIsWaitingForDebugger(s) == 0, "T2 waiting_for_debugger cleared");
    h.pause_hits = 0;
    {
        JSValue r = eval_ok(ctx, "var firstLine = 123;\nfirstLine + 1;\n", "entry.js");
        JS_FreeValue(ctx, r);
    }
    CHECK(h.pause_hits == 1,
          "T2 break-on-start paused at first statement after runIfWaitingForDebugger");

    CHECK(h.all_valid_utf8 == 1, "T2 all emitted JSON valid UTF-8");

    QJS_CdpDestroy(s);
    harness_free(&h);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * Test 3: RemoteObject & Runtime.getProperties (Proxy/Promise/Map/Set/byValue)
 * ============================================================================ */

static void test_remote_objects_and_get_properties(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    MemHarness h;
    QJSCdpSession *s;
    const char *resp;
    char oid[64];
    char cmd[256];

    harness_init(&h);
    s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
    CHECK(QJS_CdpOnClientConnected(s) == 0, "T3 connect");

    {
        const char *setup =
            "globalThis.trapHits = 0;\n"
            "globalThis.sideEffects = 0;\n"
            "const handler = {\n"
            "  get() { trapHits++; return 1; },\n"
            "  has() { trapHits++; return true; },\n"
            "  ownKeys() { trapHits++; return ['k']; },\n"
            "  getOwnPropertyDescriptor() { trapHits++; return undefined; },\n"
            "  getPrototypeOf() { trapHits++; return null; }\n"
            "};\n"
            "globalThis.myProxy = new Proxy({ secret: 99 }, handler);\n"
            "globalThis.rev = Proxy.revocable({ a: 1 }, handler);\n"
            "rev.revoke();\n"
            "globalThis.revokedProxy = rev.proxy;\n"
            "globalThis.pPending = new Promise(() => {});\n"
            "globalThis.pFulfilled = Promise.resolve(42);\n"
            "globalThis.pRejected = Promise.reject('err_reason');\n"
            "pRejected.catch(() => {});\n"
            "globalThis.myMap = new Map([['k1', 10], ['del', 0], ['k2', 20]]);\n"
            "myMap.delete('del');\n"
            "globalThis.mySet = new Set(['s1', 'del', 's2']);\n"
            "mySet.delete('del');\n"
            "/* Poison Map/Set iterators and size getter to prove zero JS side effects */\n"
            "Map.prototype[Symbol.iterator] = function() { sideEffects++; throw new Error('map iter'); };\n"
            "Object.defineProperty(Map.prototype, 'size', { get() { sideEffects++; throw new Error('map size'); } });\n"
            "Set.prototype[Symbol.iterator] = function() { sideEffects++; throw new Error('set iter'); };\n"
            "globalThis.withGetter = { ok: 7, get boom() { sideEffects++; throw new Error('boom'); } };\n"
            "globalThis.circ = { a: 1 }; circ.self = circ;\n";
        JSValue r = eval_ok(ctx, setup, "t3.js");
        JS_FreeValue(ctx, r);
        while (JS_IsJobPending(rt)) {
            JSContext *jctx = NULL;
            JS_ExecutePendingJob(rt, &jctx);
        }
    }

    /* 3a. Special numbers, BigInt, Symbol */
    resp = dispatch_and_get(
        s, &h, 1, "{\"id\":1,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"NaN\"}}");
    CHECK(resp != NULL && strstr(resp, "\"unserializableValue\":\"NaN\"") != NULL, "T3 NaN");
    resp = dispatch_and_get(
        s, &h, 2, "{\"id\":2,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"-0\"}}");
    CHECK(resp != NULL && strstr(resp, "\"unserializableValue\":\"-0\"") != NULL, "T3 -0");
    resp = dispatch_and_get(
        s, &h, 3,
        "{\"id\":3,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"9007199254740993n\"}}");
    CHECK(resp != NULL && strstr(resp, "\"unserializableValue\":\"9007199254740993n\"") != NULL,
          "T3 BigInt");

    /* 3b. Proxy inspection -> ZERO trap invocations! */
    resp = dispatch_and_get(
        s, &h, 10,
        "{\"id\":10,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"myProxy\",\"generatePreview\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"subtype\":\"proxy\"") != NULL, "T3 Proxy subtype");
    CHECK(extract_json_field_str(resp, "objectId", oid, sizeof(oid)), "T3 Proxy objectId");
    snprintf(cmd, sizeof(cmd),
             "{\"id\":11,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
             oid);
    resp = dispatch_and_get(s, &h, 11, cmd);
    CHECK(resp != NULL && strstr(resp, "[[Handler]]") != NULL &&
              strstr(resp, "[[Target]]") != NULL && strstr(resp, "[[IsRevoked]]") != NULL,
          "T3 Proxy internalProperties");

    /* Revoked Proxy -> [[IsRevoked]]: true, zero trap invocations, zero thrown exception */
    resp = dispatch_and_get(
        s, &h, 12,
        "{\"id\":12,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"revokedProxy\"}}");
    CHECK(resp != NULL && extract_json_field_str(resp, "objectId", oid, sizeof(oid)),
          "T3 revokedProxy oid");
    snprintf(cmd, sizeof(cmd),
             "{\"id\":13,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
             oid);
    resp = dispatch_and_get(s, &h, 13, cmd);
    CHECK(resp != NULL &&
              strstr(resp, "\"[[IsRevoked]]\",\"value\":{\"type\":\"boolean\",\"value\":true}") !=
                  NULL,
          "T3 revokedProxy [[IsRevoked]] true");

    /* 3c. Promise inspection (pending guard + fulfilled + rejected) */
    resp = dispatch_and_get(
        s, &h, 20,
        "{\"id\":20,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"pPending\",\"generatePreview\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"subtype\":\"promise\"") != NULL &&
              strstr(resp, "\"pending\"") != NULL,
          "T3 pending Promise preview");
    CHECK(extract_json_field_str(resp, "objectId", oid, sizeof(oid)), "T3 pPending oid");
    snprintf(cmd, sizeof(cmd),
             "{\"id\":21,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
             oid);
    resp = dispatch_and_get(s, &h, 21, cmd);
    CHECK(resp != NULL && strstr(resp, "\"[[PromiseState]]\"") != NULL &&
              strstr(resp, "\"pending\"") != NULL && strstr(resp, "\"[[PromiseResult]]\"") != NULL,
          "T3 pending Promise getProperties safe");

    resp = dispatch_and_get(
        s, &h, 22,
        "{\"id\":22,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"pFulfilled\"}}");
    CHECK(resp != NULL && extract_json_field_str(resp, "objectId", oid, sizeof(oid)),
          "T3 pFulfilled oid");
    snprintf(cmd, sizeof(cmd),
             "{\"id\":23,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
             oid);
    resp = dispatch_and_get(s, &h, 23, cmd);
    CHECK(resp != NULL && strstr(resp, "\"fulfilled\"") != NULL &&
              strstr(resp, "\"value\":42") != NULL,
          "T3 fulfilled Promise state + result 42");

    resp = dispatch_and_get(
        s, &h, 24,
        "{\"id\":24,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"pRejected\"}}");
    CHECK(resp != NULL && extract_json_field_str(resp, "objectId", oid, sizeof(oid)),
          "T3 pRejected oid");
    snprintf(cmd, sizeof(cmd),
             "{\"id\":25,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
             oid);
    resp = dispatch_and_get(s, &h, 25, cmd);
    CHECK(resp != NULL && strstr(resp, "\"rejected\"") != NULL &&
              strstr(resp, "err_reason") != NULL,
          "T3 rejected Promise state + result");

    /* 3d. Map & Set read-only [[Entries]] (zero side effects even with poisoned prototypes!) */
    resp = dispatch_and_get(
        s, &h, 30,
        "{\"id\":30,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"myMap\",\"generatePreview\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"Map(2)\"") != NULL && strstr(resp, "\"k1\"") != NULL &&
              strstr(resp, "\"k2\"") != NULL && strstr(resp, "\"del\"") == NULL,
          "T3 Map(2) preview skipped deleted record");
    CHECK(extract_json_field_str(resp, "objectId", oid, sizeof(oid)), "T3 myMap oid");
    snprintf(
        cmd, sizeof(cmd),
        "{\"id\":31,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\",\"ownProperties\":true}}",
        oid);
    resp = dispatch_and_get(s, &h, 31, cmd);
    CHECK(resp != NULL && strstr(resp, "\"[[Entries]]\"") != NULL &&
              strstr(resp, "\"Array(2)\"") != NULL,
          "T3 Map [[Entries]] present");

    resp = dispatch_and_get(
        s, &h, 32,
        "{\"id\":32,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"mySet\",\"generatePreview\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"Set(2)\"") != NULL && strstr(resp, "\"s1\"") != NULL &&
              strstr(resp, "\"s2\"") != NULL && strstr(resp, "\"del\"") == NULL,
          "T3 Set(2) preview skipped deleted record");
    CHECK(extract_json_field_str(resp, "objectId", oid, sizeof(oid)), "T3 mySet oid");
    snprintf(
        cmd, sizeof(cmd),
        "{\"id\":33,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\",\"ownProperties\":true}}",
        oid);
    resp = dispatch_and_get(s, &h, 33, cmd);
    CHECK(resp != NULL && strstr(resp, "\"[[Entries]]\"") != NULL &&
              strstr(resp, "\"Array(2)\"") != NULL,
          "T3 Set [[Entries]] present");

    /* 3e. Throwing getter never invoked during getProperties */
    resp = dispatch_and_get(
        s, &h, 34,
        "{\"id\":34,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"withGetter\"}}");
    CHECK(resp != NULL && extract_json_field_str(resp, "objectId", oid, sizeof(oid)),
          "T3 withGetter oid");
    snprintf(
        cmd, sizeof(cmd),
        "{\"id\":35,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\",\"ownProperties\":true}}",
        oid);
    resp = dispatch_and_get(s, &h, 35, cmd);
    CHECK(resp != NULL && strstr(resp, "\"name\":\"boom\",\"get\"") != NULL &&
              strstr(resp, "\"name\":\"ok\",\"value\":{\"type\":\"number\",\"value\":7") != NULL,
          "T3 getter returned as accessor without invoking");

    /* Verify ZERO trap hits and ZERO side effects across all inspections! */
    resp = dispatch_and_get(
        s, &h, 36,
        "{\"id\":36,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"trapHits === 0 && sideEffects === 0\"}}");
    CHECK(resp != NULL && strstr(resp, "\"value\":true") != NULL,
          "T3 ZERO Proxy traps and ZERO Map/Set/getter side effects");

    /* 3f. returnByValue: true (valid object + circular error) */
    resp = dispatch_and_get(
        s, &h, 40,
        "{\"id\":40,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"({x:1,arr:[2,3]})\",\"returnByValue\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"value\":{\"x\":1,\"arr\":[2,3]}") != NULL,
          "T3 returnByValue nested object/array");
    resp = dispatch_and_get(
        s, &h, 41,
        "{\"id\":41,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"circ\",\"returnByValue\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"error\"") != NULL,
          "T3 returnByValue rejects circular object cleanly");

    /* 3g. Runtime.callFunctionOn with exceptionDetails */
    resp = dispatch_and_get(
        s, &h, 42,
        "{\"id\":42,\"method\":\"Runtime.callFunctionOn\",\"params\":{\"functionDeclaration\":\"function(){ throw new TypeError('cf_fail'); }\"}}");
    CHECK(resp != NULL && strstr(resp, "\"exceptionDetails\"") != NULL &&
              strstr(resp, "cf_fail") != NULL,
          "T3 callFunctionOn exceptionDetails");

    QJS_CdpDestroy(s);
    harness_free(&h);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * Test 4: Chained Promise Async Call Stack (Preserving Host JS_SetPromiseHook)
 * ============================================================================ */

static void test_host_promise_hook(JSContext *ctx, JSPromiseHookType type, JSValueConst promise,
                                   JSValueConst parent, void *opaque)
{
    int *counter = (int *)opaque;
    (void)ctx;
    (void)type;
    (void)promise;
    (void)parent;
    (*counter)++;
}

static void test_chained_promise_async_stack(const char *depth_method)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    MemHarness h;
    QJSCdpSession *s;
    int host_hook_calls = 0;
    int host_hook_after_detach = 0;
    const char *paused_ev;
    char command[128];

    /* Install host's own promise hook BEFORE debugger attaches! */
    JS_SetPromiseHook(rt, test_host_promise_hook, &host_hook_calls);

    harness_init(&h);
    s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
    CHECK(QJS_CdpOnClientConnected(s) == 0, "T4 connect");
    (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Debugger.enable\"}");
    snprintf(command, sizeof(command), "{\"id\":2,\"method\":\"%s\",\"params\":{\"maxDepth\":8}}",
             depth_method);
    (void)dispatch_and_get(s, &h, 2, command);

    {
        const char *code = "function createChain() {\n"
                           "  return Promise.resolve(10).then(function stepOne(v) {\n"
                           "    return v + 5;\n"
                           "  }).then(function stepTwo(v) {\n"
                           "    debugger;\n"
                           "    return v * 2;\n"
                           "  });\n"
                           "}\n"
                           "createChain();\n";
        JSValue r = eval_ok(ctx, code, "async_chain.js");
        JS_FreeValue(ctx, r);
        while (JS_IsJobPending(rt)) {
            JSContext *jctx = NULL;
            JS_ExecutePendingJob(rt, &jctx);
        }
    }

    CHECK(host_hook_calls > 0, "T4 host JS_SetPromiseHook still invoked while async stack enabled");
    paused_ev = harness_find_event(&h, "Debugger.paused");
    CHECK(paused_ev != NULL && strstr(paused_ev, "\"stepTwo\"") != NULL,
          "T4 paused inside stepTwo");
    CHECK(paused_ev != NULL && strstr(paused_ev, "\"asyncStackTrace\"") != NULL &&
              strstr(paused_ev, "\"createChain\"") != NULL,
          "T4 asyncStackTrace captured creator frame createChain");

    /* Replace host promise hook WHILE chained, then detach -> new host hook MUST survive! */
    JS_SetPromiseHook(rt, test_host_promise_hook, &host_hook_after_detach);
    QJS_CdpOnClientDisconnected(s);
    CHECK(QJS_DebugIsAttached(rt) == 0, "T4 detached cleanly");

    {
        JSValue r = eval_ok(ctx, "Promise.resolve(1).then(x => x + 1);", "after_detach.js");
        JS_FreeValue(ctx, r);
        while (JS_IsJobPending(rt)) {
            JSContext *jctx = NULL;
            JS_ExecutePendingJob(rt, &jctx);
        }
    }
    CHECK(host_hook_after_detach > 0,
          "T4 host JS_SetPromiseHook updated during session survived detach");

    QJS_CdpDestroy(s);
    harness_free(&h);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * Test 5: Console Hooks (Idempotency / Host Pass-Through / Post-Destroy Safety)
 *         & Paused Frame Watch + setVariableValue
 * ============================================================================ */

static void t5_pause_hook(QJSCdpSession *s, MemHarness *h)
{
    const char *paused_ev = harness_find_event(h, "Debugger.paused");
    char cf_id[64];
    char cmd[256];
    const char *resp;

    CHECK(paused_ev != NULL &&
              extract_json_field_str(paused_ev, "callFrameId", cf_id, sizeof(cf_id)),
          "T5 extracted callFrameId");

    /* Evaluate expression on paused frame (with Watch throwing B while paused on A!). */
    snprintf(
        cmd, sizeof(cmd),
        "{\"id\":501,\"method\":\"Debugger.evaluateOnCallFrame\","
        "\"params\":{\"callFrameId\":\"%s\",\"expression\":\"localX = 42; throw new Error('watchB');\"}}",
        cf_id);
    resp = dispatch_and_get(s, h, 501, cmd);
    CHECK(resp != NULL && strstr(resp, "watchB") != NULL &&
              strstr(resp, "\"exceptionDetails\"") != NULL,
          "T5 Watch returned exceptionDetails B");

    /* setVariableValue updates let binding & rejects const binding. */
    snprintf(
        cmd, sizeof(cmd),
        "{\"id\":502,\"method\":\"Debugger.setVariableValue\","
        "\"params\":{\"callFrameId\":\"%s\",\"scopeNumber\":0,\"variableName\":\"localX\",\"newValue\":{\"value\":77}}}",
        cf_id);
    resp = dispatch_and_get(s, h, 502, cmd);
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T5 setVariableValue ok");

    snprintf(
        cmd, sizeof(cmd),
        "{\"id\":503,\"method\":\"Debugger.setVariableValue\","
        "\"params\":{\"callFrameId\":\"%s\",\"scopeNumber\":0,\"variableName\":\"constC\",\"newValue\":{\"value\":99}}}",
        cf_id);
    resp = dispatch_and_get(s, h, 503, cmd);
    CHECK(resp != NULL && strstr(resp, "\"error\"") != NULL, "T5 setVariableValue rejects const");

    (void)dispatch_and_get(s, h, 504, "{\"id\":504,\"method\":\"Debugger.resume\"}");
}

static void test_console_hooks_and_watch_isolation(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    MemHarness h;
    QJSCdpSession *s;
    const char *ev;

    /* Host sets up its own console.log BEFORE debugger installs hooks. */
    {
        JSValue r = eval_ok(ctx,
                            "globalThis.hostLogs = [];\n"
                            "globalThis.console = { log(...a) { hostLogs.push(a.join(',')); } };\n",
                            "host_console.js");
        JS_FreeValue(ctx, r);
    }

    harness_init(&h);
    s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
    CHECK(QJS_CdpOnClientConnected(s) == 0, "T5 connect");
    /* Call InstallConsoleHooks TWICE to verify idempotency! */
    CHECK(QJS_CdpInstallConsoleHooks(s, QJS_CDP_CONSOLE_DEFAULT) == 0, "T5 install console 1");
    CHECK(QJS_CdpInstallConsoleHooks(s, QJS_CDP_CONSOLE_DEFAULT) == 0, "T5 install console 2");
    (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");
    (void)dispatch_and_get(s, &h, 2, "{\"id\":2,\"method\":\"Debugger.enable\"}");

    harness_clear_msgs(&h);
    {
        JSValue r = eval_ok(ctx, "function callerFn() { console.log('hi', 123); } callerFn();",
                            "console_caller.js");
        JS_FreeValue(ctx, r);
    }
    CHECK(harness_count_events(&h, "Runtime.consoleAPICalled") == 1,
          "T5 console hooks idempotent (1 event, not 2)");
    ev = harness_find_event(&h, "Runtime.consoleAPICalled");
    CHECK(ev != NULL && strstr(ev, "\"callerFn\"") != NULL,
          "T5 consoleAPICalled stackTrace points directly to callerFn");
    {
        JSValue r = eval_ok(ctx, "hostLogs.length === 1 && hostLogs[0] === 'hi,123'", "chk_log.js");
        CHECK(JS_ToBool(ctx, r) == 1, "T5 host original console.log still received arguments");
        JS_FreeValue(ctx, r);
    }

    /* Paused on exception A -> Watch mutates & throws B -> A still propagates with mutated var! */
    (void)dispatch_and_get(
        s, &h, 3,
        "{\"id\":3,\"method\":\"Debugger.setPauseOnExceptions\",\"params\":{\"state\":\"all\"}}");
    h.on_pause_hook = t5_pause_hook;
    {
        const char *code = "globalThis.observedX = 0;\n"
                           "globalThis.caughtMsg = '';\n"
                           "function throwA() {\n"
                           "  let localX = 5;\n"
                           "  const constC = 1;\n"
                           "  try {\n"
                           "    throw new Error('progA');\n"
                           "  } finally {\n"
                           "    observedX = localX;\n"
                           "  }\n"
                           "}\n"
                           "try { throwA(); } catch (e) { caughtMsg = e.message; }\n"
                           "observedX === 77 && caughtMsg === 'progA';\n";
        JSValue r = eval_ok(ctx, code, "watch_iso.js");
        CHECK(JS_ToBool(ctx, r) == 1,
              "T5 program exception A preserved and setVariableValue persisted");
        JS_FreeValue(ctx, r);
    }

    /* Destroy session BEFORE context -> calling console.log must remain safe & call host! */
    QJS_CdpDestroy(s);
    harness_free(&h);
    {
        JSValue r = eval_ok(ctx, "console.log('after_destroy'); hostLogs.length === 2;",
                            "after_destroy.js");
        CHECK(JS_ToBool(ctx, r) == 1, "T5 console.log safe after QJS_CdpDestroy");
        JS_FreeValue(ctx, r);
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

/* ============================================================================
 * Test 5B: M2 External Audit Protocol Regressions (P0-01, P1-02..05, P2-01)
 * ============================================================================ */

static int count_substr(const char *hay, const char *needle)
{
    int cnt = 0;
    size_t nlen;
    const char *p = hay;
    if (!hay || !needle || !needle[0])
        return 0;
    nlen = strlen(needle);
    while ((p = strstr(p, needle)) != NULL) {
        cnt++;
        p += nlen;
    }
    return cnt;
}

static int extract_json_u64_field(const char *json, const char *key, uint64_t *out)
{
    char needle[96];
    const char *p;
    uint64_t v = 0;
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    p = strstr(json, needle);
    if (!p)
        return 0;
    p += strlen(needle);
    if (*p < '0' || *p > '9')
        return 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10u + (uint64_t)(*p - '0');
        p++;
    }
    *out = v;
    return 1;
}

static void test_audit_m2_protocol_regressions(void)
{
    /* --- A. P0-01: setBreakpointByUrl (>32 matches) & getPossibleBreakpoints (>256 locs) --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;
        char bpid[64];
        char cmd[512];
        int i;

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T5B-P0 connect");
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Debugger.enable\"}");

        for (i = 0; i < 40; i++) {
            char fname[64];
            char src[128];
            JSValue r;
            snprintf(fname, sizeof(fname), "batch_%02d.js", i);
            snprintf(src, sizeof(src), "globalThis.fn_%02d = function() { return %d; };\n", i, i);
            r = eval_ok(ctx, src, fname);
            JS_FreeValue(ctx, r);
        }

        harness_clear_msgs(&h);
        resp = dispatch_and_get(s, &h, 2,
                                "{\"id\":2,\"method\":\"Debugger.setBreakpointByUrl\","
                                "\"params\":{\"lineNumber\":0,\"urlRegex\":\"batch_.*\\\\.js\"}}");
        CHECK(resp != NULL && count_substr(resp, "\"scriptId\":\"") == 40,
              "T5B-P0 setBreakpointByUrl returns all 40 locations without OOB");
        CHECK(resp != NULL && extract_json_field_str(resp, "breakpointId", bpid, sizeof(bpid)),
              "T5B-P0 extracted breakpointId");

        /* Single registration check: hit once, remove once, hit 0 times after removal. */
        h.pause_hits = 0;
        {
            JSValue r = eval_ok(ctx, "fn_39();", "call_batch39.js");
            CHECK(JS_VALUE_GET_INT(r) == 39, "T5B-P0 fn_39 returned 39");
            JS_FreeValue(ctx, r);
        }
        CHECK(h.pause_hits == 1, "T5B-P0 breakpoint paused exactly once on fn_39");

        snprintf(cmd, sizeof(cmd),
                 "{\"id\":3,\"method\":\"Debugger.removeBreakpoint\","
                 "\"params\":{\"breakpointId\":\"%s\"}}",
                 bpid);
        resp = dispatch_and_get(s, &h, 3, cmd);
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL,
              "T5B-P0 removeBreakpoint succeeded");
        h.pause_hits = 0;
        {
            JSValue r = eval_ok(ctx, "fn_39();", "call_batch39_again.js");
            JS_FreeValue(ctx, r);
        }
        CHECK(h.pause_hits == 0,
              "T5B-P0 no duplicate breakpoint remained after single removeBreakpoint");

        /* getPossibleBreakpoints > 256 locations in a single script. */
        {
            const int n_lines = 300;
            size_t cap = (size_t)n_lines * 24u + 128u;
            char *big = (char *)malloc(cap);
            size_t pos = 0;
            char sid[32];
            const char *ev;
            JSValue r;
            pos += (size_t)snprintf(big + pos, cap - pos,
                                    "globalThis.manyFn = function() {\nlet acc = 0;\n");
            for (i = 0; i < n_lines; i++)
                pos += (size_t)snprintf(big + pos, cap - pos, "acc += %d;\n", i);
            pos += (size_t)snprintf(big + pos, cap - pos, "return acc;\n};\n");
            harness_clear_msgs(&h);
            r = eval_ok(ctx, big, "many_stmts.js");
            JS_FreeValue(ctx, r);
            free(big);

            ev = harness_find_event(&h, "Debugger.scriptParsed");
            CHECK(ev != NULL && extract_json_field_str(ev, "scriptId", sid, sizeof(sid)),
                  "T5B-P0 scriptParsed emitted for many_stmts.js");
            snprintf(cmd, sizeof(cmd),
                     "{\"id\":4,\"method\":\"Debugger.getPossibleBreakpoints\","
                     "\"params\":{\"start\":{\"scriptId\":\"%s\",\"lineNumber\":0}}}",
                     sid);
            resp = dispatch_and_get(s, &h, 4, cmd);
            CHECK(resp != NULL && count_substr(resp, "\"scriptId\":\"") >= 300,
                  "T5B-P0 getPossibleBreakpoints returned >=300 valid locations without OOB");
        }

        CHECK(h.all_valid_utf8 == 1, "T5B-P0 all messages valid UTF-8");
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* --- B. P1-02: Debugger.enable / Debugger.disable pause gating (0, 1, 0, 1) --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T5B-P102 connect");
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");

        /* Phase 1: Runtime enabled, Debugger NOT enabled -> 0 pauses! */
        harness_clear_msgs(&h);
        h.pause_hits = 0;
        resp = dispatch_and_get(
            s, &h, 2,
            "{\"id\":2,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"debugger; 41\"}}");
        CHECK(resp != NULL && strstr(resp, "\"value\":41") != NULL, "T5B-P102 phase 1 returned 41");
        CHECK(h.pause_hits == 0 && harness_count_events(&h, "Debugger.paused") == 0,
              "T5B-P102 phase 1 (Debugger disabled) emitted 0 paused events");

        /* Phase 2: Debugger.enable -> 1 pause! */
        (void)dispatch_and_get(s, &h, 3, "{\"id\":3,\"method\":\"Debugger.enable\"}");
        harness_clear_msgs(&h);
        h.pause_hits = 0;
        resp = dispatch_and_get(
            s, &h, 4,
            "{\"id\":4,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"debugger; 41\"}}");
        CHECK(resp != NULL && strstr(resp, "\"value\":41") != NULL, "T5B-P102 phase 2 returned 41");
        CHECK(h.pause_hits == 1 && harness_count_events(&h, "Debugger.paused") == 1,
              "T5B-P102 phase 2 (Debugger enabled) paused once");

        /* Phase 3: Debugger.disable -> 0 pauses! */
        (void)dispatch_and_get(s, &h, 5, "{\"id\":5,\"method\":\"Debugger.disable\"}");
        harness_clear_msgs(&h);
        h.pause_hits = 0;
        resp = dispatch_and_get(
            s, &h, 6,
            "{\"id\":6,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"debugger; 41\"}}");
        CHECK(resp != NULL && strstr(resp, "\"value\":41") != NULL, "T5B-P102 phase 3 returned 41");
        CHECK(h.pause_hits == 0 && harness_count_events(&h, "Debugger.paused") == 0,
              "T5B-P102 phase 3 (Debugger disabled again) emitted 0 paused events");

        /* Phase 4: Re-enable Debugger -> 1 pause again! */
        (void)dispatch_and_get(s, &h, 7, "{\"id\":7,\"method\":\"Debugger.enable\"}");
        harness_clear_msgs(&h);
        h.pause_hits = 0;
        resp = dispatch_and_get(
            s, &h, 8,
            "{\"id\":8,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"debugger; 41\"}}");
        CHECK(resp != NULL && strstr(resp, "\"value\":41") != NULL, "T5B-P102 phase 4 returned 41");
        CHECK(h.pause_hits == 1 && harness_count_events(&h, "Debugger.paused") == 1,
              "T5B-P102 phase 4 (Debugger re-enabled) paused once");

        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* --- C. P1-03 + P2-01: Multi-context enumeration/routing/destroy & compileScript/runScript --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx1 = JS_NewContext(rt);
        JSContext *ctx2 = JS_NewContext(rt);
        JSContext *ctx3 = NULL;
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;
        uint64_t ids[4] = {0, 0, 0, 0};
        uint64_t id_main = 0, id_other = 0, id_third = 0;
        int found_cnt = 0;
        size_t i;
        char cmd[512];
        char sid1[64], sid2[64];

        {
            JSValue r1 = eval_ok(ctx1, "globalThis.TAG = 'main';", "ctx1.js");
            JSValue r2 = eval_ok(ctx2, "globalThis.TAG = 'other';", "ctx2.js");
            JS_FreeValue(ctx1, r1);
            JS_FreeValue(ctx2, r2);
        }

        harness_init(&h);
        s = QJS_CdpCreate(ctx1, harness_send_cb, harness_pump_cb, &h);
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T5B-P103 connect");
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");

        CHECK(harness_count_events(&h, "Runtime.executionContextCreated") == 2,
              "T5B-P103 Runtime.enable reported 2 live execution contexts");
        for (i = 0; i < h.count && found_cnt < 2; i++) {
            if (strstr(h.msgs[i].json, "\"method\":\"Runtime.executionContextCreated\"") != NULL) {
                uint64_t cid = 0;
                if (extract_json_u64_field(h.msgs[i].json, "id", &cid))
                    ids[found_cnt++] = cid;
            }
        }
        CHECK(found_cnt == 2 && ids[0] > 0 && ids[1] > 0 && ids[0] != ids[1],
              "T5B-P103 two distinct positive execution context IDs assigned");
        id_main = ids[0];
        id_other = ids[1];

        /* Default context evaluates in ctx1 ('main'). */
        resp = dispatch_and_get(
            s, &h, 2,
            "{\"id\":2,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"TAG\"}}");
        CHECK(resp != NULL && strstr(resp, "\"value\":\"main\"") != NULL,
              "T5B-P103 default evaluate hits main context");

        /* Explicit contextId routes to ctx2 ('other'). */
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":3,\"method\":\"Runtime.evaluate\","
                 "\"params\":{\"expression\":\"TAG\",\"contextId\":%" PRIu64 "}}",
                 id_other);
        resp = dispatch_and_get(s, &h, 3, cmd);
        CHECK(resp != NULL && strstr(resp, "\"value\":\"other\"") != NULL,
              "T5B-P103 explicit contextId routes to secondary context");

        /* Unknown contextId returns JSON-RPC error instead of falling back to main! */
        resp = dispatch_and_get(s, &h, 4,
                                "{\"id\":4,\"method\":\"Runtime.evaluate\","
                                "\"params\":{\"expression\":\"TAG\",\"contextId\":999999}}");
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL &&
                  strstr(resp, "\"main\"") == NULL,
              "T5B-P103 unknown contextId returns JSON-RPC error");

        /* P2-01: compileScript(persistScript:false) returns {}; persistScript:true + runScript */
        resp = dispatch_and_get(
            s, &h, 5,
            "{\"id\":5,\"method\":\"Runtime.compileScript\","
            "\"params\":{\"expression\":\"6 * 7\",\"sourceURL\":\"nop.js\",\"persistScript\":false}}");
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL,
              "T5B-P201 compileScript(persistScript:false) returns empty result");

        resp = dispatch_and_get(
            s, &h, 6,
            "{\"id\":6,\"method\":\"Runtime.compileScript\","
            "\"params\":{\"expression\":\"6 * 7\",\"sourceURL\":\"calc.js\",\"persistScript\":true}}");
        CHECK(resp != NULL && extract_json_field_str(resp, "scriptId", sid1, sizeof(sid1)) &&
                  sid1[0] != '\0',
              "T5B-P201 compileScript(persistScript:true) returns scriptId");

        /* Compile a second persisted script to prove consuming sid1 keeps un-run scripts alive. */
        {
            char sid_keep[64];
            resp = dispatch_and_get(
                s, &h, 60,
                "{\"id\":60,\"method\":\"Runtime.compileScript\","
                "\"params\":{\"expression\":\"100 + 23\",\"sourceURL\":\"keep.js\",\"persistScript\":true}}");
            CHECK(resp != NULL &&
                      extract_json_field_str(resp, "scriptId", sid_keep, sizeof(sid_keep)) &&
                      sid_keep[0] != '\0',
                  "T5B-P201 compile second persisted script");

            /* First run succeeds and consumes sid1. */
            snprintf(cmd, sizeof(cmd),
                     "{\"id\":7,\"method\":\"Runtime.runScript\",\"params\":{\"scriptId\":\"%s\"}}",
                     sid1);
            resp = dispatch_and_get(s, &h, 7, cmd);
            CHECK(resp != NULL && strstr(resp, "\"value\":42") != NULL,
                  "T5B-P201 runScript executes compiled script -> 42");

            /* Second run on the same scriptId MUST fail with -32000 (one-shot consume). */
            snprintf(cmd, sizeof(cmd),
                     "{\"id\":8,\"method\":\"Runtime.runScript\",\"params\":{\"scriptId\":\"%s\"}}",
                     sid1);
            resp = dispatch_and_get(s, &h, 8, cmd);
            CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
                  "T5B-P201 second runScript on consumed scriptId returns error");

            /* Invalid executionContextId MUST fail WITHOUT consuming sid_keep. */
            snprintf(cmd, sizeof(cmd),
                     "{\"id\":61,\"method\":\"Runtime.runScript\","
                     "\"params\":{\"scriptId\":\"%s\",\"executionContextId\":999999}}",
                     sid_keep);
            resp = dispatch_and_get(s, &h, 61, cmd);
            CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
                  "T5B-P201 runScript with unknown executionContextId returns error");

            /* Un-run script sid_keep still executes cleanly! */
            snprintf(
                cmd, sizeof(cmd),
                "{\"id\":62,\"method\":\"Runtime.runScript\",\"params\":{\"scriptId\":\"%s\"}}",
                sid_keep);
            resp = dispatch_and_get(s, &h, 62, cmd);
            CHECK(resp != NULL && strstr(resp, "\"value\":123") != NULL,
                  "T5B-P201 un-run persisted script stays valid and returns 123");
        }

        /* Dynamically creating ctx3 emits executionContextCreated; freeing emits Destroyed. */
        harness_clear_msgs(&h);
        ctx3 = JS_NewContext(rt);
        {
            JSValue r3 = eval_ok(ctx3, "globalThis.TAG = 'third';", "ctx3.js");
            JS_FreeValue(ctx3, r3);
        }
        {
            const char *ev = harness_find_event(&h, "Runtime.executionContextCreated");
            CHECK(ev != NULL && extract_json_u64_field(ev, "id", &id_third) &&
                      id_third != id_main && id_third != id_other,
                  "T5B-P103 live JS_NewContext emits executionContextCreated");
        }
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":11,\"method\":\"Runtime.evaluate\","
                 "\"params\":{\"expression\":\"TAG\",\"contextId\":%" PRIu64 "}}",
                 id_third);
        resp = dispatch_and_get(s, &h, 11, cmd);
        CHECK(resp != NULL && strstr(resp, "\"value\":\"third\"") != NULL,
              "T5B-P103 dynamically created context evaluates cleanly");

        harness_clear_msgs(&h);
        JS_FreeContext(ctx3);
        ctx3 = NULL;
        JS_RunGC(rt);
        {
            const char *ev = harness_find_event(&h, "Runtime.executionContextDestroyed");
            uint64_t dead_id = 0;
            CHECK(ev != NULL && extract_json_u64_field(ev, "executionContextId", &dead_id) &&
                      dead_id == id_third,
                  "T5B-P103 destroying ctx3 emits executionContextDestroyed with matching ID");
        }
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":12,\"method\":\"Runtime.evaluate\","
                 "\"params\":{\"expression\":\"TAG\",\"contextId\":%" PRIu64 "}}",
                 id_third);
        resp = dispatch_and_get(s, &h, 12, cmd);
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
              "T5B-P103 evaluating destroyed contextId returns error");

        /* Destroying unpinned ctx2 emits executionContextDestroyed while ctx1 stays usable. */
        harness_clear_msgs(&h);
        JS_FreeContext(ctx2);
        ctx2 = NULL;
        JS_RunGC(rt);
        {
            const char *ev = harness_find_event(&h, "Runtime.executionContextDestroyed");
            uint64_t dead_id = 0;
            CHECK(ev != NULL && extract_json_u64_field(ev, "executionContextId", &dead_id) &&
                      dead_id == id_other,
                  "T5B-P103 destroying ctx2 emits executionContextDestroyed");
        }
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":13,\"method\":\"Runtime.evaluate\","
                 "\"params\":{\"expression\":\"TAG\",\"contextId\":%" PRIu64 "}}",
                 id_other);
        resp = dispatch_and_get(s, &h, 13, cmd);
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
              "T5B-P103 evaluating destroyed ctx2 returns error");

        /* Secondary context compileScript + runScript (normal return AND throw):
         * after execution, the script is consumed so host JS_FreeContext + JS_RunGC collects
         * the secondary context IMMEDIATELY while the debugging client is still connected! */
        {
            int throw_case;
            for (throw_case = 0; throw_case < 2; throw_case++) {
                JSContext *csec;
                uint64_t id_sec = 0;
                uint32_t live_before = 0, live_after = 0;
                const char *ev;
                JSValue rsec;

                harness_clear_msgs(&h);
                csec = JS_NewContext(rt);
                rsec = eval_ok(csec, "globalThis.TAG = 'fourth';", "csec.js");
                JS_FreeValue(csec, rsec);
                CHECK(QJS_DebugGetContexts(rt, NULL, 0, &live_before) == 0 && live_before == 2,
                      "T5B-P201 live context count is 2 before secondary compile/run");
                ev = harness_find_event(&h, "Runtime.executionContextCreated");
                CHECK(ev != NULL && extract_json_u64_field(ev, "id", &id_sec) && id_sec != 0 &&
                          id_sec != id_main,
                      "T5B-P201 secondary context executionContextCreated");

                snprintf(cmd, sizeof(cmd),
                         "{\"id\":%d,\"method\":\"Runtime.compileScript\","
                         "\"params\":{\"expression\":\"%s\",\"sourceURL\":\"sec.js\","
                         "\"persistScript\":true,\"executionContextId\":%" PRIu64 "}}",
                         72 + throw_case * 10, throw_case ? "throw 7" : "TAG", id_sec);
                resp = dispatch_and_get(s, &h, 72 + throw_case * 10, cmd);
                CHECK(resp != NULL &&
                          extract_json_field_str(resp, "scriptId", sid2, sizeof(sid2)) &&
                          sid2[0] != '\0',
                      "T5B-P201 compileScript on secondary context returns scriptId");

                snprintf(cmd, sizeof(cmd),
                         "{\"id\":%d,\"method\":\"Runtime.runScript\","
                         "\"params\":{\"scriptId\":\"%s\",\"executionContextId\":%" PRIu64 ","
                         "\"returnByValue\":true}}",
                         73 + throw_case * 10, sid2, id_sec);
                resp = dispatch_and_get(s, &h, 73 + throw_case * 10, cmd);
                if (throw_case) {
                    CHECK(resp != NULL && strstr(resp, "\"exceptionDetails\":") != NULL &&
                              strstr(resp, "\"value\":7") != NULL,
                          "T5B-P201 runScript throw 7 returned exceptionDetails");
                } else {
                    CHECK(resp != NULL && strstr(resp, "\"value\":\"fourth\"") != NULL,
                          "T5B-P201 runScript on secondary context -> 'fourth'");
                }

                /* Second runScript with the same scriptId MUST return error in both modes. */
                snprintf(cmd, sizeof(cmd),
                         "{\"id\":%d,\"method\":\"Runtime.runScript\","
                         "\"params\":{\"scriptId\":\"%s\"}}",
                         74 + throw_case * 10, sid2);
                resp = dispatch_and_get(s, &h, 74 + throw_case * 10, cmd);
                CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
                      "T5B-P201 second runScript on secondary scriptId returns error");

                /* Host frees csec + GC while client stays connected -> count drops 2->1 and
                 * Runtime.executionContextDestroyed fires immediately! */
                harness_clear_msgs(&h);
                JS_FreeContext(csec);
                JS_RunGC(rt);
                CHECK(QJS_DebugGetContexts(rt, NULL, 0, &live_after) == 0 && live_after == 1,
                      "T5B-P201 secondary context collected while client still connected");
                ev = harness_find_event(&h, "Runtime.executionContextDestroyed");
                {
                    uint64_t dead_id = 0;
                    CHECK(ev != NULL &&
                              extract_json_u64_field(ev, "executionContextId", &dead_id) &&
                              dead_id == id_sec,
                          "T5B-P201 executionContextDestroyed emitted with matching secondary ID");
                }
            }
            resp = dispatch_and_get(
                s, &h, 16,
                "{\"id\":16,\"method\":\"Runtime.runScript\",\"params\":{\"scriptId\":\"missing\"}}");
            CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
                  "T5B-P201 unknown scriptId returns error");
        }

        snprintf(cmd, sizeof(cmd),
                 "{\"id\":17,\"method\":\"Runtime.evaluate\","
                 "\"params\":{\"expression\":\"TAG\",\"contextId\":%" PRIu64 "}}",
                 id_main);
        resp = dispatch_and_get(s, &h, 17, cmd);
        CHECK(resp != NULL && strstr(resp, "\"value\":\"main\"") != NULL,
              "T5B-P103 primary context remains usable after secondary context teardown");

        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx1);
        JS_FreeRuntime(rt);
    }

    /* --- D. P1-04 (callFunctionOn inherited objectGroup) & P1-05 (JSON key UTF-16 surrogates) --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;
        char parent_id[64], child_id[64], other_id[64];
        char cmd[512];

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T5B-P104 connect");
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");

        /* P1-04: omitted objectGroup inherits receiver's group; explicit overrides. */
        resp = dispatch_and_get(
            s, &h, 2,
            "{\"id\":2,\"method\":\"Runtime.evaluate\","
            "\"params\":{\"expression\":\"({child:{v:7},other:{v:9}})\",\"objectGroup\":\"chain\"}}");
        CHECK(resp != NULL &&
                  extract_json_field_str(resp, "objectId", parent_id, sizeof(parent_id)),
              "T5B-P104 parent objectId");

        snprintf(
            cmd, sizeof(cmd),
            "{\"id\":3,\"method\":\"Runtime.callFunctionOn\","
            "\"params\":{\"objectId\":\"%s\",\"functionDeclaration\":\"function(){return this.child;}\"}}",
            parent_id);
        resp = dispatch_and_get(s, &h, 3, cmd);
        CHECK(resp != NULL && extract_json_field_str(resp, "objectId", child_id, sizeof(child_id)),
              "T5B-P104 derived child objectId (omitted objectGroup)");

        snprintf(
            cmd, sizeof(cmd),
            "{\"id\":4,\"method\":\"Runtime.callFunctionOn\","
            "\"params\":{\"objectId\":\"%s\",\"functionDeclaration\":\"function(){return this.other;}\","
            "\"objectGroup\":\"separate\"}}",
            parent_id);
        resp = dispatch_and_get(s, &h, 4, cmd);
        CHECK(resp != NULL && extract_json_field_str(resp, "objectId", other_id, sizeof(other_id)),
              "T5B-P104 explicit separate group objectId");

        (void)dispatch_and_get(
            s, &h, 5,
            "{\"id\":5,\"method\":\"Runtime.releaseObjectGroup\",\"params\":{\"objectGroup\":\"chain\"}}");

        snprintf(cmd, sizeof(cmd),
                 "{\"id\":6,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
                 parent_id);
        resp = dispatch_and_get(s, &h, 6, cmd);
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
              "T5B-P104 parent handle released with group 'chain'");

        snprintf(cmd, sizeof(cmd),
                 "{\"id\":7,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
                 child_id);
        resp = dispatch_and_get(s, &h, 7, cmd);
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
              "T5B-P104 derived handle inherited 'chain' and released together");

        snprintf(cmd, sizeof(cmd),
                 "{\"id\":8,\"method\":\"Runtime.getProperties\",\"params\":{\"objectId\":\"%s\"}}",
                 other_id);
        resp = dispatch_and_get(s, &h, 8, cmd);
        CHECK(resp != NULL && strstr(resp, "\"error\":") == NULL &&
                  strstr(resp, "\"value\":9") != NULL,
              "T5B-P104 explicit 'separate' group survived parent group release");

        /* P1-05: CallArgument.value object keys preserve raw UTF-16 lone surrogates */
        resp = dispatch_and_get(s, &h, 9,
                                "{\"id\":9,\"method\":\"Runtime.callFunctionOn\",\"params\":{"
                                "\"functionDeclaration\":\"function(a,b,c,d){return ["
                                "Object.keys(a)[0].charCodeAt(0),"
                                "Object.keys(b)[0].charCodeAt(0),"
                                "Object.keys(c)[0].charCodeAt(0),"
                                "Object.keys(d).length,"
                                "d[String.fromCharCode(0xd800)],"
                                "d[String.fromCharCode(0xdc00)]];}\","
                                "\"arguments\":["
                                "{\"value\":{\"A\":1}},"
                                "{\"value\":{\"\\ud800\":1}},"
                                "{\"value\":{\"\\udc00\":2}},"
                                "{\"value\":{\"\\ud800\":11,\"\\udc00\":22}}"
                                "],\"returnByValue\":true}}");
        CHECK(resp != NULL && strstr(resp, "[65,55296,56320,2,11,22]") != NULL,
              "T5B-P105 JSON object keys preserve ASCII, U+D800, U+DC00, and distinct pair");

        CHECK(h.all_valid_utf8 == 1, "T5B-P104/105 all messages valid UTF-8");
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
}

/* ============================================================================
 * Test 6: Loopback HTTP /json + RFC 6455 WebSocket Server (Dynamic WS2 on Win)
 * ============================================================================ */

#if !defined(__EMSCRIPTEN__) && !defined(__wasi__)

#if defined(_WIN32)
typedef int(WSAAPI *tpfn_WSAStartup)(WORD, LPWSADATA);
typedef int(WSAAPI *tpfn_WSACleanup)(void);
typedef SOCKET(WSAAPI *tpfn_socket)(int, int, int);
typedef int(WSAAPI *tpfn_closesocket)(SOCKET);
typedef int(WSAAPI *tpfn_connect)(SOCKET, const struct sockaddr *, int);
typedef int(WSAAPI *tpfn_recv)(SOCKET, char *, int, int);
typedef int(WSAAPI *tpfn_send)(SOCKET, const char *, int, int);
typedef int(WSAAPI *tpfn_setsockopt)(SOCKET, int, int, const char *, int);
typedef int(WSAAPI *tpfn_inet_pton)(int, const char *, void *);

typedef struct TestWs2 {
    HMODULE mod;
    tpfn_WSAStartup WSAStartup;
    tpfn_WSACleanup WSACleanup;
    tpfn_socket socket;
    tpfn_closesocket closesocket;
    tpfn_connect connect;
    tpfn_recv recv;
    tpfn_send send;
    tpfn_setsockopt setsockopt;
    tpfn_inet_pton inet_pton;
} TestWs2;

static TestWs2 g_tws2;

static int test_net_init(void)
{
    WSADATA wsa;
    g_tws2.mod = LoadLibraryA("ws2_32.dll");
    if (!g_tws2.mod)
        return -1;
#define TLOAD(n_)                                                                                  \
    do {                                                                                           \
        FARPROC fp_ = GetProcAddress(g_tws2.mod, #n_);                                             \
        if (!fp_)                                                                                  \
            return -1;                                                                             \
        memcpy(&g_tws2.n_, &fp_, sizeof(fp_));                                                     \
    } while (0)
    TLOAD(WSAStartup);
    TLOAD(WSACleanup);
    TLOAD(socket);
    TLOAD(closesocket);
    TLOAD(connect);
    TLOAD(recv);
    TLOAD(send);
    TLOAD(setsockopt);
    TLOAD(inet_pton);
#undef TLOAD
    return g_tws2.WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
}

static void test_net_cleanup(void)
{
    if (g_tws2.mod) {
        g_tws2.WSACleanup();
        FreeLibrary(g_tws2.mod);
        memset(&g_tws2, 0, sizeof(g_tws2));
    }
}
#else
static int test_net_init(void)
{
    return 0;
}
static void test_net_cleanup(void) {}
#endif

static uint16_t test_htons(uint16_t v)
{
    uint16_t probe = 1;
    if (*(const uint8_t *)&probe == 1)
        return (uint16_t)((v >> 8) | (v << 8));
    return v;
}

static void test_sleep_ms(int ms)
{
#if defined(_WIN32)
    Sleep((DWORD)ms);
#else
    usleep((useconds_t)ms * 1000u);
#endif
}

static void test_close(test_sock_t s)
{
    if (s == TEST_INVALID_SOCK)
        return;
#if defined(_WIN32)
    g_tws2.closesocket(s);
#else
    close(s);
#endif
}

static test_sock_t test_connect_v4(const char *ip, uint16_t port)
{
    struct sockaddr_in addr;
    test_sock_t s;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = test_htons(port);
#if defined(_WIN32)
    DWORD tv = 5000;
    g_tws2.inet_pton(AF_INET, ip, &addr.sin_addr);
    s = g_tws2.socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == TEST_INVALID_SOCK)
        return TEST_INVALID_SOCK;
    (void)g_tws2.setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, (int)sizeof(tv));
    (void)g_tws2.setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, (int)sizeof(tv));
    if (g_tws2.connect(s, (const struct sockaddr *)&addr, (int)sizeof(addr)) != 0) {
        test_close(s);
        return TEST_INVALID_SOCK;
    }
#else
    struct timeval tv;
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    inet_pton(AF_INET, ip, &addr.sin_addr);
    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == TEST_INVALID_SOCK)
        return TEST_INVALID_SOCK;
    (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(s, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
        test_close(s);
        return TEST_INVALID_SOCK;
    }
#endif
    return s;
}

static int test_send_all(test_sock_t s, const uint8_t *buf, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        int chunk = (len - sent > 65536u) ? 65536 : (int)(len - sent);
#if defined(_WIN32)
        int n = g_tws2.send(s, (const char *)(buf + sent), chunk, 0);
#else
        int n = (int)send(s, buf + sent, (size_t)chunk, 0);
#endif
        if (n <= 0)
            return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int test_recv_exact(test_sock_t s, uint8_t *buf, size_t len)
{
    size_t got = 0;
    while (got < len) {
#if defined(_WIN32)
        int n = g_tws2.recv(s, (char *)(buf + got), (int)(len - got), 0);
#else
        int n = (int)recv(s, buf + got, len - got, 0);
#endif
        if (n <= 0)
            return -1;
        got += (size_t)n;
    }
    return 0;
}

static int test_http_exchange(uint16_t port, const char *req, char *resp_buf, size_t resp_cap)
{
    test_sock_t s = test_connect_v4("127.0.0.1", port);
    size_t total = 0;
    if (s == TEST_INVALID_SOCK)
        return -1;
    if (test_send_all(s, (const uint8_t *)req, strlen(req)) < 0) {
        test_close(s);
        return -1;
    }
    while (total + 1 < resp_cap) {
#if defined(_WIN32)
        int n = g_tws2.recv(s, resp_buf + total, (int)(resp_cap - 1 - total), 0);
#else
        int n = (int)recv(s, resp_buf + total, resp_cap - 1 - total, 0);
#endif
        if (n <= 0)
            break;
        total += (size_t)n;
    }
    resp_buf[total] = '\0';
    test_close(s);
    return (int)total;
}

static test_sock_t test_ws_connect(uint16_t port, const char *path, const char *extra_hdrs,
                                   char *hdr_out, size_t hdr_cap)
{
    test_sock_t s = test_connect_v4("127.0.0.1", port);
    char req[1024];
    size_t got = 0;
    if (s == TEST_INVALID_SOCK)
        return TEST_INVALID_SOCK;
    /* Standard RFC 6455 test key "dGhlIHNhbXBsZSBub25jZQ==" -> accept "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=" */
    snprintf(req, sizeof(req),
             "GET %s HTTP/1.1\r\n"
             "Host: 127.0.0.1:%" PRIu16 "\r\n"
             "Upgrade: websocket\r\n"
             "Connection: Upgrade\r\n"
             "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
             "Sec-WebSocket-Version: 13\r\n"
             "%s\r\n",
             path, port, extra_hdrs ? extra_hdrs : "");
    if (test_send_all(s, (const uint8_t *)req, strlen(req)) < 0) {
        test_close(s);
        return TEST_INVALID_SOCK;
    }
    /* Read byte-by-byte until \r\n\r\n so we never over-read subsequent WS frames. */
    while (got + 1 < hdr_cap) {
        uint8_t ch = 0;
        if (test_recv_exact(s, &ch, 1) < 0)
            break;
        hdr_out[got++] = (char)ch;
        if (got >= 4 && hdr_out[got - 4] == '\r' && hdr_out[got - 3] == '\n' &&
            hdr_out[got - 2] == '\r' && hdr_out[got - 1] == '\n')
            break;
    }
    hdr_out[got] = '\0';
    if (strstr(hdr_out, "101 Switching Protocols") == NULL) {
        test_close(s);
        return TEST_INVALID_SOCK;
    }
    return s;
}

static int test_ws_send_frame(test_sock_t s, uint8_t fin, uint8_t opcode, int masked,
                              const uint8_t *payload, size_t len)
{
    uint8_t hdr[14];
    size_t hlen = 0;
    uint8_t mask[4] = {0x37, 0xFA, 0x21, 0x3D};
    uint8_t *copy = NULL;
    size_t i;
    int rc;

    hdr[0] = (uint8_t)((fin ? 0x80u : 0x00u) | (opcode & 0x0Fu));
    if (len <= 125u) {
        hdr[1] = (uint8_t)((masked ? 0x80u : 0x00u) | (uint8_t)len);
        hlen = 2;
    } else if (len <= 65535u) {
        hdr[1] = (uint8_t)((masked ? 0x80u : 0x00u) | 126u);
        hdr[2] = (uint8_t)(len >> 8);
        hdr[3] = (uint8_t)(len & 0xFFu);
        hlen = 4;
    } else {
        uint64_t l64 = (uint64_t)len;
        hdr[1] = (uint8_t)((masked ? 0x80u : 0x00u) | 127u);
        hdr[2] = (uint8_t)(l64 >> 56);
        hdr[3] = (uint8_t)(l64 >> 48);
        hdr[4] = (uint8_t)(l64 >> 40);
        hdr[5] = (uint8_t)(l64 >> 32);
        hdr[6] = (uint8_t)(l64 >> 24);
        hdr[7] = (uint8_t)(l64 >> 16);
        hdr[8] = (uint8_t)(l64 >> 8);
        hdr[9] = (uint8_t)(l64 & 0xFFu);
        hlen = 10;
    }
    if (masked) {
        memcpy(hdr + hlen, mask, 4);
        hlen += 4;
    }
    if (test_send_all(s, hdr, hlen) < 0)
        return -1;
    if (len == 0)
        return 0;
    copy = (uint8_t *)malloc(len);
    if (!copy)
        return -1;
    for (i = 0; i < len; i++)
        copy[i] = masked ? (uint8_t)(payload[i] ^ mask[i & 3u]) : payload[i];
    rc = test_send_all(s, copy, len);
    free(copy);
    return rc;
}

static int test_ws_recv_frame(test_sock_t s, uint8_t *out_opcode, char **out_buf, size_t *out_len)
{
    uint8_t hdr[2];
    uint64_t plen;
    char *buf;
    *out_opcode = 0;
    *out_buf = NULL;
    *out_len = 0;
    if (test_recv_exact(s, hdr, 2) < 0)
        return -1;
    *out_opcode = (uint8_t)(hdr[0] & 0x0Fu);
    plen = (uint64_t)(hdr[1] & 0x7Fu);
    if (plen == 126u) {
        uint8_t ext[2];
        if (test_recv_exact(s, ext, 2) < 0)
            return -1;
        plen = ((uint64_t)ext[0] << 8) | (uint64_t)ext[1];
    } else if (plen == 127u) {
        uint8_t ext[8];
        if (test_recv_exact(s, ext, 8) < 0)
            return -1;
        plen = ((uint64_t)ext[0] << 56) | ((uint64_t)ext[1] << 48) | ((uint64_t)ext[2] << 40) |
               ((uint64_t)ext[3] << 32) | ((uint64_t)ext[4] << 24) | ((uint64_t)ext[5] << 16) |
               ((uint64_t)ext[6] << 8) | (uint64_t)ext[7];
    }
    buf = (char *)malloc((size_t)plen + 1);
    if (!buf)
        return -1;
    if (plen > 0 && test_recv_exact(s, (uint8_t *)buf, (size_t)plen) < 0) {
        free(buf);
        return -1;
    }
    buf[plen] = '\0';
    *out_buf = buf;
    *out_len = (size_t)plen;
    return 0;
}

static int is_uuid_v4_format(const char *u)
{
    int i;
    if (!u || strlen(u) != 36)
        return 0;
    for (i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (u[i] != '-')
                return 0;
        } else {
            if (!isxdigit((unsigned char)u[i]))
                return 0;
        }
    }
    if (u[14] != '4')
        return 0;
    if (u[19] != '8' && u[19] != '9' && u[19] != 'a' && u[19] != 'b')
        return 0;
    return 1;
}

typedef struct TightLoopClientArgs {
    test_sock_t ws;
    volatile int *entered_ptr;
    int ok;
} TightLoopClientArgs;

static int atomic_load_flag(volatile int *p)
{
#if defined(_WIN32)
    return (int)InterlockedCompareExchange((volatile LONG *)p, 0, 0);
#else
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}

static void atomic_store_flag(volatile int *p, int v)
{
#if defined(_WIN32)
    (void)InterlockedExchange((volatile LONG *)p, (LONG)v);
#else
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
#endif
}

static volatile int g_loop_entered = 0;

static JSValue js_notify_loop_entered(JSContext *ctx, JSValueConst this_val, int argc,
                                      JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    atomic_store_flag(&g_loop_entered, 1);
    return JS_UNDEFINED;
}

static void tight_loop_client_work(TightLoopClientArgs *a)
{
    const char *pause_cmd = "{\"id\":701,\"method\":\"Debugger.pause\"}";
    char *msg = NULL;
    size_t mlen = 0;
    uint8_t op = 0;
    int got_paused = 0;
    char cf_id[64];
    char eval_cmd[256];
    int tries = 0;
    int wait_enter = 0;

    while (!atomic_load_flag(a->entered_ptr) && wait_enter++ < 500)
        test_sleep_ms(5);
    test_sleep_ms(10);
    if (test_ws_send_frame(a->ws, 1, 0x1, 1, (const uint8_t *)pause_cmd, strlen(pause_cmd)) < 0)
        return;

    while (!got_paused && tries++ < 32) {
        if (test_ws_recv_frame(a->ws, &op, &msg, &mlen) < 0)
            return;
        if (op == 0x1 && strstr(msg, "\"method\":\"Debugger.paused\"") != NULL) {
            got_paused = extract_json_field_str(msg, "callFrameId", cf_id, sizeof(cf_id));
        }
        free(msg);
    }
    if (!got_paused)
        return;

    /* Flip keepRunning = false inside paused tight loop and resume! */
    snprintf(
        eval_cmd, sizeof(eval_cmd),
        "{\"id\":702,\"method\":\"Debugger.evaluateOnCallFrame\","
        "\"params\":{\"callFrameId\":\"%s\",\"expression\":\"keepRunning = false; loopCount >= 0;\"}}",
        cf_id);
    if (test_ws_send_frame(a->ws, 1, 0x1, 1, (const uint8_t *)eval_cmd, strlen(eval_cmd)) < 0)
        return;
    while (tries++ < 64) {
        if (test_ws_recv_frame(a->ws, &op, &msg, &mlen) < 0)
            return;
        if (op == 0x1 && strstr(msg, "\"id\":702") != NULL) {
            if (strstr(msg, "\"value\":true") != NULL)
                a->ok = 1;
            free(msg);
            break;
        }
        free(msg);
    }
    {
        const char *res_cmd = "{\"id\":703,\"method\":\"Debugger.resume\"}";
        (void)test_ws_send_frame(a->ws, 1, 0x1, 1, (const uint8_t *)res_cmd, strlen(res_cmd));
    }
    while (tries++ < 96) {
        if (test_ws_recv_frame(a->ws, &op, &msg, &mlen) < 0)
            break;
        if (op == 0x1 && strstr(msg, "\"method\":\"Debugger.resumed\"") != NULL) {
            free(msg);
            break;
        }
        free(msg);
    }
}

#if defined(_WIN32)
static DWORD WINAPI tight_loop_client_thread(LPVOID arg)
{
    tight_loop_client_work((TightLoopClientArgs *)arg);
    return 0;
}
#else
static void *tight_loop_client_thread(void *arg)
{
    tight_loop_client_work((TightLoopClientArgs *)arg);
    return NULL;
}
#endif

typedef struct BrkClientArgs {
    uint16_t port;
    char path[64];
    int ok;
} BrkClientArgs;

static void brk_client_work(BrkClientArgs *a)
{
    char hdr[1024];
    test_sock_t ws;
    const char *m1 = "{\"id\":1,\"method\":\"Runtime.enable\"}";
    const char *m2 = "{\"id\":2,\"method\":\"Debugger.enable\"}";
    const char *m3 = "{\"id\":3,\"method\":\"Runtime.runIfWaitingForDebugger\"}";

    test_sleep_ms(30);
    ws = test_ws_connect(a->port, a->path, NULL, hdr, sizeof(hdr));
    if (ws == TEST_INVALID_SOCK)
        return;
    (void)test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m1, strlen(m1));
    (void)test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m2, strlen(m2));
    (void)test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m3, strlen(m3));
    a->ok = 1;
    test_sleep_ms(120);
    test_close(ws);
}

#if defined(_WIN32)
static DWORD WINAPI brk_client_thread(LPVOID arg)
{
    brk_client_work((BrkClientArgs *)arg);
    return 0;
}
#else
static void *brk_client_thread(void *arg)
{
    brk_client_work((BrkClientArgs *)arg);
    return NULL;
}
#endif

static void test_loopback_http_and_ws_server(void)
{
    JSRuntime *rt;
    JSContext *ctx;
    QJSCdpServerOptions opts;
    QJSCdpSession *s;
    uint16_t port;
    const char *uuid;
    char ws_path[64];
    char http_req[512];
    char http_resp[4096];
    char ws_hdr[1024];
    test_sock_t ws;
    uint8_t op = 0;
    char *msg = NULL;
    size_t mlen = 0;

    CHECK(test_net_init() == 0, "T6 test_net_init");

    rt = JS_NewRuntime();
    ctx = JS_NewContext(rt);

    QJS_CdpServerOptionsInit(&opts);
    opts.host = "127.0.0.1";
    opts.port = 0;
    opts.silent_banner = 1;
    opts.target_title = "m2-test-target";
    opts.target_url = "file:///m2.js";

    s = QJS_CdpStartServer(ctx, &opts);
    CHECK(s != NULL, "T6 QJS_CdpStartServer(port=0)");
    port = QJS_CdpGetBoundPort(s);
    uuid = QJS_CdpGetUuid(s);
    CHECK(port > 0, "T6 bound ephemeral port > 0");
    CHECK(is_uuid_v4_format(uuid), "T6 OS CSPRNG UUIDv4 format valid");
    CHECK(QJS_CdpGetWakeupHandle(s) != -1, "T6 wakeup handle valid");
    snprintf(ws_path, sizeof(ws_path), "/%s", uuid);

    /* 6a. HTTP /json/version & /json/list before attach */
    snprintf(http_req, sizeof(http_req),
             "GET /json/version HTTP/1.1\r\nHost: 127.0.0.1:%" PRIu16 "\r\n\r\n", port);
    CHECK(test_http_exchange(port, http_req, http_resp, sizeof(http_resp)) > 0 &&
              strstr(http_resp, "200 OK") != NULL &&
              strstr(http_resp, "quickjs-turbo/0.18.0") != NULL,
          "T6 /json/version 200 OK");

    snprintf(http_req, sizeof(http_req),
             "GET /json/list HTTP/1.1\r\nHost: 127.0.0.1:%" PRIu16 "\r\n\r\n", port);
    CHECK(
        test_http_exchange(port, http_req, http_resp, sizeof(http_resp)) > 0 &&
            strstr(http_resp, "200 OK") != NULL && strstr(http_resp, "\"type\":\"node\"") != NULL &&
            strstr(http_resp, "&ws=127.0.0.1:") != NULL && strstr(http_resp, "&ws=ws://") == NULL &&
            strstr(http_resp, "\"webSocketDebuggerUrl\":\"ws://127.0.0.1:") != NULL,
        "T6 /json/list has type:node, ws= without ws://, and webSocketDebuggerUrl");

    /* 6b. Anti-DNS-Rebinding Host whitelist -> 403 */
    snprintf(http_req, sizeof(http_req),
             "GET /json/list HTTP/1.1\r\nHost: evil.example.com:%" PRIu16 "\r\n\r\n", port);
    CHECK(test_http_exchange(port, http_req, http_resp, sizeof(http_resp)) > 0 &&
              strstr(http_resp, "403 Forbidden") != NULL,
          "T6 DNS Rebinding Host evil.example.com rejected 403");

    snprintf(http_req, sizeof(http_req),
             "GET /json/list HTTP/1.1\r\nHost: 127.0.0.1.evil.com\r\n\r\n");
    CHECK(test_http_exchange(port, http_req, http_resp, sizeof(http_resp)) > 0 &&
              strstr(http_resp, "403 Forbidden") != NULL,
          "T6 DNS Rebinding Host suffix spoofing rejected 403");

    /* 6c. Anti-CSWSH Origin check -> 403; wrong UUID -> 404 */
    CHECK(test_ws_connect(port, ws_path, "Origin: http://attacker.example\r\n", ws_hdr,
                          sizeof(ws_hdr)) == TEST_INVALID_SOCK &&
              strstr(ws_hdr, "403 Forbidden") != NULL,
          "T6 CSWSH http:// Origin rejected 403");
    CHECK(test_ws_connect(port, ws_path, "Origin: https://attacker.example\r\n", ws_hdr,
                          sizeof(ws_hdr)) == TEST_INVALID_SOCK &&
              strstr(ws_hdr, "403 Forbidden") != NULL,
          "T6 CSWSH https:// Origin rejected 403");
    CHECK(test_ws_connect(port, ws_path, "Origin: null\r\n", ws_hdr, sizeof(ws_hdr)) ==
                  TEST_INVALID_SOCK &&
              strstr(ws_hdr, "403 Forbidden") != NULL,
          "T6 CSWSH Origin: null rejected 403");
    {
        char long_origin[360];
        memset(long_origin, 'a', 300);
        long_origin[300] = '\0';
        char hdr[400];
        snprintf(hdr, sizeof(hdr), "Origin: http://%s.example\r\n", long_origin);
        CHECK(test_ws_connect(port, ws_path, hdr, ws_hdr, sizeof(ws_hdr)) == TEST_INVALID_SOCK &&
                  strstr(ws_hdr, "403 Forbidden") != NULL,
              "T6 CSWSH >=256-byte Origin rejected 403");
    }
    CHECK(test_ws_connect(port, ws_path,
                          "Origin: devtools://devtools\r\nOrigin: http://attacker.example\r\n",
                          ws_hdr, sizeof(ws_hdr)) == TEST_INVALID_SOCK &&
              strstr(ws_hdr, "403 Forbidden") != NULL,
          "T6 CSWSH duplicate Origin rejected 403");
    CHECK(test_ws_connect(port, "/00000000-0000-4000-8000-000000000000", NULL, ws_hdr,
                          sizeof(ws_hdr)) == TEST_INVALID_SOCK &&
              strstr(ws_hdr, "404 Not Found") != NULL,
          "T6 wrong UUID rejected 404");

    /* 6d. Valid RFC 6455 WS connect (exact RFC 6455 Sec-WebSocket-Accept!) */
    ws = test_ws_connect(port, ws_path, "Origin: devtools://devtools\r\n", ws_hdr, sizeof(ws_hdr));
    CHECK(ws != TEST_INVALID_SOCK, "T6 WS connect 101");
    CHECK(strstr(ws_hdr, "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != NULL,
          "T6 exact RFC 6455 Sec-WebSocket-Accept SHA-1+Base64");

    /* Wait for JS thread to process CDP_IN_CONNECT */
    {
        int w;
        for (w = 0; w < 50 && !QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        CHECK(QJS_CdpIsClientConnected(s) == 1 && QJS_DebugIsAttached(rt) == 1,
              "T6 client connected and Layer 1 attached");
    }

    /* 6e. Concurrent HTTP /json/list works while WS active AND hides WS URL; 2nd WS -> 400! */
    snprintf(http_req, sizeof(http_req),
             "GET /json/list HTTP/1.1\r\nHost: 127.0.0.1:%" PRIu16 "\r\n\r\n", port);
    CHECK(test_http_exchange(port, http_req, http_resp, sizeof(http_resp)) > 0 &&
              strstr(http_resp, "200 OK") != NULL &&
              strstr(http_resp, "webSocketDebuggerUrl") == NULL,
          "T6 concurrent HTTP /json/list works while WS active and hides WS URL");

    CHECK(test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr)) == TEST_INVALID_SOCK &&
              strstr(ws_hdr, "400 Bad Request") != NULL,
          "T6 2nd WS client rejected with 400");

    /* 6f. Fragmented WS message + interleaved Ping/Pong */
    {
        const char *frag1 = "{\"id\":101,\"method\":\"Runtime.eval";
        const char *frag2 = "uate\",\"params\":{\"expression\":\"40 + 2\"}}";
        const char *ping_body = "ping-42";
        int w;
        CHECK(test_ws_send_frame(ws, 0, 0x1, 1, (const uint8_t *)frag1, strlen(frag1)) == 0,
              "T6 send frag1");
        CHECK(test_ws_send_frame(ws, 1, 0x9, 1, (const uint8_t *)ping_body, strlen(ping_body)) == 0,
              "T6 send interleaved ping");
        CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0xA &&
                  mlen == strlen(ping_body) && memcmp(msg, ping_body, mlen) == 0,
              "T6 received exact interleaved Pong");
        free(msg);
        CHECK(test_ws_send_frame(ws, 1, 0x0, 1, (const uint8_t *)frag2, strlen(frag2)) == 0,
              "T6 send frag2 (FIN=1)");
        for (w = 0; w < 50; w++) {
            if (QJS_CdpPoll(s) > 0)
                break;
            test_sleep_ms(10);
        }
        CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x1 &&
                  strstr(msg, "\"id\":101") != NULL && strstr(msg, "\"value\":42") != NULL,
              "T6 assembled fragmented message evaluated to 42");
        free(msg);
    }

    /* 6g. >64 KiB payload (64-bit WS frame length both client->server and server->client!) */
    {
        const size_t big_str_len = 70000;
        char *big_cmd = (char *)malloc(big_str_len + 128);
        size_t pos = 0;
        int w;
        pos += (size_t)snprintf(
            big_cmd, 128,
            "{\"id\":102,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"'");
        memset(big_cmd + pos, 'A', big_str_len);
        pos += big_str_len;
        pos += (size_t)snprintf(big_cmd + pos, 32, "'\"}}");
        CHECK(test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)big_cmd, pos) == 0,
              "T6 send >64KiB 64-bit frame");
        free(big_cmd);
        for (w = 0; w < 100; w++) {
            if (QJS_CdpPoll(s) > 0)
                break;
            test_sleep_ms(10);
        }
        CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x1 && mlen > 70000 &&
                  strstr(msg, "\"id\":102") != NULL,
              "T6 received >64KiB 64-bit response frame intact");
        free(msg);
    }

    /* 6h. Cross-thread Debugger.pause during tight JS loop + evaluateOnCallFrame + resume */
    {
        TightLoopClientArgs targs;
        const char *dbg_en = "{\"id\":700,\"method\":\"Debugger.enable\"}";
        int w;
#if defined(_WIN32)
        HANDLE th;
#else
        pthread_t th;
#endif
        CHECK(test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)dbg_en, strlen(dbg_en)) == 0,
              "T6 send Debugger.enable");
        for (w = 0; w < 50; w++) {
            if (QJS_CdpPoll(s) > 0)
                break;
            test_sleep_ms(10);
        }
        {
            int got_ack = 0;
            int tries = 0;
            while (!got_ack && tries++ < 16) {
                if (test_ws_recv_frame(ws, &op, &msg, &mlen) < 0)
                    break;
                if (op == 0x1 && strstr(msg, "\"id\":700") != NULL)
                    got_ack = 1;
                free(msg);
            }
            CHECK(got_ack == 1, "T6 Debugger.enable ack");
        }

        atomic_store_flag(&g_loop_entered, 0);
        {
            JSValue global = JS_GetGlobalObject(ctx);
            JSValue fn = JS_NewCFunction(ctx, js_notify_loop_entered, "notifyEntered", 0);
            JS_SetPropertyStr(ctx, global, "notifyEntered", fn);
            JS_FreeValue(ctx, global);
        }

        targs.ws = ws;
        targs.entered_ptr = &g_loop_entered;
        targs.ok = 0;
#if defined(_WIN32)
        th = CreateThread(NULL, 0, tight_loop_client_thread, &targs, 0, NULL);
#else
        pthread_create(&th, NULL, tight_loop_client_thread, &targs);
#endif
        {
            JSValue r = eval_ok(ctx,
                                "globalThis.keepRunning = true; globalThis.loopCount = 0;\n"
                                "notifyEntered();\n"
                                "while (keepRunning) { loopCount++; }\n"
                                "loopCount >= 0;\n",
                                "tight_loop.js");
            CHECK(JS_ToBool(ctx, r) == 1, "T6 tight loop exited cleanly after cross-thread pause");
            JS_FreeValue(ctx, r);
        }
#if defined(_WIN32)
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
#else
        pthread_join(th, NULL);
#endif
        CHECK(targs.ok == 1,
              "T6 cross-thread Debugger.pause + evaluateOnCallFrame + resume passed");
    }

    /* 6i. Disconnect -> auto-detach Layer 1; reconnect -> send unmasked frame -> Close 1002! */
    test_close(ws);
    {
        int w;
        for (w = 0; w < 50 && QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        CHECK(QJS_CdpIsClientConnected(s) == 0 && QJS_DebugIsAttached(rt) == 0,
              "T6 client disconnect auto-detached Layer 1");
    }

    ws = test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr));
    CHECK(ws != TEST_INVALID_SOCK, "T6 reconnect WS #2");
    {
        const char *unmasked = "{\"id\":900,\"method\":\"Runtime.enable\"}";
        CHECK(test_ws_send_frame(ws, 1, 0x1, 0 /* MASK=0! */, (const uint8_t *)unmasked,
                                 strlen(unmasked)) == 0,
              "T6 sent unmasked client frame");
        CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x8 && mlen >= 2 &&
                  (((uint16_t)(uint8_t)msg[0] << 8) | (uint8_t)msg[1]) == 1002,
              "T6 server rejected unmasked client frame with Close 1002");
        free(msg);
    }
    test_close(ws);
    QJS_CdpStopServer(s);

    /* 6j. Dual-stack "localhost" + QJS_CdpStartFromEnv (QJS_INSPECT & QJS_INSPECT_BRK) */
    {
        QJSCdpSession *s_lo;
        QJSCdpServerOptions lo_opts;
        QJS_CdpServerOptionsInit(&lo_opts);
        lo_opts.host = "localhost";
        lo_opts.port = 0;
        lo_opts.silent_banner = 1;
        s_lo = QJS_CdpStartServer(ctx, &lo_opts);
        CHECK(s_lo != NULL && QJS_CdpGetBoundPort(s_lo) > 0, "T6 dual-stack localhost port=0");
        QJS_CdpStopServer(s_lo);
    }

    {
        QJSCdpSession *s_env;
        BrkClientArgs bargs;
#if defined(_WIN32)
        HANDLE th;
        _putenv_s("QJS_INSPECT_BRK", "127.0.0.1:0");
        _putenv_s("QJS_INSPECT", "");
#else
        pthread_t th;
        setenv("QJS_INSPECT_BRK", "127.0.0.1:0", 1);
        unsetenv("QJS_INSPECT");
#endif
        s_env = QJS_CdpStartFromEnv(ctx);
        CHECK(s_env != NULL && QJS_CdpGetBoundPort(s_env) > 0 &&
                  QJS_CdpIsWaitingForDebugger(s_env) == 1 && QJS_CdpShouldKeepAlive(s_env) == 1,
              "T6 QJS_CdpStartFromEnv(QJS_INSPECT_BRK=127.0.0.1:0)");

        bargs.port = QJS_CdpGetBoundPort(s_env);
        snprintf(bargs.path, sizeof(bargs.path), "/%s", QJS_CdpGetUuid(s_env));
        bargs.ok = 0;
#if defined(_WIN32)
        th = CreateThread(NULL, 0, brk_client_thread, &bargs, 0, NULL);
#else
        pthread_create(&th, NULL, brk_client_thread, &bargs);
#endif
        CHECK(QJS_CdpWaitForAttach(s_env, 5000) == 0, "T6 QJS_CdpWaitForAttach completed");
        CHECK(QJS_CdpIsWaitingForDebugger(s_env) == 0 && QJS_CdpShouldKeepAlive(s_env) == 0,
              "T6 waiting_for_debugger & keep_alive cleared after runIfWaitingForDebugger");
#if defined(_WIN32)
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
        _putenv_s("QJS_INSPECT_BRK", "");
#else
        pthread_join(th, NULL);
        unsetenv("QJS_INSPECT_BRK");
#endif
        QJS_CdpStopServer(s_env);
        CHECK(bargs.ok == 1, "T6 brk client handshake ok");
    }

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    test_net_cleanup();
}

/* ============================================================================
 * Test 7: M2 Audit Server Regressions (P2-02 WS UTF-8 & P1-01 Runtime Fallback)
 * ============================================================================ */

static void t7_host_interrupt_cb(JSContext *ctx, void *opaque)
{
    int *hits = (int *)opaque;
    (void)ctx;
    if (hits)
        (*hits)++;
}

static void test_audit_m2_server_regressions(void)
{
    CHECK(test_net_init() == 0, "T7 test_net_init");

    /* --- 7a. P2-02: RFC 6455 section 8.1 full-message UTF-8 validation --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;
        uint16_t port;
        char ws_path[64];
        char ws_hdr[1024];
        test_sock_t ws;
        uint8_t op = 0;
        char *msg = NULL;
        size_t mlen = 0;
        int w;

        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.1";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL, "T7-P202 start server");
        port = QJS_CdpGetBoundPort(s);
        snprintf(ws_path, sizeof(ws_path), "/%s", QJS_CdpGetUuid(s));

        /* Positive control: 4-byte UTF-8 U+1F600 (F0 9F | 98 80) split across two WS fragments! */
        ws = test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr));
        CHECK(ws != TEST_INVALID_SOCK, "T7-P202 connect #1");
        for (w = 0; w < 50 && !QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        {
            static const uint8_t frag1[] =
                "{\"id\":801,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"'\xF0\x9F";
            static const uint8_t frag2[] = "\x98\x80'.length\"}}";
            CHECK(test_ws_send_frame(ws, 0, 0x1, 1, frag1, sizeof(frag1) - 1) == 0,
                  "T7-P202 send split UTF-8 frag1");
            CHECK(test_ws_send_frame(ws, 1, 0x0, 1, frag2, sizeof(frag2) - 1) == 0,
                  "T7-P202 send split UTF-8 frag2");
            for (w = 0; w < 50; w++) {
                if (QJS_CdpPoll(s) > 0)
                    break;
                test_sleep_ms(10);
            }
            CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x1 &&
                      strstr(msg, "\"id\":801") != NULL && strstr(msg, "\"value\":2") != NULL,
                  "T7-P202 valid multi-byte UTF-8 split across fragments succeeded");
            free(msg);
        }

        /* Single-frame invalid UTF-8 (0xFF 0xFE) -> Close 1007 before JSON/app layer. */
        {
            static const uint8_t bad_single[] = {'{', '"', 0xFF, 0xFE, '"', '}'};
            CHECK(test_ws_send_frame(ws, 1, 0x1, 1, bad_single, sizeof(bad_single)) == 0,
                  "T7-P202 send single invalid UTF-8 frame");
            CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x8 && mlen >= 2 &&
                      (((uint16_t)(uint8_t)msg[0] << 8) | (uint8_t)msg[1]) == 1007,
                  "T7-P202 single invalid UTF-8 rejected with Close 1007");
            free(msg);
        }
        test_close(ws);
        for (w = 0; w < 50 && QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }

        /* Fragmented invalid UTF-8 surrogate (ED A0 | 80) -> Close 1007. */
        ws = test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr));
        CHECK(ws != TEST_INVALID_SOCK, "T7-P202 connect #2");
        for (w = 0; w < 50 && !QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        {
            static const uint8_t bad_f1[] = {'"', 0xED, 0xA0};
            static const uint8_t bad_f2[] = {0x80, '"'};
            CHECK(test_ws_send_frame(ws, 0, 0x1, 1, bad_f1, sizeof(bad_f1)) == 0,
                  "T7-P202 send invalid frag1");
            CHECK(test_ws_send_frame(ws, 1, 0x0, 1, bad_f2, sizeof(bad_f2)) == 0,
                  "T7-P202 send invalid frag2");
            CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x8 && mlen >= 2 &&
                      (((uint16_t)(uint8_t)msg[0] << 8) | (uint8_t)msg[1]) == 1007,
                  "T7-P202 fragmented invalid UTF-8 surrogate rejected with Close 1007");
            free(msg);
        }
        test_close(ws);
        for (w = 0; w < 50 && QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }

        /* Close frame with invalid UTF-8 reason -> Close 1007. */
        ws = test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr));
        CHECK(ws != TEST_INVALID_SOCK, "T7-P202 connect #3");
        {
            static const uint8_t bad_close[] = {0x03, 0xE8, 0xFF, 0xFE};
            CHECK(test_ws_send_frame(ws, 1, 0x8, 1, bad_close, sizeof(bad_close)) == 0,
                  "T7-P202 send Close with invalid UTF-8 reason");
            CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x8 && mlen >= 2 &&
                      (((uint16_t)(uint8_t)msg[0] << 8) | (uint8_t)msg[1]) == 1007,
                  "T7-P202 Close with invalid UTF-8 reason answered with Close 1007");
            free(msg);
        }
        test_close(ws);

        /* Reject duplicate QJS_CdpStartServer on the same JSRuntime. */
        CHECK(QJS_CdpStartServer(ctx, &opts) == NULL,
              "T7-P101 duplicate QJS_CdpStartServer on same JSRuntime rejected");

        QJS_CdpStopServer(s);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* --- 7b. P1-01 State A: waiting for first client -> JS_FreeContext/JS_FreeRuntime fallback --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;

        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.1";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL && QJS_CdpGetBoundPort(s) > 0, "T7-P101 State A server started");
        /* Intentionally omit QJS_CdpStopServer(s)! Test context-final-free via JS_RunGC. */
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JS_FreeRuntime(rt);
    }

    /* --- 7b2. P1-01 State A2: waiting for first client -> JS_FreeRuntime fallback (no GC first) --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;

        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.1";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL && QJS_CdpGetBoundPort(s) > 0, "T7-P101 State A2 server started");
        /* Intentionally omit QJS_CdpStopServer(s)! */
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* --- 7c. P1-01 State B1: client connected (no context-pinning handles) -> fallback --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;
        uint16_t port;
        char ws_path[64];
        char ws_hdr[1024];
        test_sock_t ws;
        uint8_t op = 0;
        char *msg = NULL;
        size_t mlen = 0;
        int w;

        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.1";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL, "T7-P101 State B1 server started");
        port = QJS_CdpGetBoundPort(s);
        snprintf(ws_path, sizeof(ws_path), "/%s", QJS_CdpGetUuid(s));

        ws = test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr));
        CHECK(ws != TEST_INVALID_SOCK, "T7-P101 State B1 client connected");
        for (w = 0; w < 50 && !QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        CHECK(QJS_CdpIsClientConnected(s) == 1, "T7-P101 State B1 attached");

        /* Intentionally omit QJS_CdpStopServer(s)! */
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);

        /* Peer should observe clean Close 1000 or clean EOF after server shutdown. */
        if (test_ws_recv_frame(ws, &op, &msg, &mlen) == 0) {
            CHECK(op == 0x8, "T7-P101 State B1 peer received Close frame on fallback teardown");
            free(msg);
        }
        test_close(ws);
    }

    /* --- 7d. P1-01 State B2: client connected WITH ctx-pinning handles + persisted script --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;
        uint16_t port;
        char ws_path[64];
        char ws_hdr[1024];
        test_sock_t ws;
        uint8_t op = 0;
        char *msg = NULL;
        size_t mlen = 0;
        int w;
        const char *m_eval = "{\"id\":1,\"method\":\"Runtime.evaluate\","
                             "\"params\":{\"expression\":\"(() => 42)\",\"objectGroup\":\"pin\"}}";
        const char *m_comp =
            "{\"id\":2,\"method\":\"Runtime.compileScript\","
            "\"params\":{\"expression\":\"123\",\"sourceURL\":\"p.js\",\"persistScript\":true}}";

        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.1";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL, "T7-P101 State B2 server started");
        port = QJS_CdpGetBoundPort(s);
        snprintf(ws_path, sizeof(ws_path), "/%s", QJS_CdpGetUuid(s));

        ws = test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr));
        CHECK(ws != TEST_INVALID_SOCK, "T7-P101 State B2 client connected");
        for (w = 0; w < 50 && !QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        CHECK(QJS_CdpIsClientConnected(s) == 1, "T7-P101 State B2 attached");
        CHECK(test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m_eval, strlen(m_eval)) == 0,
              "T7-P101 State B2 send pin eval");
        for (w = 0; w < 50; w++) {
            if (QJS_CdpPoll(s) > 0)
                break;
            test_sleep_ms(10);
        }
        CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x1 &&
                  strstr(msg, "\"id\":1") != NULL,
              "T7-P101 State B2 received pin eval response");
        free(msg);
        CHECK(test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m_comp, strlen(m_comp)) == 0,
              "T7-P101 State B2 send persist compileScript");
        for (w = 0; w < 50; w++) {
            if (QJS_CdpPoll(s) > 0)
                break;
            test_sleep_ms(10);
        }
        CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x1 &&
                  strstr(msg, "\"id\":2") != NULL && strstr(msg, "\"scriptId\"") != NULL,
              "T7-P101 State B2 received persist compileScript response");
        free(msg);

        /* JS_FreeContext leaves ctx refcount > 0 because closure & compiled bytecode hold realm;
         * JS_FreeRuntime fallback MUST stop/join I/O thread and release all roots cleanly! */
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        test_close(ws);
    }

    /* --- 7e. P1-01 State C: client connected then disconnected -> fallback --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;
        uint16_t port;
        char ws_path[64];
        char ws_hdr[1024];
        test_sock_t ws;
        int w;

        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.1";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL, "T7-P101 State C server started");
        port = QJS_CdpGetBoundPort(s);
        snprintf(ws_path, sizeof(ws_path), "/%s", QJS_CdpGetUuid(s));

        ws = test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr));
        CHECK(ws != TEST_INVALID_SOCK, "T7-P101 State C client connected");
        for (w = 0; w < 50 && !QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        CHECK(QJS_CdpIsClientConnected(s) == 1, "T7-P101 State C attached");
        test_close(ws);
        for (w = 0; w < 50 && QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        CHECK(QJS_CdpIsClientConnected(s) == 0 && QJS_DebugIsAttached(rt) == 0,
              "T7-P101 State C disconnected & detached before teardown");

        /* Intentionally omit QJS_CdpStopServer(s)! */
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* --- 7f. M4 Live WebSocket Server Active CPU Sampling (native speed, TSan-verified) --- */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSTurboInfo ti0 = {0}, ti_prof = {0};
        QJSCdpServerOptions opts;
        QJSCdpSession *s;
        uint16_t port;
        char ws_path[64], ws_hdr[1024];
        test_sock_t ws;
        uint8_t op = 0;
        char *msg = NULL;
        size_t mlen = 0;
        int w;
        JSValue r;
        const char *m_en = "{\"id\":1,\"method\":\"Profiler.enable\"}";
        const char *m_iv =
            "{\"id\":2,\"method\":\"Profiler.setSamplingInterval\",\"params\":{\"interval\":500}}";
        const char *m_st = "{\"id\":3,\"method\":\"Profiler.start\"}";
        const char *m_sp = "{\"id\":4,\"method\":\"Profiler.stop\"}";

        CHECK(QJS_GetTurboInfo(rt, &ti0) == 0, "T7-M4 get initial turbo info");
        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.1";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL, "T7-M4 server started");
        port = QJS_CdpGetBoundPort(s);
        snprintf(ws_path, sizeof(ws_path), "/%s", QJS_CdpGetUuid(s));

        ws = test_ws_connect(port, ws_path, NULL, ws_hdr, sizeof(ws_hdr));
        CHECK(ws != TEST_INVALID_SOCK, "T7-M4 client connected");
        for (w = 0; w < 50 && !QJS_CdpIsClientConnected(s); w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(10);
        }
        CHECK(QJS_CdpIsClientConnected(s) == 1, "T7-M4 attached");
        CHECK(QJS_DebugGetDebugInterpEnabled(rt) == 0,
              "T7-M4 debug_interp stays disabled when Debugger.enable not sent");
        CHECK(QJS_GetTurboInfo(rt, &ti_prof) == 0 &&
                  ti_prof.native_vm_active == ti0.native_vm_active,
              "T7-M4 native VM fast path preserved while profiling");

        CHECK(test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m_en, strlen(m_en)) == 0,
              "T7-M4 send Profiler.enable");
        CHECK(test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m_iv, strlen(m_iv)) == 0,
              "T7-M4 send Profiler.setSamplingInterval");
        CHECK(test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m_st, strlen(m_st)) == 0,
              "T7-M4 send Profiler.start");
        for (w = 0; w < 50; w++) {
            (void)QJS_CdpPoll(s);
            test_sleep_ms(5);
        }
        for (w = 0; w < 3; w++) {
            CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x1 &&
                      strstr(msg, "\"result\":{}") != NULL,
                  "T7-M4 received profiler start ack");
            free(msg);
            msg = NULL;
        }

        /* Execute hot JS workload on engine thread while I/O thread fires QJS_DebugSignalSample. */
        r = eval_ok(
            ctx,
            "function srvHot(n){ let s=0; for(let i=0;i<n;i++) s=(s+((i*19)^(s>>>1)))|0; return s; }\n"
            "(function srvOuter(){ const t0=Date.now(); let a=0; while(Date.now()-t0<140) a=(a+srvHot(10000))|0; return a; })();\n",
            "srv_prof.js");
        JS_FreeValue(ctx, r);

        CHECK(test_ws_send_frame(ws, 1, 0x1, 1, (const uint8_t *)m_sp, strlen(m_sp)) == 0,
              "T7-M4 send Profiler.stop");
        for (w = 0; w < 50; w++) {
            if (QJS_CdpPoll(s) > 0)
                break;
            test_sleep_ms(10);
        }
        CHECK(test_ws_recv_frame(ws, &op, &msg, &mlen) == 0 && op == 0x1 &&
                  strstr(msg, "\"profile\":{") != NULL &&
                  (strstr(msg, "\"srvHot\"") != NULL || strstr(msg, "\"srvOuter\"") != NULL) &&
                  strstr(msg, "\"samples\":[") != NULL && strstr(msg, "\"samples\":[]") == NULL,
              "T7-M4 Profiler.stop returned populated .cpuprofile with hot JS functions");
        free(msg);
        test_close(ws);
        QJS_CdpStopServer(s);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* 7g. QJT-1221-01: QJS_CdpStopServer must use owner-checked interrupt callback clearing
     * so stopping the server never clobbers a host-replaced runtime interrupt callback. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;
        int host_hits = 0;
        JSValue r;

        QJS_CdpServerOptionsInit(&opts);
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL, "T7-1221-01 start server");

        CHECK(QJS_DebugSetInterruptCallback(rt, t7_host_interrupt_cb, &host_hits) == 0,
              "T7-1221-01 host replaces runtime interrupt callback");
        QJS_CdpStopServer(s);

        QJS_DebugSignalInterrupt(rt);
        r = eval_ok(ctx, "let acc = 0; for (let i = 0; i < 50000; i++) acc += i; acc;",
                    "t7_1221_01_host_irq.js");
        JS_FreeValue(ctx, r);
        CHECK(host_hits > 0,
              "T7-1221-01 host interrupt callback survived QJS_CdpStopServer intact");
        CHECK(QJS_DebugClearInterruptCallbackIfOwner(rt, t7_host_interrupt_cb, &host_hits) == 1,
              "T7-1221-01 host owns and clears its own interrupt callback");

        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    test_net_cleanup();
}

#endif /* !__EMSCRIPTEN__ && !__wasi__ */

/* --- 8. M4 Standalone Layer 2 Profiler & HeapProfiler Protocol Tests --- */

static QJSDebugSignal *g_t8_sample_sig = NULL;
static JSValue t8_trigger_sample_fn(JSContext *ctx, JSValueConst this_val, int argc,
                                    JSValueConst *argv)
{
    (void)ctx;
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewInt32(ctx, g_t8_sample_sig ? QJS_DebugSignalSample(g_t8_sample_sig) : -1);
}

static void test_m4_cdp_profiler_and_heap_profiler(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    QJSTurboInfo ti0 = {0}, ti_cur = {0};
    MemHarness h;
    QJSCdpSession *s;
    const char *resp;
    char obj_id[64], heap_id[64], resolved_id[64], cmd[512];

    CHECK(QJS_GetTurboInfo(rt, &ti0) == 0, "T8-M4 initial turbo info");
    harness_init(&h);
    s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
    CHECK(s != NULL && QJS_CdpOnClientConnected(s) == 0, "T8-M4 connect");

    /* Debugger not enabled -> native VM remains active! */
    CHECK(QJS_DebugGetDebugInterpEnabled(rt) == 0, "T8-M4 debug_interp=0 before Debugger.enable");
    CHECK(QJS_GetTurboInfo(rt, &ti_cur) == 0 && ti_cur.native_vm_active == ti0.native_vm_active,
          "T8-M4 native_vm_active preserved on connect");

    /* Debugger.enable switches to debug_interp=1; Debugger.disable restores native VM. */
    resp = dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Debugger.enable\"}");
    CHECK(resp != NULL && QJS_DebugGetDebugInterpEnabled(rt) == 1, "T8-M4 Debugger.enable -> 1");
    resp = dispatch_and_get(s, &h, 2, "{\"id\":2,\"method\":\"Debugger.disable\"}");
    CHECK(resp != NULL && QJS_DebugGetDebugInterpEnabled(rt) == 0, "T8-M4 Debugger.disable -> 0");
    CHECK(QJS_GetTurboInfo(rt, &ti_cur) == 0 && ti_cur.native_vm_active == ti0.native_vm_active,
          "T8-M4 Debugger.disable restored native_vm_active");

    /* Profiler error & lifecycle checks. */
    resp = dispatch_and_get(s, &h, 3, "{\"id\":3,\"method\":\"Profiler.stop\"}");
    CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
          "T8-M4 Profiler.stop before start returns error");
    resp = dispatch_and_get(
        s, &h, 4,
        "{\"id\":4,\"method\":\"Profiler.setSamplingInterval\",\"params\":{\"interval\":0}}");
    CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
          "T8-M4 invalid sampling interval 0 returns error");
    resp = dispatch_and_get(s, &h, 5, "{\"id\":5,\"method\":\"Profiler.enable\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T8-M4 Profiler.enable");
    resp = dispatch_and_get(
        s, &h, 6,
        "{\"id\":6,\"method\":\"Profiler.setSamplingInterval\",\"params\":{\"interval\":200}}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL,
          "T8-M4 Profiler.setSamplingInterval(200)");
    resp = dispatch_and_get(s, &h, 7, "{\"id\":7,\"method\":\"Profiler.start\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T8-M4 Profiler.start");
    resp = dispatch_and_get(s, &h, 8, "{\"id\":8,\"method\":\"Profiler.start\"}");
    CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
          "T8-M4 double Profiler.start returns error");
    /* P2-02: setSamplingInterval MUST fail with -32000 while profiler is active! */
    resp = dispatch_and_get(
        s, &h, 80,
        "{\"id\":80,\"method\":\"Profiler.setSamplingInterval\",\"params\":{\"interval\":999}}");
    CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL && strstr(resp, "-32000") != NULL,
          "T8-M4 Profiler.setSamplingInterval rejected while running (-32000)");

    /* Deterministically trigger a sample via QJS_DebugSignalSample inside leafP() during native JS execution. */
    {
        QJSDebugSignal *sig = QJS_CdpAcquireSignal(s);
        JSValue g = JS_GetGlobalObject(ctx);
        JSValue r;
        CHECK(sig != NULL, "T8-M4 acquire signal");
        g_t8_sample_sig = sig;
        CHECK(JS_SetPropertyStr(ctx, g, "__triggerSample",
                                JS_NewCFunction(ctx, t8_trigger_sample_fn, "__triggerSample", 0)) >=
                  0,
              "T8-M4 install __triggerSample");
        JS_FreeValue(ctx, g);
        r = eval_ok(ctx,
                    "function leafP(){\n"
                    "  if (__triggerSample() !== 1) throw new Error('bad signal rc');\n"
                    "  let x=0; for(let i=0;i<30000;i++) x=(x+i)|0; return x;\n"
                    "}\n"
                    "function outerP(){ return leafP(); }\n"
                    "outerP();\n",
                    "l2_prof.js");
        JS_FreeValue(ctx, r);
        g_t8_sample_sig = NULL;
        QJS_DebugReleaseSignal(sig);
    }

    resp = dispatch_and_get(s, &h, 9, "{\"id\":9,\"method\":\"Profiler.stop\"}");
    CHECK(resp != NULL && strstr(resp, "\"profile\":{") != NULL &&
              strstr(resp, "\"(root)\"") != NULL && strstr(resp, "\"leafP\"") != NULL &&
              strstr(resp, "\"outerP\"") != NULL && strstr(resp, "\"positionTicks\"") != NULL,
          "T8-M4 Profiler.stop captured outerP -> leafP + positionTicks");
    /* P2-02: setSamplingInterval succeeds again once profiling stops. */
    resp = dispatch_and_get(
        s, &h, 90,
        "{\"id\":90,\"method\":\"Profiler.setSamplingInterval\",\"params\":{\"interval\":300}}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL,
          "T8-M4 Profiler.setSamplingInterval succeeds again after stop");
    resp = dispatch_and_get(s, &h, 10, "{\"id\":10,\"method\":\"Profiler.disable\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T8-M4 Profiler.disable");

    /* P2-01: Unsupported Profiler coverage methods MUST return -32601 (never fake empty arrays). */
    resp = dispatch_and_get(s, &h, 91, "{\"id\":91,\"method\":\"Profiler.startPreciseCoverage\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL,
          "T8-M4 Profiler.startPreciseCoverage returns -32601");
    resp = dispatch_and_get(s, &h, 92, "{\"id\":92,\"method\":\"Profiler.stopPreciseCoverage\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL,
          "T8-M4 Profiler.stopPreciseCoverage returns -32601");
    resp = dispatch_and_get(s, &h, 93, "{\"id\":93,\"method\":\"Profiler.takePreciseCoverage\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL,
          "T8-M4 Profiler.takePreciseCoverage returns -32601");
    resp = dispatch_and_get(s, &h, 94, "{\"id\":94,\"method\":\"Profiler.getBestEffortCoverage\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL,
          "T8-M4 Profiler.getBestEffortCoverage returns -32601");

    /* HeapProfiler protocol tests: enable, getHeapObjectId, takeHeapSnapshot, getObjectByHeapObjectId,
     * collectGarbage, tracking & sampling endpoints. */
    resp = dispatch_and_get(s, &h, 11, "{\"id\":11,\"method\":\"Runtime.enable\"}");
    CHECK(resp != NULL, "T8-M4 Runtime.enable");
    resp = dispatch_and_get(s, &h, 12, "{\"id\":12,\"method\":\"HeapProfiler.enable\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T8-M4 HeapProfiler.enable");

    resp = dispatch_and_get(
        s, &h, 13,
        "{\"id\":13,\"method\":\"Runtime.evaluate\","
        "\"params\":{\"expression\":\"globalThis.__hpObj = { tag: 'hp_marker_77', arr: [1,2,3] };"
        " globalThis.__hpUtf8 = {};"
        " const k2 = 'caf' + String.fromCharCode(0xe9).repeat(8) + '_';"
        " const k3 = String.fromCharCode(0x6771,0x4eac,0x4e0a,0x6d77).repeat(4) + '_';"
        " const k4 = String.fromCodePoint(0x1f600,0x1f680).repeat(4) + '_';"
        " const d = {};"
        " for (let i = 0; i < 1000; i++) { __hpUtf8[k2 + i] = d; __hpUtf8[k3 + i] = d; __hpUtf8[k4 + i] = d; }"
        " globalThis.__hpObj\",\"objectGroup\":\"hp_eval\"}}");
    CHECK(resp != NULL && extract_json_field_str(resp, "objectId", obj_id, sizeof(obj_id)),
          "T8-M4 eval target objectId");

    snprintf(
        cmd, sizeof(cmd),
        "{\"id\":14,\"method\":\"HeapProfiler.getHeapObjectId\",\"params\":{\"objectId\":\"%s\"}}",
        obj_id);
    resp = dispatch_and_get(s, &h, 14, cmd);
    CHECK(resp != NULL &&
              extract_json_field_str(resp, "heapSnapshotObjectId", heap_id, sizeof(heap_id)) &&
              heap_id[0] != '\0',
          "T8-M4 getHeapObjectId returned heapSnapshotObjectId");

    harness_clear_msgs(&h);
    resp = dispatch_and_get(
        s, &h, 15,
        "{\"id\":15,\"method\":\"HeapProfiler.takeHeapSnapshot\","
        "\"params\":{\"reportProgress\":true,\"treatGlobalObjectsAsRoots\":true}}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL,
          "T8-M4 HeapProfiler.takeHeapSnapshot succeeded");
    {
        size_t mi;
        int chunk_events = 0, prog_finished = 0, saw_marker = 0, saw_fffd = 0;
        int saw_trace_fn_fields = 0, saw_trace_node_fields = 0;
        int saw_sample_fields = 0, saw_location_fields = 0, saw_extra_native = 0;
        for (mi = 0; mi < h.count; mi++) {
            if (strstr(h.msgs[mi].json, "\"HeapProfiler.addHeapSnapshotChunk\"") != NULL) {
                chunk_events++;
                if (strstr(h.msgs[mi].json, "hp_marker_77") != NULL)
                    saw_marker = 1;
                if (strstr(h.msgs[mi].json, "trace_function_info_fields") != NULL)
                    saw_trace_fn_fields = 1;
                if (strstr(h.msgs[mi].json, "trace_node_fields") != NULL)
                    saw_trace_node_fields = 1;
                if (strstr(h.msgs[mi].json, "sample_fields") != NULL)
                    saw_sample_fields = 1;
                if (strstr(h.msgs[mi].json, "location_fields") != NULL)
                    saw_location_fields = 1;
                if (strstr(h.msgs[mi].json, "extra_native_bytes") != NULL)
                    saw_extra_native = 1;
                if (strstr(h.msgs[mi].json, "\xEF\xBF\xBD") != NULL ||
                    strstr(h.msgs[mi].json, "\\ufffd") != NULL ||
                    strstr(h.msgs[mi].json, "\\uFFFD") != NULL)
                    saw_fffd = 1;
            }
            if (strstr(h.msgs[mi].json, "\"HeapProfiler.reportHeapSnapshotProgress\"") != NULL &&
                strstr(h.msgs[mi].json, "\"finished\":true") != NULL) {
                prog_finished = 1;
            }
        }
        CHECK(chunk_events >= 3, "T8-M4 emitted >= 3 addHeapSnapshotChunk events");
        CHECK(prog_finished == 1, "T8-M4 emitted finished progress event");
        CHECK(saw_marker == 1, "T8-M4 snapshot chunks contain hp_marker_77");
        CHECK(saw_trace_fn_fields == 1 && saw_trace_node_fields == 1 && saw_sample_fields == 1 &&
                  saw_location_fields == 1 && saw_extra_native == 1,
              "T8-M4 snapshot emits required Chrome DevTools V8 meta fields");
        CHECK(saw_fffd == 0, "T8-M4 P1-03 zero U+FFFD corruption across UTF-8 chunk seams");
    }

    snprintf(cmd, sizeof(cmd),
             "{\"id\":16,\"method\":\"HeapProfiler.getObjectByHeapObjectId\","
             "\"params\":{\"objectId\":\"%s\",\"objectGroup\":\"hp_res\"}}",
             heap_id);
    resp = dispatch_and_get(s, &h, 16, cmd);
    CHECK(resp != NULL &&
              extract_json_field_str(resp, "objectId", resolved_id, sizeof(resolved_id)),
          "T8-M4 getObjectByHeapObjectId resolved live object");

    snprintf(cmd, sizeof(cmd),
             "{\"id\":17,\"method\":\"Runtime.getProperties\","
             "\"params\":{\"objectId\":\"%s\",\"ownProperties\":true}}",
             resolved_id);
    resp = dispatch_and_get(s, &h, 17, cmd);
    CHECK(resp != NULL && strstr(resp, "hp_marker_77") != NULL,
          "T8-M4 resolved object properties match original");

    /* Release groups, clear global ref, collectGarbage -> old heap_id no longer available. */
    (void)dispatch_and_get(
        s, &h, 18,
        "{\"id\":18,\"method\":\"Runtime.releaseObjectGroup\",\"params\":{\"objectGroup\":\"hp_eval\"}}");
    (void)dispatch_and_get(
        s, &h, 19,
        "{\"id\":19,\"method\":\"Runtime.releaseObjectGroup\",\"params\":{\"objectGroup\":\"hp_res\"}}");
    (void)dispatch_and_get(
        s, &h, 20,
        "{\"id\":20,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"globalThis.__hpObj = null\"}}");
    resp = dispatch_and_get(s, &h, 21, "{\"id\":21,\"method\":\"HeapProfiler.collectGarbage\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T8-M4 collectGarbage");

    snprintf(cmd, sizeof(cmd),
             "{\"id\":22,\"method\":\"HeapProfiler.getObjectByHeapObjectId\","
             "\"params\":{\"objectId\":\"%s\"}}",
             heap_id);
    resp = dispatch_and_get(s, &h, 22, cmd);
    CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
          "T8-M4 collected heap object ID returns error");

    /* P1-04: Unsupported HeapProfiler sampling/tracking/inspected methods MUST return -32601. */
    resp = dispatch_and_get(s, &h, 23,
                            "{\"id\":23,\"method\":\"HeapProfiler.startTrackingHeapObjects\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL,
          "T8-M4 startTrackingHeapObjects returns -32601");
    resp = dispatch_and_get(s, &h, 24,
                            "{\"id\":24,\"method\":\"HeapProfiler.stopTrackingHeapObjects\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL,
          "T8-M4 stopTrackingHeapObjects returns -32601");
    resp = dispatch_and_get(s, &h, 25, "{\"id\":25,\"method\":\"HeapProfiler.startSampling\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL, "T8-M4 startSampling returns -32601");
    resp = dispatch_and_get(s, &h, 26, "{\"id\":26,\"method\":\"HeapProfiler.stopSampling\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL, "T8-M4 stopSampling returns -32601");
    resp =
        dispatch_and_get(s, &h, 28, "{\"id\":28,\"method\":\"HeapProfiler.getSamplingProfile\"}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL,
          "T8-M4 getSamplingProfile returns -32601");
    resp = dispatch_and_get(
        s, &h, 29,
        "{\"id\":29,\"method\":\"HeapProfiler.addInspectedHeapObject\",\"params\":{\"heapObjectId\":\"15\"}}");
    CHECK(resp != NULL && strstr(resp, "-32601") != NULL,
          "T8-M4 addInspectedHeapObject returns -32601");
    resp = dispatch_and_get(s, &h, 27, "{\"id\":27,\"method\":\"HeapProfiler.disable\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T8-M4 HeapProfiler.disable");

    CHECK(h.all_valid_utf8 == 1, "T8-M4 all CDP outputs valid UTF-8");
    QJS_CdpDestroy(s);
    harness_free(&h);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

typedef struct EmbedderHookSpy {
    int signal_nonnull_count;
    int signal_null_count;
    int sampling_on_count;
    int sampling_off_count;
    uint32_t last_interval_us;
    int pause_enter_count;
    int pause_exit_count;
    int abort_snapshots;
    int terminate_in_pump;
} EmbedderHookSpy;

static void spy_on_signal_update(QJSDebugSignal *sig, void *opaque)
{
    EmbedderHookSpy *spy = (EmbedderHookSpy *)opaque;
    if (sig)
        spy->signal_nonnull_count++;
    else
        spy->signal_null_count++;
}

static void spy_on_sampling(int active, uint32_t interval_us, void *opaque)
{
    EmbedderHookSpy *spy = (EmbedderHookSpy *)opaque;
    if (active) {
        spy->sampling_on_count++;
        spy->last_interval_us = interval_us;
    } else {
        spy->sampling_off_count++;
    }
}

static void spy_on_pause_state(QJSCdpSession *session, int is_paused, void *opaque)
{
    EmbedderHookSpy *spy = (EmbedderHookSpy *)opaque;
    (void)session;
    if (is_paused)
        spy->pause_enter_count++;
    else
        spy->pause_exit_count++;
}

static int spy_should_abort_snapshot(void *opaque)
{
    EmbedderHookSpy *spy = (EmbedderHookSpy *)opaque;
    return spy->abort_snapshots;
}

static int spy_terminate_pump(QJSCdpSession *session, int wait_ms, void *opaque)
{
    MemHarness *h = (MemHarness *)opaque;
    (void)wait_ms;
    (void)h;
    QJS_CdpAbortOutput(session);
    QJS_CdpTerminateFromPause(session);
    return 0;
}

static void test_cdp_embedder_hooks_and_serverless_controls(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    MemHarness h;
    EmbedderHookSpy spy;
    QJSCdpEmbedderHooks hooks;
    QJSCdpSession *s;
    const char *resp;

    harness_init(&h);
    memset(&spy, 0, sizeof(spy));
    memset(&hooks, 0, sizeof(hooks));
    hooks.struct_size = (uint32_t)sizeof(hooks);
    hooks.on_signal_update = spy_on_signal_update;
    hooks.on_sampling_change = spy_on_sampling;
    hooks.on_pause_state_change = spy_on_pause_state;
    hooks.should_abort_snapshot = spy_should_abort_snapshot;

    s = QJS_CdpCreate(ctx, harness_send_cb, spy_terminate_pump, &h);
    CHECK(s != NULL, "T9-EMB QJS_CdpCreate");
    QJS_CdpSetEmbedderHooks(s, &hooks, &spy);

    CHECK(QJS_CdpOnClientConnected(s) == 0, "T9-EMB connect");
    CHECK(spy.signal_nonnull_count == 1, "T9-EMB on_signal_update(non-null) fired");

    /* Fast pause must be gated (0) before Debugger.enable. */
    CHECK(QJS_CdpRequestFastPause(s) == 0, "T9-EMB fast pause gated when Debugger disabled");

    resp = dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Profiler.enable\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T9-EMB Profiler.enable");
    resp = dispatch_and_get(s, &h, 2,
                            "{\"id\":2,\"method\":\"Profiler.setSamplingInterval\","
                            "\"params\":{\"interval\":250}}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T9-EMB setSamplingInterval");
    resp = dispatch_and_get(s, &h, 3, "{\"id\":3,\"method\":\"Profiler.start\"}");
    CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T9-EMB Profiler.start");
    CHECK(spy.sampling_on_count == 1 && spy.last_interval_us == 250u,
          "T9-EMB on_sampling_change(1, 250)");
    resp = dispatch_and_get(s, &h, 4, "{\"id\":4,\"method\":\"Profiler.stop\"}");
    CHECK(resp != NULL && strstr(resp, "\"profile\"") != NULL, "T9-EMB Profiler.stop");
    CHECK(spy.sampling_off_count >= 1, "T9-EMB on_sampling_change(0)");

    /* Embedder abort hook cancels HeapProfiler.takeHeapSnapshot cleanly. */
    spy.abort_snapshots = 1;
    resp = dispatch_and_get(s, &h, 5, "{\"id\":5,\"method\":\"HeapProfiler.takeHeapSnapshot\"}");
    CHECK(resp != NULL && strstr(resp, "\"error\"") != NULL,
          "T9-EMB HeapProfiler.takeHeapSnapshot aborted by embedder hook");
    spy.abort_snapshots = 0;

    /* Enable Debugger, verify Runtime.getIsolateId and session-unique debuggerId. */
    char dbg_id_1[64] = {0}, iso_id_1[64] = {0};
    resp = dispatch_and_get(s, &h, 60, "{\"id\":60,\"method\":\"Runtime.getIsolateId\"}");
    CHECK(resp != NULL && extract_json_field_str(resp, "id", iso_id_1, sizeof(iso_id_1)) &&
              strncmp(iso_id_1, "qjs-iso-", 8) == 0,
          "T9-EMB Runtime.getIsolateId returns session id");
    resp = dispatch_and_get(s, &h, 6, "{\"id\":6,\"method\":\"Debugger.enable\"}");
    CHECK(resp != NULL && extract_json_field_str(resp, "debuggerId", dbg_id_1, sizeof(dbg_id_1)) &&
              strncmp(dbg_id_1, "qjs-dbg-", 8) == 0,
          "T9-EMB Debugger.enable");
    CHECK(QJS_CdpRequestFastPause(s) == 1, "T9-EMB QJS_CdpRequestFastPause signaled");

    size_t count_before = h.count;
    JSValue rv = JS_Eval(ctx, "debugger;", 9, "cdp_term.js", JS_EVAL_TYPE_GLOBAL);
    CHECK(JS_IsException(rv), "T9-EMB terminate-from-pause threw exception");
    CHECK(spy.pause_enter_count == 1 && spy.pause_exit_count == 1,
          "T9-EMB on_pause_state_change(1 -> 0)");
    JSHardUnwindDiag diag;
    CHECK(JS_ConsumeHardUnwindException(ctx, &diag) == 1,
          "T9-EMB hard unwind consumed after QJS_CdpTerminateFromPause");
    /* Verify QJS_CdpAbortOutput suppressed Debugger.resumed after pause exit. */
    int saw_resumed = 0;
    for (size_t i = count_before; i < h.count; i++) {
        if (strstr(h.msgs[i].json, "\"Debugger.resumed\"") != NULL)
            saw_resumed = 1;
    }
    CHECK(saw_resumed == 0, "T9-EMB QJS_CdpAbortOutput suppressed Debugger.resumed");

    /* P1-4: Terminate from Promise rejection pause must abort execution immediately so
     * subsequent statements never execute (both Promise.reject and new Promise executor). */
    {
        JSRuntime *rt2 = JS_NewRuntime();
        JSContext *ctx2 = JS_NewContext(rt2);
        MemHarness h2;
        QJSCdpSession *s2;
        const char *r2;

        harness_init(&h2);
        s2 = QJS_CdpCreate(ctx2, harness_send_cb, spy_terminate_pump, &h2);
        CHECK(s2 != NULL, "T9-P1-4 QJS_CdpCreate");
        CHECK(QJS_CdpOnClientConnected(s2) == 0, "T9-P1-4 connect");
        char dbg_id_2[64] = {0}, iso_id_2[64] = {0};
        r2 = dispatch_and_get(s2, &h2, 100, "{\"id\":100,\"method\":\"Runtime.getIsolateId\"}");
        CHECK(r2 != NULL && extract_json_field_str(r2, "id", iso_id_2, sizeof(iso_id_2)) &&
                  strncmp(iso_id_2, "qjs-iso-", 8) == 0 && strcmp(iso_id_1, iso_id_2) != 0,
              "T9-P1-4 Runtime.getIsolateId unique across concurrent sessions");
        r2 = dispatch_and_get(s2, &h2, 1, "{\"id\":1,\"method\":\"Debugger.enable\"}");
        CHECK(r2 != NULL && extract_json_field_str(r2, "debuggerId", dbg_id_2, sizeof(dbg_id_2)) &&
                  strncmp(dbg_id_2, "qjs-dbg-", 8) == 0 && strcmp(dbg_id_1, dbg_id_2) != 0,
              "T9-P1-4 Debugger.enable debuggerId unique across concurrent sessions");
        r2 = dispatch_and_get(
            s2, &h2, 2,
            "{\"id\":2,\"method\":\"Debugger.setPauseOnExceptions\",\"params\":{\"state\":\"uncaught\"}}");
        CHECK(r2 != NULL && strstr(r2, "\"result\":{}") != NULL,
              "T9-P1-4 setPauseOnExceptions(uncaught)");

        const char *js_rej =
            "globalThis.__afterRej = 0; Promise.reject('boom'); globalThis.__afterRej = 1;";
        JSValue rv1 = JS_Eval(ctx2, js_rej, strlen(js_rej), "cdp_rej1.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(rv1), "T9-P1-4 Promise.reject pause terminated cleanly");
        JSHardUnwindDiag d1;
        CHECK(JS_ConsumeHardUnwindException(ctx2, &d1) == 1,
              "T9-P1-4 hard unwind consumed after Promise.reject");
        JSValue chk1 = JS_Eval(ctx2, "__afterRej", 10, "chk1.js", JS_EVAL_TYPE_GLOBAL);
        int32_t v1 = -1;
        CHECK(!JS_IsException(chk1) && JS_ToInt32(ctx2, &v1, chk1) == 0 && v1 == 0,
              "T9-P1-4 statement after Promise.reject did NOT execute");
        JS_FreeValue(ctx2, chk1);

        const char *js_ctor =
            "globalThis.__afterCtor = 0; new Promise((_, rej) => { rej('boom2'); globalThis.__afterCtor = 2; }); globalThis.__afterCtor = 3;";
        JSValue rv2 = JS_Eval(ctx2, js_ctor, strlen(js_ctor), "cdp_rej2.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(rv2), "T9-P1-4 new Promise(reject) pause terminated cleanly");
        JSHardUnwindDiag d2;
        CHECK(JS_ConsumeHardUnwindException(ctx2, &d2) == 1,
              "T9-P1-4 hard unwind consumed after new Promise(reject)");
        JSValue chk2 = JS_Eval(ctx2, "__afterCtor", 11, "chk2.js", JS_EVAL_TYPE_GLOBAL);
        int32_t v2 = -1;
        CHECK(!JS_IsException(chk2) && JS_ToInt32(ctx2, &v2, chk2) == 0 && v2 == 0,
              "T9-P1-4 statements after executor reject() did NOT execute");
        JS_FreeValue(ctx2, chk2);

        /* Followup P1: Terminate from CDP pause inside Promise.resolve(obj) synchronous
         * obj.then getter and inside Promise microtask obj.then(). */
        const char *js_then_get = "globalThis.__afterThenGet = 0;\n"
                                  "const o = { get then() { debugger; } };\n"
                                  "Promise.resolve(o);\n"
                                  "globalThis.__afterThenGet = 1;\n";
        JSValue rv3 =
            JS_Eval(ctx2, js_then_get, strlen(js_then_get), "cdp_then_get.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(rv3), "T9-P1-4b Promise.resolve(obj.then getter) terminated");
        JSHardUnwindDiag d3;
        CHECK(JS_ConsumeHardUnwindException(ctx2, &d3) == 1,
              "T9-P1-4b hard unwind consumed after obj.then getter");
        JSValue chk3 = JS_Eval(ctx2, "__afterThenGet", 14, "chk3.js", JS_EVAL_TYPE_GLOBAL);
        int32_t v3 = -1;
        CHECK(!JS_IsException(chk3) && JS_ToInt32(ctx2, &v3, chk3) == 0 && v3 == 0,
              "T9-P1-4b statement after Promise.resolve(obj) did NOT execute");
        JS_FreeValue(ctx2, chk3);

        const char *js_then_micro =
            "globalThis.__caughtCdpMicro = 0;\n"
            "const t = { then(res, rej) { debugger; } };\n"
            "Promise.resolve(t).catch(() => { globalThis.__caughtCdpMicro = 1; });\n";
        JSValue rv4 = JS_Eval(ctx2, js_then_micro, strlen(js_then_micro), "cdp_then_micro.js",
                              JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(rv4), "T9-P1-4c microtask queued cleanly");
        JS_FreeValue(ctx2, rv4);
        CHECK(JS_IsJobPending(rt2), "T9-P1-4c pending job exists");
        JSContext *jctx2 = NULL;
        int jrc = JS_ExecutePendingJob(rt2, &jctx2);
        CHECK(jrc == -1, "T9-P1-4c JS_ExecutePendingJob returned -1 on terminate");
        JSHardUnwindDiag d4;
        CHECK(JS_ConsumeHardUnwindException(ctx2, &d4) == 1,
              "T9-P1-4c hard unwind consumed after microtask obj.then()");
        JSValue chk4 = JS_Eval(ctx2, "__caughtCdpMicro", 16, "chk4.js", JS_EVAL_TYPE_GLOBAL);
        int32_t v4 = -1;
        CHECK(!JS_IsException(chk4) && JS_ToInt32(ctx2, &v4, chk4) == 0 && v4 == 0,
              "T9-P1-4c .catch() did NOT execute after microtask termination");
        JS_FreeValue(ctx2, chk4);

        /* Final audit P1: for..of body throws 7, then CDP terminates inside iter.return() or
         * get return() -> hard unwind wins over 7 and outer catch/statements never run. */
        const char *js_iter_cdp =
            "globalThis.__cdpIterCaught = -1; globalThis.__cdpIterAfter = 0;\n"
            "const it5 = {\n"
            "  [Symbol.iterator]() { return this; },\n"
            "  next() { return { value: 1, done: false }; },\n"
            "  return() { debugger; return { done: true }; }\n"
            "};\n"
            "try { for (const x of it5) { throw 7; } } catch (e) { globalThis.__cdpIterCaught = e; }\n"
            "globalThis.__cdpIterAfter = 1;\n";
        JSValue rv5 = JS_Eval(ctx2, js_iter_cdp, strlen(js_iter_cdp), "cdp_iter_close.js",
                              JS_EVAL_TYPE_GLOBAL);
        CHECK(JS_IsException(rv5), "T9-P1-5 for..of throw-7 then iter.return() terminated");
        JSHardUnwindDiag d5;
        CHECK(JS_ConsumeHardUnwindException(ctx2, &d5) == 1,
              "T9-P1-5 hard unwind consumed after iter.return() terminate");
        JSValue chk5a = JS_Eval(ctx2, "__cdpIterCaught", 15, "chk5a.js", JS_EVAL_TYPE_GLOBAL);
        JSValue chk5b = JS_Eval(ctx2, "__cdpIterAfter", 14, "chk5b.js", JS_EVAL_TYPE_GLOBAL);
        int32_t v5a = 0, v5b = -1;
        CHECK(!JS_IsException(chk5a) && JS_ToInt32(ctx2, &v5a, chk5a) == 0 && v5a == -1,
              "T9-P1-5 outer catch did NOT receive 7 after iter.return() terminate");
        CHECK(!JS_IsException(chk5b) && JS_ToInt32(ctx2, &v5b, chk5b) == 0 && v5b == 0,
              "T9-P1-5 statement after outer try/catch did NOT execute");
        JS_FreeValue(ctx2, chk5a);
        JS_FreeValue(ctx2, chk5b);

        /* T9-P1-6: AsyncDisposableStack.disposeAsync() throws 7 in first callback, then CDP
         * terminates inside second (microtask) callback -> remaining callbacks & .catch() do
         * NOT execute and JS_ConsumeHardUnwindException returns 1. */
        QJS_CdpOnClientDisconnected(s2);
        CHECK(QJS_CdpOnClientConnected(s2) == 0, "T9-P1-6 reconnect");
        r2 = dispatch_and_get(s2, &h2, 3, "{\"id\":3,\"method\":\"Debugger.enable\"}");
        CHECK(r2 != NULL && strstr(r2, "\"debuggerId\"") != NULL, "T9-P1-6 Debugger.enable");
        const char *js_ad_cdp =
            "globalThis.__cdpAdRem = 0; globalThis.__cdpAdCatch = 0;\n"
            "const ads6 = new AsyncDisposableStack();\n"
            "ads6.defer(() => { globalThis.__cdpAdRem++; });\n"
            "ads6.defer(() => { debugger; });\n"
            "ads6.defer(() => { throw 7; });\n"
            "ads6.disposeAsync().catch(() => { globalThis.__cdpAdCatch = 1; });\n";
        JSValue rv6 = JS_Eval(ctx2, js_ad_cdp, strlen(js_ad_cdp), "cdp_async_dispose.js",
                              JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(rv6), "T9-P1-6 disposeAsync() setup succeeded");
        JS_FreeValue(ctx2, rv6);
        JSContext *jctx6 = NULL;
        int jrc6 = 0;
        while ((jrc6 = JS_ExecutePendingJob(rt2, &jctx6)) > 0) {}
        CHECK(jrc6 == -1, "T9-P1-6 JS_ExecutePendingJob returned -1 on CDP terminate");
        JSHardUnwindDiag d6;
        CHECK(JS_ConsumeHardUnwindException(ctx2, &d6) == 1,
              "T9-P1-6 hard unwind consumed after disposeAsync() microtask terminate");
        while ((jrc6 = JS_ExecutePendingJob(rt2, &jctx6)) > 0) {}
        CHECK(jrc6 == 0, "T9-P1-6 no further jobs fail after hard unwind consumed");
        JSValue chk6a = JS_Eval(ctx2, "__cdpAdRem", 10, "chk6a.js", JS_EVAL_TYPE_GLOBAL);
        JSValue chk6b = JS_Eval(ctx2, "__cdpAdCatch", 12, "chk6b.js", JS_EVAL_TYPE_GLOBAL);
        int32_t v6a = -1, v6b = -1;
        CHECK(!JS_IsException(chk6a) && JS_ToInt32(ctx2, &v6a, chk6a) == 0 && v6a == 0,
              "T9-P1-6 remaining AsyncDisposableStack cleanup callback count == 0");
        CHECK(!JS_IsException(chk6b) && JS_ToInt32(ctx2, &v6b, chk6b) == 0 && v6b == 0,
              "T9-P1-6 disposeAsync().catch() did NOT execute");
        JS_FreeValue(ctx2, chk6a);
        JS_FreeValue(ctx2, chk6b);

        QJS_CdpOnClientDisconnected(s2);
        QJS_CdpDestroy(s2);
        harness_free(&h2);
        JS_FreeContext(ctx2);
        JS_FreeRuntime(rt2);
    }

    QJS_CdpOnClientDisconnected(s);
    CHECK(spy.signal_null_count >= 1, "T9-EMB on_signal_update(NULL) fired on disconnect");

    QJS_CdpDestroy(s);
    harness_free(&h);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

static void test_audit_cdp_regressions(void)
{
    /* C-01: Disconnected console_ring purge on context destroy + s->ctx cleared on primary ctx free */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *primary = JS_NewContext(rt);
        JSContext *temp = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;

        harness_init(&h);
        s = QJS_CdpCreate(primary, harness_send_cb, NULL, &h);
        CHECK(s != NULL, "T10-C01 QJS_CdpCreate");
        /* Emit console entry referencing primary while disconnected, then destroy primary. */
        {
            JSValue null_obj = eval_ok(primary, "Object.create(null)", "c01_obj.js");
            QJS_CdpEmitConsoleAPI(s, "log", 1, &null_obj);
            JS_FreeValue(primary, null_obj);
        }
        JS_FreeContext(primary);
        JS_RunGC(rt);

        /* Reconnect after primary ctx was destroyed: Runtime.enable must not UAF console_ring,
         * and HeapProfiler commands must fail gracefully instead of dereferencing freed s->ctx. */
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T10-C01 connect after primary ctx destroyed");
        resp = dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL,
              "T10-C01 Runtime.enable replays purged console_ring safely");
        resp =
            dispatch_and_get(s, &h, 2, "{\"id\":2,\"method\":\"HeapProfiler.takeHeapSnapshot\"}");
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
              "T10-C01 HeapProfiler.takeHeapSnapshot errors cleanly on NULL s->ctx");
        resp = dispatch_and_get(
            s, &h, 3,
            "{\"id\":3,\"method\":\"HeapProfiler.getObjectByHeapObjectId\",\"params\":{\"objectId\":\"1\"}}");
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
              "T10-C01 HeapProfiler.getObjectByHeapObjectId errors cleanly on NULL s->ctx");

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(temp);
        JS_FreeRuntime(rt);
    }

    /* S-02 + F-06: CallArgument BigInt no-eval, >94-digit BigInt preview, returnByValue array */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;
        char oid[64] = {0};

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, NULL, &h);
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T10-S02 connect");
        resp = dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T10-S02 Runtime.enable");

        /* Create a target object to callFunctionOn. */
        resp = dispatch_and_get(
            s, &h, 2,
            "{\"id\":2,\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":\"({ok:1})\"}}");
        CHECK(resp != NULL, "T10-S02 eval target obj");
        {
            const char *p = strstr(resp, "\"objectId\":\"");
            CHECK(p != NULL, "T10-S02 objectId found");
            if (p) {
                p += 12;
                size_t k = 0;
                while (*p && *p != '"' && k + 1 < sizeof(oid))
                    oid[k++] = *p++;
                oid[k] = '\0';
            }
        }

        /* Malicious unserializableValue ending in 'n' must be rejected with ZERO side effects. */
        {
            char req[512];
            snprintf(
                req, sizeof(req),
                "{\"id\":3,\"method\":\"Runtime.callFunctionOn\",\"params\":{"
                "\"objectId\":\"%s\",\"functionDeclaration\":\"function(x){return String(x);}\","
                "\"arguments\":[{\"unserializableValue\":\"globalThis.__s02_pwn=1;0n\"}]}}",
                oid);
            resp = dispatch_and_get(s, &h, 3, req);
            CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
                  "T10-S02 malicious unserializableValue rejected");
            JSValue chk = eval_ok(ctx, "typeof globalThis.__s02_pwn === 'undefined'", "s02_chk.js");
            CHECK(JS_ToBool(ctx, chk) == 1, "T10-S02 no eval side effect executed");
            JS_FreeValue(ctx, chk);
        }

        /* Legitimate BigInt literal parses cleanly without eval. */
        {
            char req[512];
            snprintf(
                req, sizeof(req),
                "{\"id\":4,\"method\":\"Runtime.callFunctionOn\",\"params\":{"
                "\"objectId\":\"%s\",\"functionDeclaration\":\"function(x){return (x+1n).toString();}\","
                "\"arguments\":[{\"unserializableValue\":\"123456789012345678901234567890n\"}]}}",
                oid);
            resp = dispatch_and_get(s, &h, 4, req);
            CHECK(resp != NULL && strstr(resp, "123456789012345678901234567891") != NULL,
                  "T10-S02 valid BigInt unserializableValue works");
        }

        /* F-06: >94-digit BigInt ObjectPreview retains trailing '...n'. */
        resp =
            dispatch_and_get(s, &h, 5,
                             "{\"id\":5,\"method\":\"Runtime.evaluate\",\"params\":{"
                             "\"expression\":\"({big: 10n ** 120n})\",\"generatePreview\":true}}");
        CHECK(resp != NULL && strstr(resp, "...n\"") != NULL,
              "T10-F06 >94-digit BigInt preview preserves '...n' suffix");

        /* F-06: returnByValue on array containing function and symbol maps them to null. */
        resp = dispatch_and_get(
            s, &h, 6,
            "{\"id\":6,\"method\":\"Runtime.evaluate\",\"params\":{"
            "\"expression\":\"[1, function(){}, Symbol('x'), 2]\",\"returnByValue\":true}}");
        CHECK(resp != NULL && strstr(resp, "\"value\":[1,null,null,2]") != NULL,
              "T10-F06 returnByValue array maps function/symbol to null");

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* P1 CDP lifecycle: standby session alive & destroyed must not clobber active session's
     * executionContextDestroyed callbacks, while standby still clears its ctx if primary frees. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *main_ctx = JS_NewContext(rt);
        MemHarness ha, hb, hc;
        QJSCdpSession *active, *standby, *standby2;
        const char *resp;
        JSContext *extra;

        harness_init(&ha);
        harness_init(&hb);
        harness_init(&hc);

        active = QJS_CdpCreate(main_ctx, harness_send_cb, NULL, &ha);
        CHECK(active != NULL, "T10-P1 active session created");
        CHECK(QJS_CdpOnClientConnected(active) == 0, "T10-P1 active connected");
        resp = dispatch_and_get(active, &ha, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");
        CHECK(resp != NULL && strstr(resp, "\"error\":") == NULL, "T10-P1 Runtime.enable ok");

        /* Phase 0: baseline active session observes extra context create + destroy. */
        harness_clear_msgs(&ha);
        extra = JS_NewContext(rt);
        CHECK(extra != NULL, "T10-P1 baseline extra ctx");
        JS_FreeContext(extra);
        JS_RunGC(rt);
        CHECK(harness_find_event(&ha, "Runtime.executionContextCreated") != NULL &&
                  harness_find_event(&ha, "Runtime.executionContextDestroyed") != NULL,
              "T10-P1 baseline active sees created + destroyed");

        /* Phase 1: create unconnected standby B; while B is ALIVE, active A must still see both. */
        standby = QJS_CdpCreate(main_ctx, harness_send_cb, NULL, &hb);
        CHECK(standby != NULL, "T10-P1 standby B created");
        harness_clear_msgs(&ha);
        harness_clear_msgs(&hb);
        extra = JS_NewContext(rt);
        CHECK(extra != NULL, "T10-P1 standby-alive extra ctx");
        JS_FreeContext(extra);
        JS_RunGC(rt);
        CHECK(harness_find_event(&ha, "Runtime.executionContextCreated") != NULL &&
                  harness_find_event(&ha, "Runtime.executionContextDestroyed") != NULL,
              "T10-P1 while standby B is alive, active A still sees created + destroyed");
        CHECK(hb.count == 0, "T10-P1 unconnected standby B emits no events");

        /* Phase 2: destroy standby B; active A must STILL see created + destroyed. */
        QJS_CdpDestroy(standby);
        harness_clear_msgs(&ha);
        extra = JS_NewContext(rt);
        CHECK(extra != NULL, "T10-P1 after-standby-destroy extra ctx");
        JS_FreeContext(extra);
        JS_RunGC(rt);
        CHECK(harness_find_event(&ha, "Runtime.executionContextCreated") != NULL &&
                  harness_find_event(&ha, "Runtime.executionContextDestroyed") != NULL,
              "T10-P1 after standby B destroyed, active A still sees created + destroyed");

        /* Phase 3: >8 concurrent standby sessions (12 total) still all receive destroy
         * notifications with zero allocation, and standby C clears its primary ctx on free. */
        {
            QJSCdpSession *many[11];
            MemHarness hm[11];
            int k;
            for (k = 0; k < 11; k++) {
                harness_init(&hm[k]);
                many[k] = QJS_CdpCreate(main_ctx, harness_send_cb, NULL, &hm[k]);
                CHECK(many[k] != NULL, "T10-P1 many standby session created");
            }
            harness_clear_msgs(&ha);
            extra = JS_NewContext(rt);
            CHECK(extra != NULL, "T10-P1 12-listener extra ctx");
            JS_FreeContext(extra);
            JS_RunGC(rt);
            CHECK(harness_find_event(&ha, "Runtime.executionContextCreated") != NULL &&
                      harness_find_event(&ha, "Runtime.executionContextDestroyed") != NULL,
                  "T10-P1 active A receives events with 12 registered listeners");

            standby2 = many[10];
            QJS_CdpOnClientDisconnected(active);
            QJS_CdpDestroy(active);
            JS_FreeContext(main_ctx);
            JS_RunGC(rt);
            CHECK(QJS_CdpOnClientConnected(standby2) == 0,
                  "T10-P1 12th listener standby C connects cleanly after primary ctx freed");
            resp = dispatch_and_get(standby2, &hm[10], 2,
                                    "{\"id\":2,\"method\":\"HeapProfiler.takeHeapSnapshot\"}");
            CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
                  "T10-P1 12th listener standby C cleared its primary ctx on free (no UAF)");
            QJS_CdpOnClientDisconnected(standby2);
            for (k = 0; k < 11; k++) {
                QJS_CdpDestroy(many[k]);
                harness_free(&hm[k]);
            }
        }
        harness_free(&ha);
        harness_free(&hb);
        harness_free(&hc);
        JS_FreeRuntime(rt);
    }

#if !defined(__EMSCRIPTEN__) && !defined(__wasi__) && !defined(_WIN32)
    /* F-05: 127.0.0.2 loopback binding accepts Host: 127.0.0.2:<port> with 200 OK. */
    {
        CHECK(test_net_init() == 0, "T10-F05 net init");
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;
        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.2";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        if (s != NULL) {
            uint16_t port = QJS_CdpGetBoundPort(s);
            int fd = socket(AF_INET, SOCK_STREAM, 0);
            struct sockaddr_in sa;
            memset(&sa, 0, sizeof(sa));
            sa.sin_family = AF_INET;
            sa.sin_port = htons(port);
            inet_pton(AF_INET, "127.0.0.2", &sa.sin_addr);
            if (fd >= 0 && connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
                char req[256], resp[1024];
                int n;
                snprintf(req, sizeof(req),
                         "GET /json/version HTTP/1.1\r\nHost: 127.0.0.2:%" PRIu16 "\r\n\r\n", port);
                (void)send(fd, req, strlen(req), 0);
                n = (int)recv(fd, resp, sizeof(resp) - 1, 0);
                if (n > 0) {
                    resp[n] = '\0';
                    CHECK(strstr(resp, "200 OK") != NULL,
                          "T10-F05 Host: 127.0.0.2 accepted 200 OK");
                }
            }
            if (fd >= 0)
                close(fd);
            QJS_CdpStopServer(s);
        }
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        test_net_cleanup();
    }
#endif
}

/* ============================================================================
 * Test 11: 2026-12-11 Audit Regressions (SEC-1, SEC-2, BUG-1, BUG-2, BUG-3)
 * ============================================================================ */

static void test_audit_2026_12_11_regressions(void)
{
    /* BUG-1, BUG-2, BUG-3: Protocol & RemoteObject regressions (also runs on WASI). */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;
        char oid[128], sid[64], cmd[512];
        JSValue r;

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
        CHECK(s != NULL && QJS_CdpOnClientConnected(s) == 0, "T11 connect");
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");
        (void)dispatch_and_get(s, &h, 2, "{\"id\":2,\"method\":\"Debugger.enable\"}");

        /* BUG-1: accessorPropertiesOnly:true must NOT expose prototype getter shadowed by own data prop. */
        harness_clear_msgs(&h);
        r = eval_ok(ctx,
                    "const __p = { get x() { return 1; }, get y() { return 2; } };"
                    "const __o = Object.create(__p);"
                    "Object.defineProperty(__o, 'x', { value: 42, enumerable: true, "
                    "configurable: true, writable: true });"
                    "globalThis.__t11_obj = __o;",
                    "t11_bug1.js");
        JS_FreeValue(ctx, r);
        {
            const char *ev = harness_find_event(&h, "Debugger.scriptParsed");
            CHECK(ev != NULL && extract_json_field_str(ev, "scriptId", sid, sizeof(sid)),
                  "T11 scriptParsed id");
        }
        resp = dispatch_and_get(s, &h, 3,
                                "{\"id\":3,\"method\":\"Runtime.evaluate\","
                                "\"params\":{\"expression\":\"globalThis.__t11_obj\"}}");
        CHECK(resp != NULL && extract_json_field_str(resp, "objectId", oid, sizeof(oid)),
              "T11 BUG-1 objectId");
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":4,\"method\":\"Runtime.getProperties\","
                 "\"params\":{\"objectId\":\"%s\",\"ownProperties\":false,"
                 "\"accessorPropertiesOnly\":true}}",
                 oid);
        resp = dispatch_and_get(s, &h, 4, cmd);
        CHECK(resp != NULL && strstr(resp, "\"name\":\"y\"") != NULL &&
                  strstr(resp, "\"name\":\"x\"") == NULL,
              "T11 BUG-1 own data property shadows prototype accessor");

        /* BUG-2: INT_MAX lineNumber/columnNumber must return -32602 without signed overflow UB. */
        resp = dispatch_and_get(s, &h, 5,
                                "{\"id\":5,\"method\":\"Debugger.setBreakpointByUrl\","
                                "\"params\":{\"url\":\"t11_bug1.js\",\"lineNumber\":2147483647}}");
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T11 BUG-2 setBreakpointByUrl rejects INT_MAX lineNumber");
        resp = dispatch_and_get(
            s, &h, 6,
            "{\"id\":6,\"method\":\"Debugger.setBreakpointByUrl\","
            "\"params\":{\"url\":\"t11_bug1.js\",\"lineNumber\":0,\"columnNumber\":2147483647}}");
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T11 BUG-2 setBreakpointByUrl rejects INT_MAX columnNumber");
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":7,\"method\":\"Debugger.setBreakpoint\","
                 "\"params\":{\"location\":{\"scriptId\":\"%s\",\"lineNumber\":2147483647}}}",
                 sid);
        resp = dispatch_and_get(s, &h, 7, cmd);
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T11 BUG-2 setBreakpoint rejects INT_MAX lineNumber");
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":8,\"method\":\"Debugger.getPossibleBreakpoints\","
                 "\"params\":{\"start\":{\"scriptId\":\"%s\",\"lineNumber\":2147483647}}}",
                 sid);
        resp = dispatch_and_get(s, &h, 8, cmd);
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T11 BUG-2 getPossibleBreakpoints rejects INT_MAX start.lineNumber");
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":9,\"method\":\"Debugger.getPossibleBreakpoints\","
                 "\"params\":{\"start\":{\"scriptId\":\"%s\",\"lineNumber\":-1}}}",
                 sid);
        resp = dispatch_and_get(s, &h, 9, cmd);
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T11 BUG-2 getPossibleBreakpoints rejects negative start.lineNumber");
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":10,\"method\":\"Debugger.getPossibleBreakpoints\","
                 "\"params\":{\"start\":{\"scriptId\":\"%s\",\"lineNumber\":0},"
                 "\"end\":{\"scriptId\":\"%s\",\"lineNumber\":2147483647}}}",
                 sid, sid);
        resp = dispatch_and_get(s, &h, 10, cmd);
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T11 BUG-2 getPossibleBreakpoints rejects INT_MAX end.lineNumber");

        /* BUG-3: Frozen console / non-writable globalThis.console must not leak pending exception. */
        r = eval_ok(ctx,
                    "Object.defineProperty(globalThis, 'console', {"
                    "  value: Object.freeze({ log() {} }), writable: false, configurable: false"
                    "});",
                    "t11_bug3a.js");
        JS_FreeValue(ctx, r);
        CHECK(QJS_CdpInstallConsoleHooks(s, QJS_CDP_CONSOLE_WRAP_EXISTING |
                                                QJS_CDP_CONSOLE_INSTALL_MISSING) == 0,
              "T11 BUG-3a install on frozen console succeeds");
        CHECK(!JS_HasException(ctx), "T11 BUG-3a no leaked exception on frozen console");

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* BUG-3b: Non-writable non-object globalThis.console must not leak pending exception. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        JSValue r = eval_ok(ctx,
                            "Object.defineProperty(globalThis, 'console', {"
                            "  value: 123, writable: false, configurable: false"
                            "});",
                            "t11_bug3b.js");
        JS_FreeValue(ctx, r);
        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
        CHECK(QJS_CdpInstallConsoleHooks(s, QJS_CDP_CONSOLE_WRAP_EXISTING |
                                                QJS_CDP_CONSOLE_INSTALL_MISSING) == 0,
              "T11 BUG-3b install on non-writable globalThis.console");
        CHECK(!JS_HasException(ctx),
              "T11 BUG-3b no leaked exception on non-writable globalThis.console");
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

#if !defined(__EMSCRIPTEN__) && !defined(__wasi__)
    /* SEC-1 & SEC-2: Live loopback HTTP server security tests (NUL bypass, dup Host, idle reap). */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        QJSCdpServerOptions opts;
        QJSCdpSession *s;
        uint16_t port;
        const char *uuid;

        CHECK(test_net_init() == 0, "T11 net init");
        QJS_CdpServerOptionsInit(&opts);
        opts.host = "127.0.0.1";
        opts.port = 0;
        opts.silent_banner = 1;
        s = QJS_CdpStartServer(ctx, &opts);
        CHECK(s != NULL, "T11 server started");
        if (s != NULL) {
            port = QJS_CdpGetBoundPort(s);
            uuid = QJS_CdpGetUuid(s);

            /* SEC-1a: Embedded NUL byte before forbidden Origin must return 400 (NOT 101!). */
            {
                test_sock_t sock = test_connect_v4("127.0.0.1", port);
                CHECK(sock != TEST_INVALID_SOCK, "T11 SEC-1a connect");
                if (sock != TEST_INVALID_SOCK) {
                    char req[512];
                    char resp[512];
                    int n1 = snprintf(req, sizeof(req),
                                      "GET /%s HTTP/1.1\r\n"
                                      "Host: 127.0.0.1:%" PRIu16 "\r\n"
                                      "Upgrade: websocket\r\n"
                                      "Connection: Upgrade\r\n"
                                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                                      "X-Pad: ",
                                      uuid, port);
                    int n2;
                    size_t total;
                    req[n1] = '\0';
                    n2 = snprintf(req + n1 + 1, sizeof(req) - (size_t)(n1 + 1),
                                  "\r\nOrigin: https://evil.example\r\n\r\n");
                    total = (size_t)n1 + 1u + (size_t)n2;
                    CHECK(test_send_all(sock, (const uint8_t *)req, total) == 0, "T11 SEC-1a send");
                    {
#if defined(_WIN32)
                        int nr = g_tws2.recv(sock, resp, (int)(sizeof(resp) - 1), 0);
#else
                        int nr = (int)recv(sock, resp, sizeof(resp) - 1, 0);
#endif
                        CHECK(nr > 0, "T11 SEC-1a recv");
                        if (nr > 0) {
                            resp[nr] = '\0';
                            CHECK(strstr(resp, "400 Bad Request") != NULL &&
                                      strstr(resp, "101 Switching Protocols") == NULL,
                                  "T11 SEC-1a embedded NUL rejected with 400");
                        }
                    }
                    test_close(sock);
                }
            }

            /* SEC-1b: Duplicate Host headers must return 400 Bad Request. */
            {
                char req[256], resp[512];
                int nr;
                snprintf(req, sizeof(req),
                         "GET /json/version HTTP/1.1\r\n"
                         "Host: evil.example\r\n"
                         "Host: 127.0.0.1:%" PRIu16 "\r\n\r\n",
                         port);
                nr = test_http_exchange(port, req, resp, sizeof(resp));
                CHECK(nr > 0 && strstr(resp, "400 Bad Request") != NULL &&
                          strstr(resp, "200 OK") == NULL,
                      "T11 SEC-1b duplicate Host rejected with 400");
            }

            /* SEC-2: 8 idle slowloris sockets must be reaped after idle timeout so 9th succeeds. */
            {
                test_sock_t idle[8];
                int k;
                for (k = 0; k < 8; k++) {
                    idle[k] = test_connect_v4("127.0.0.1", port);
                    CHECK(idle[k] != TEST_INVALID_SOCK, "T11 SEC-2 idle connect");
                }
                test_sleep_ms(5300);
                {
                    char req[256], resp[1024];
                    int nr;
                    snprintf(req, sizeof(req),
                             "GET /json/version HTTP/1.1\r\nHost: 127.0.0.1:%" PRIu16 "\r\n\r\n",
                             port);
                    nr = test_http_exchange(port, req, resp, sizeof(resp));
                    CHECK(nr > 0 && strstr(resp, "200 OK") != NULL,
                          "T11 SEC-2 9th client gets 200 OK after idle slots reaped");
                }
                for (k = 0; k < 8; k++) {
                    if (idle[k] != TEST_INVALID_SOCK)
                        test_close(idle[k]);
                }
            }

            QJS_CdpStopServer(s);
        }
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        test_net_cleanup();
    }
#endif
}

/* ============================================================================
 * Test 12: 2026-12-12 Audit Regressions (QJT-1212-02, QJT-1212-03, QJT-1212-04)
 * ============================================================================ */

static void test_audit_2026_12_12_regressions(void)
{
    /* QJT-1212-02 (float-cast-overflow in cdp_json_get_i64) & QJT-1212-04 (-0 preservation). */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;
        char oid[128], sid[64], cmd[512];
        JSValue r;

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, harness_pump_cb, &h);
        CHECK(s != NULL && QJS_CdpOnClientConnected(s) == 0, "T12 connect");
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");
        (void)dispatch_and_get(s, &h, 2, "{\"id\":2,\"method\":\"Debugger.enable\"}");
        (void)dispatch_and_get(s, &h, 3, "{\"id\":3,\"method\":\"Profiler.enable\"}");

        harness_clear_msgs(&h);
        r = eval_ok(ctx, "globalThis.__t12 = {};\n", "t12_script.js");
        JS_FreeValue(ctx, r);
        {
            const char *ev = harness_find_event(&h, "Debugger.scriptParsed");
            CHECK(ev != NULL && extract_json_field_str(ev, "scriptId", sid, sizeof(sid)),
                  "T12 scriptParsed id");
        }

        /* QJT-1212-02: Out-of-range doubles (1e30, -1e30, 1e500) must saturate cleanly without
         * UBSan float-cast-overflow when converted via cdp_json_get_i64 / cdp_json_get_int. */
        resp = dispatch_and_get(s, &h, 4,
                                "{\"id\":4,\"method\":\"Debugger.setBreakpointByUrl\","
                                "\"params\":{\"url\":\"t12_script.js\",\"lineNumber\":1e30}}");
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T12 QJT-1212-02 setBreakpointByUrl rejects 1e30 lineNumber cleanly");
        resp = dispatch_and_get(s, &h, 5,
                                "{\"id\":5,\"method\":\"Debugger.setBreakpointByUrl\","
                                "\"params\":{\"url\":\"t12_script.js\",\"lineNumber\":-1e30}}");
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T12 QJT-1212-02 setBreakpointByUrl rejects -1e30 lineNumber cleanly");
        resp = dispatch_and_get(s, &h, 6,
                                "{\"id\":6,\"method\":\"Debugger.setBreakpointByUrl\","
                                "\"params\":{\"url\":\"t12_script.js\",\"lineNumber\":1e500}}");
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T12 QJT-1212-02 setBreakpointByUrl rejects 1e500 (Inf) lineNumber cleanly");
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":7,\"method\":\"Debugger.getPossibleBreakpoints\","
                 "\"params\":{\"start\":{\"scriptId\":\"%s\",\"lineNumber\":1e30}}}",
                 sid);
        resp = dispatch_and_get(s, &h, 7, cmd);
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T12 QJT-1212-02 getPossibleBreakpoints rejects 1e30 cleanly");
        resp = dispatch_and_get(s, &h, 8,
                                "{\"id\":8,\"method\":\"Profiler.setSamplingInterval\","
                                "\"params\":{\"interval\":1e30}}");
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL,
              "T12 QJT-1212-02 Profiler.setSamplingInterval handles 1e30 cleanly");
        resp = dispatch_and_get(s, &h, 9,
                                "{\"id\":9,\"method\":\"Profiler.setSamplingInterval\","
                                "\"params\":{\"interval\":-1e30}}");
        CHECK(resp != NULL && strstr(resp, "-32602") != NULL,
              "T12 QJT-1212-02 Profiler.setSamplingInterval rejects -1e30 cleanly");

        /* QJT-1212-04: JSON -0 must preserve negative zero in Runtime.callFunctionOn arguments,
         * while +0 remains +0 and integer parameters still accept -0 as 0. */
        resp = dispatch_and_get(s, &h, 10,
                                "{\"id\":10,\"method\":\"Runtime.evaluate\","
                                "\"params\":{\"expression\":\"globalThis.__t12\"}}");
        CHECK(resp != NULL && extract_json_field_str(resp, "objectId", oid, sizeof(oid)),
              "T12 QJT-1212-04 objectId");
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":11,\"method\":\"Runtime.callFunctionOn\","
                 "\"params\":{\"objectId\":\"%s\","
                 "\"functionDeclaration\":\"function(x) { return Object.is(x, -0); }\","
                 "\"arguments\":[{\"value\":-0}],\"returnByValue\":true}}",
                 oid);
        resp = dispatch_and_get(s, &h, 11, cmd);
        CHECK(resp != NULL && strstr(resp, "\"value\":true") != NULL,
              "T12 QJT-1212-04 JSON -0 preserved as JS -0");
        snprintf(cmd, sizeof(cmd),
                 "{\"id\":12,\"method\":\"Runtime.callFunctionOn\","
                 "\"params\":{\"objectId\":\"%s\","
                 "\"functionDeclaration\":\"function(x) { return Object.is(x, -0); }\","
                 "\"arguments\":[{\"value\":0}],\"returnByValue\":true}}",
                 oid);
        resp = dispatch_and_get(s, &h, 12, cmd);
        CHECK(resp != NULL && strstr(resp, "\"value\":false") != NULL,
              "T12 QJT-1212-04 JSON 0 remains JS +0");
        resp = dispatch_and_get(s, &h, 13,
                                "{\"id\":13,\"method\":\"Debugger.setBreakpointByUrl\","
                                "\"params\":{\"url\":\"t12_script.js\",\"lineNumber\":-0}}");
        CHECK(resp != NULL && strstr(resp, "\"breakpointId\"") != NULL,
              "T12 QJT-1212-04 -0 still accepted as integer 0 by cdp_json_get_i64");

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* QJT-1212-03 bonus: HeapProfiler.takeHeapSnapshot with embedder hooks + NULL s->ctx. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *primary = JS_NewContext(rt);
        JSContext *temp = JS_NewContext(rt);
        MemHarness h;
        EmbedderHookSpy spy;
        QJSCdpEmbedderHooks hooks;
        QJSCdpSession *s;
        const char *resp;

        harness_init(&h);
        memset(&spy, 0, sizeof(spy));
        memset(&hooks, 0, sizeof(hooks));
        hooks.struct_size = (uint32_t)sizeof(hooks);
        hooks.should_abort_snapshot = spy_should_abort_snapshot;

        s = QJS_CdpCreate(primary, harness_send_cb, NULL, &h);
        CHECK(s != NULL, "T12-HS QJS_CdpCreate");
        QJS_CdpSetEmbedderHooks(s, &hooks, &spy);
        JS_FreeContext(primary);
        JS_RunGC(rt);

        CHECK(QJS_CdpOnClientConnected(s) == 0, "T12-HS connect after primary ctx destroyed");
        resp =
            dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"HeapProfiler.takeHeapSnapshot\"}");
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
              "T12-HS takeHeapSnapshot with embedder hooks errors cleanly on NULL s->ctx");

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(temp);
        JS_FreeRuntime(rt);
    }
}

extern int cdp_json_extract_top_method(const char *json, size_t len, char *out_buf, size_t out_cap);

static void test_audit_2026_12_14_regressions(void)
{
    /* QJT-1214-01: Console.messageAdded formatting must not leak exceptions on Symbol /
     * null-prototype / throwing toString() objects and must not invoke user toString(). */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;
        const char *ev;
        JSValue r;
        int32_t v = 0;

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, NULL, &h);
        CHECK(s != NULL, "T14-01 QJS_CdpCreate");
        CHECK(QJS_CdpInstallConsoleHooks(s, QJS_CDP_CONSOLE_INSTALL_MISSING |
                                                QJS_CDP_CONSOLE_WRAP_EXISTING) == 0,
              "T14-01 install console hooks");
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T14-01 connect");
        resp = dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Console.enable\"}");
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T14-01 Console.enable");

        harness_clear_msgs(&h);
        r = JS_Eval(
            ctx,
            "globalThis.__toStringCalls = 0;"
            "console.log(Symbol('leak'), Object.create(null), "
            "  { toString() { globalThis.__toStringCalls++; throw new Error('boom'); } }, "
            "  123n, 'ok');"
            "42;",
            strlen("globalThis.__toStringCalls = 0;"
                   "console.log(Symbol('leak'), Object.create(null), "
                   "  { toString() { globalThis.__toStringCalls++; throw new Error('boom'); } }, "
                   "  123n, 'ok');"
                   "42;"),
            "t14_01.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(r), "T14-01 eval with Symbol/null-proto/throwing toString succeeds");
        CHECK(JS_HasException(ctx) == 0,
              "T14-01 no leaked pending exception in JSContext after console.log(Symbol())");
        CHECK(JS_ToInt32(ctx, &v, r) == 0 && v == 42, "T14-01 eval returns 42");
        JS_FreeValue(ctx, r);

        r = JS_Eval(ctx, "globalThis.__toStringCalls", strlen("globalThis.__toStringCalls"),
                    "t14_01_chk.js", JS_EVAL_TYPE_GLOBAL);
        v = -1;
        CHECK(!JS_IsException(r) && JS_ToInt32(ctx, &v, r) == 0 && v == 0,
              "T14-01 user toString() was NOT invoked by Console.messageAdded");
        JS_FreeValue(ctx, r);

        ev = harness_find_event(&h, "Console.messageAdded");
        CHECK(ev != NULL && strstr(ev, "Symbol()") != NULL && strstr(ev, "123n") != NULL &&
                  strstr(ev, "ok") != NULL,
              "T14-01 Console.messageAdded text formatted side-effect-free");

        /* Gate A-1: Runtime.consoleAPICalled formatting Symbol() must NOT throw TypeError via
         * JS_ToString() and must NOT trigger a phantom Debugger.paused exception breakpoint. */
        resp = dispatch_and_get(s, &h, 2, "{\"id\":2,\"method\":\"Runtime.enable\"}");
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T14-01A Runtime.enable");
        resp = dispatch_and_get(s, &h, 3, "{\"id\":3,\"method\":\"Debugger.enable\"}");
        CHECK(resp != NULL && strstr(resp, "\"debuggerId\"") != NULL, "T14-01A Debugger.enable");
        resp = dispatch_and_get(s, &h, 4,
                                "{\"id\":4,\"method\":\"Debugger.setPauseOnExceptions\","
                                "\"params\":{\"state\":\"all\"}}");
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL,
              "T14-01A setPauseOnExceptions(all)");
        harness_clear_msgs(&h);
        r = JS_Eval(ctx, "console.log(Symbol('hello')); 99;",
                    strlen("console.log(Symbol('hello')); 99;"), "t14_01a.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(r), "T14-01A eval with console.log(Symbol) under pause-on-exc");
        CHECK(JS_HasException(ctx) == 0, "T14-01A no pending exception");
        v = -1;
        CHECK(JS_ToInt32(ctx, &v, r) == 0 && v == 99, "T14-01A eval returns 99");
        JS_FreeValue(ctx, r);
        CHECK(harness_count_events(&h, "Debugger.paused") == 0,
              "T14-01A no phantom Debugger.paused on console.log(Symbol())");
        ev = harness_find_event(&h, "Runtime.consoleAPICalled");
        CHECK(ev != NULL && strstr(ev, "\"type\":\"symbol\"") != NULL &&
                  strstr(ev, "\"description\":\"Symbol()\"") != NULL,
              "T14-01A Runtime.consoleAPICalled formats Symbol without JS_ToString");

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* QJT-1214-02 (+ sibling cdp_parse_call_frame_id): uint64_t overflow in obj:<id> / cf:<id>
     * must be rejected instead of wrapping modulo 2^64 onto obj:1 / cf:1:0. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, NULL, &h);
        CHECK(s != NULL, "T14-02 QJS_CdpCreate");
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T14-02 connect");
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Runtime.enable\"}");
        resp = dispatch_and_get(s, &h, 2,
                                "{\"id\":2,\"method\":\"Runtime.evaluate\","
                                "\"params\":{\"expression\":\"({sentinel: 777})\"}}");
        CHECK(resp != NULL && strstr(resp, "\"objectId\":\"obj:1\"") != NULL,
              "T14-02 created obj:1");

        /* 2^64 + 1 = 18446744073709551617 must NOT wrap to obj:1 */
        resp = dispatch_and_get(s, &h, 3,
                                "{\"id\":3,\"method\":\"Runtime.getProperties\","
                                "\"params\":{\"objectId\":\"obj:18446744073709551617\"}}");
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL &&
                  strstr(resp, "sentinel") == NULL,
              "T14-02 overflow objectId rejected with error (no wrap to obj:1)");

        /* releaseObject with overflow ID must NOT release obj:1 */
        resp = dispatch_and_get(s, &h, 4,
                                "{\"id\":4,\"method\":\"Runtime.releaseObject\","
                                "\"params\":{\"objectId\":\"obj:18446744073709551617\"}}");
        CHECK(resp != NULL && strstr(resp, "\"result\":{}") != NULL, "T14-02 releaseObject ack");
        resp = dispatch_and_get(s, &h, 5,
                                "{\"id\":5,\"method\":\"Runtime.getProperties\","
                                "\"params\":{\"objectId\":\"obj:1\"}}");
        CHECK(resp != NULL && strstr(resp, "\"sentinel\"") != NULL,
              "T14-02 obj:1 still intact after overflow releaseObject");

        /* Sibling: overflow callFrameId cf:<2^64+1>:0 must be rejected */
        resp = dispatch_and_get(s, &h, 6,
                                "{\"id\":6,\"method\":\"Debugger.evaluateOnCallFrame\","
                                "\"params\":{\"callFrameId\":\"cf:18446744073709551617:0\","
                                "\"expression\":\"1+1\"}}");
        CHECK(resp != NULL && strstr(resp, "\"error\":") != NULL,
              "T14-02 sibling overflow callFrameId rejected");

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* QJT-1214-03: Runtime.enable must not duplicate Console.messageAdded, and Console.enable
     * must replay buffered console entries. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *ev;
        int console_msgs;
        int runtime_msgs;

        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, NULL, &h);
        CHECK(s != NULL, "T14-03 QJS_CdpCreate");
        CHECK(QJS_CdpInstallConsoleHooks(s, QJS_CDP_CONSOLE_INSTALL_MISSING |
                                                QJS_CDP_CONSOLE_WRAP_EXISTING) == 0,
              "T14-03 install console hooks");

        /* Part A: pre-connect log replayed when Console.enable is called alone */
        {
            JSValue r = JS_Eval(ctx, "console.log('buffered_before_connect');",
                                strlen("console.log('buffered_before_connect');"), "t14_03a.js",
                                JS_EVAL_TYPE_GLOBAL);
            JS_FreeValue(ctx, r);
        }
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T14-03 connect");
        harness_clear_msgs(&h);
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Console.enable\"}");
        console_msgs = harness_count_events(&h, "Console.messageAdded");
        runtime_msgs = harness_count_events(&h, "Runtime.consoleAPICalled");
        ev = harness_find_event(&h, "Console.messageAdded");
        CHECK(console_msgs == 1 && runtime_msgs == 0 && ev != NULL &&
                  strstr(ev, "buffered_before_connect") != NULL,
              "T14-03 Console.enable replays pre-connect console ring exactly once");

        /* Part B: live log while Console enabled, then Runtime.enable must NOT re-emit
         * Console.messageAdded */
        {
            JSValue r = JS_Eval(ctx, "console.log('live_while_console_on');",
                                strlen("console.log('live_while_console_on');"), "t14_03b.js",
                                JS_EVAL_TYPE_GLOBAL);
            JS_FreeValue(ctx, r);
        }
        harness_clear_msgs(&h);
        (void)dispatch_and_get(s, &h, 2, "{\"id\":2,\"method\":\"Runtime.enable\"}");
        console_msgs = harness_count_events(&h, "Console.messageAdded");
        runtime_msgs = harness_count_events(&h, "Runtime.consoleAPICalled");
        CHECK(
            console_msgs == 0 && runtime_msgs == 2,
            "T14-03 Runtime.enable replays Runtime.consoleAPICalled (2) without duplicating Console.messageAdded (0)");

        /* Gate B-2: repeated Console.enable / Runtime.enable while already enabled are idempotent */
        harness_clear_msgs(&h);
        (void)dispatch_and_get(s, &h, 3, "{\"id\":3,\"method\":\"Console.enable\"}");
        (void)dispatch_and_get(s, &h, 4, "{\"id\":4,\"method\":\"Runtime.enable\"}");
        CHECK(harness_count_events(&h, "Console.messageAdded") == 0 &&
                  harness_count_events(&h, "Runtime.consoleAPICalled") == 0,
              "T14-03B repeated Console.enable / Runtime.enable do not re-replay ring");

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }

    /* QJT-1214-05: cdp_json_extract_top_method decodes printable ASCII \uXXXX escapes and
     * rejects overlong strings instead of silently truncating. */
    {
        char out[32];
        char small[15];
        const char *m_pause = "{\"id\":1,\"method\":\"Debugger.\\u0070ause\"}";
        const char *m_term = "{\"id\":2,\"method\":\"Runtime.\\u0074erminateExecution\"}";
        const char *m_ctrl = "{\"id\":3,\"method\":\"Debugger.\\u0000pause\"}";
        const char *m_nonascii = "{\"id\":4,\"method\":\"Debugger.\\u4e2d\"}";
        const char *m_overlong = "{\"id\":5,\"method\":\"Debugger.pauseExtra\"}";

        CHECK(cdp_json_extract_top_method(m_pause, strlen(m_pause), out, sizeof(out)) == 1 &&
                  strcmp(out, "Debugger.pause") == 0,
              "T14-05 decodes ASCII \\u0070 in Debugger.pause");
        CHECK(cdp_json_extract_top_method(m_term, strlen(m_term), out, sizeof(out)) == 1 &&
                  strcmp(out, "Runtime.terminateExecution") == 0,
              "T14-05 decodes ASCII \\u0074 in Runtime.terminateExecution");
        CHECK(cdp_json_extract_top_method(m_ctrl, strlen(m_ctrl), out, sizeof(out)) == 0 &&
                  out[0] == '\0',
              "T14-05 control char \\u0000 bails out cleanly");
        CHECK(cdp_json_extract_top_method(m_nonascii, strlen(m_nonascii), out, sizeof(out)) == 0 &&
                  out[0] == '\0',
              "T14-05 non-ASCII \\u4e2d bails out cleanly");
        /* small has cap=15 (max 14 chars = strlen("Debugger.pause")); "Debugger.pauseExtra"
         * must return 0 rather than silently truncating to "Debugger.pause" */
        CHECK(cdp_json_extract_top_method(m_overlong, strlen(m_overlong), small, sizeof(small)) ==
                      0 &&
                  small[0] == '\0',
              "T14-05 overlong method returns 0 instead of truncating to Debugger.pause");
        /* Gate B-1: raw unescaped control byte (embedded NUL) and non-ASCII byte rejected */
        {
            static const char m_raw_nul[] = "{\"method\":\"Runtime.terminateExecution\0junk\"}";
            static const char m_raw_nonascii[] = "{\"method\":\"Debugger.\xC3\xA9\"}";
            CHECK(cdp_json_extract_top_method(m_raw_nul, sizeof(m_raw_nul) - 1, out, sizeof(out)) ==
                          0 &&
                      out[0] == '\0',
                  "T14-05B raw embedded NUL in method bails out cleanly");
            CHECK(cdp_json_extract_top_method(m_raw_nonascii, sizeof(m_raw_nonascii) - 1, out,
                                              sizeof(out)) == 0 &&
                      out[0] == '\0',
                  "T14-05B raw non-ASCII byte in method bails out cleanly");
        }
    }
}

static void test_audit_2026_12_15_regressions(void)
{
    /* QJT-1215-01: QJS_DebugRegexMatch must size capture buffer via lre_get_alloc_count
     * (including quantifier register slots), not lre_get_capture_count * 2. */
    {
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = JS_NewContext(rt);
        MemHarness h;
        QJSCdpSession *s;
        const char *resp;
        /* 15 explicit capture groups -> capture_count=16 (32 slots) + bounded quantifier register
         * -> alloc_count=33 > 32 (stack_cap boundary). */
        const char *stack_pat = "(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)(k)(l)(m)(n)(o)(?:x|y){2,5}";
        const char *stack_utf16_pat =
            "(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)(k)(l)(m)(n)(o)(?:x|y){2,5}\xC3\xA9";
        /* 17 explicit capture groups -> capture_count=18 (36 slots, heap path) + quantifier
         * registers -> alloc_count > capture_count * 2 (heap buffer boundary). */
        const char *heap_pat =
            "(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)(k)(l)(m)(n)(o)(p)(q)(?:(?:x|y){1,3}){2,4}";

        CHECK(QJS_DebugRegexMatch(ctx, stack_pat, "abcdefghijklmnoxx") == 1,
              "T15-01 stack boundary regex matches without stack-buffer-overflow");
        CHECK(QJS_DebugRegexMatch(ctx, stack_pat, "abcdefghijklmnozz") == 0,
              "T15-01 stack boundary regex rejects non-match cleanly");
        CHECK(QJS_DebugRegexMatch(ctx, stack_utf16_pat, "abcdefghijklmnoxy\xC3\xA9") == 1,
              "T15-01 stack boundary UTF-16 regex matches without overflow");
        CHECK(QJS_DebugRegexMatch(ctx, heap_pat, "abcdefghijklmnopqxyx") == 1,
              "T15-01 heap boundary regex matches without heap-buffer-overflow");
        CHECK(QJS_DebugRegexMatch(ctx, heap_pat, "abcdefghijklmnopqzzz") == 0,
              "T15-01 heap boundary regex rejects non-match cleanly");

        /* End-to-end CDP Debugger.setBreakpointByUrl with urlRegex exercising both paths. */
        harness_init(&h);
        s = QJS_CdpCreate(ctx, harness_send_cb, NULL, &h);
        CHECK(s != NULL, "T15-01 QJS_CdpCreate");
        CHECK(QJS_CdpOnClientConnected(s) == 0, "T15-01 connect");
        (void)dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Debugger.enable\"}");
        resp = dispatch_and_get(
            s, &h, 2,
            "{\"id\":2,\"method\":\"Debugger.setBreakpointByUrl\",\"params\":{\"lineNumber\":0,"
            "\"urlRegex\":\"(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)(k)(l)(m)(n)(o)(?:x|y){2,5}\"}}");
        CHECK(resp && strstr(resp, "\"breakpointId\"") != NULL,
              "T15-01 setBreakpointByUrl accepts stack-boundary urlRegex");
        resp = dispatch_and_get(
            s, &h, 3,
            "{\"id\":3,\"method\":\"Debugger.setBreakpointByUrl\",\"params\":{\"lineNumber\":0,"
            "\"urlRegex\":\"(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)(k)(l)(m)(n)(o)(p)(q)(?:(?:x|y){1,3}){2,4}\"}}");
        CHECK(resp && strstr(resp, "\"breakpointId\"") != NULL,
              "T15-01 setBreakpointByUrl accepts heap-boundary urlRegex");
        (void)dispatch_and_get(
            s, &h, 4,
            "{\"id\":4,\"method\":\"Debugger.setSkipAllPauses\",\"params\":{\"skip\":true}}");
        {
            JSValue r1 = JS_Eval(ctx, "1 + 2;", 6, "abcdefghijklmnoxx", JS_EVAL_TYPE_GLOBAL);
            JSValue r2 = JS_Eval(ctx, "3 + 4;", 6, "abcdefghijklmnopqxyx", JS_EVAL_TYPE_GLOBAL);
            CHECK(!JS_IsException(r1) && !JS_IsException(r2),
                  "T15-01 eval scripts matching stack/heap urlRegex succeed cleanly");
            JS_FreeValue(ctx, r1);
            JS_FreeValue(ctx, r2);
        }

        QJS_CdpOnClientDisconnected(s);
        QJS_CdpDestroy(s);
        harness_free(&h);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
}

/* P2-1: CDP Debugger pause inside freshly materialized QBC v2 closure (debugger; statement) +
 * Profiler.start/stop CPU sampling across freshly materialized QBC v2 closures with
 * QJS_SetImmutableSource. (Note: deserialized .qbc / QBC v2 scriptParsed & deferred
 * setBreakpointByUrl binding is tracked separately; see test_debugger_bytecode.py.) */
static void test_lazy_qbc_v2_cdp_debugger_and_profiler(void)
{
    static const char kLazyCdpSrc[] =
        "function coldDbgTarget(x) {\n"
        "  debugger;\n"
        "  return x + 22;\n"
        "}\n"
        "function coldProfileTarget() {\n"
        "  if (__triggerSample() !== 1) throw new Error('sample fail');\n"
        "  let acc = 0;\n"
        "  for (let i = 0; i < 10000; i++) acc = (acc + i) | 0;\n"
        "  return acc;\n"
        "}\n"
        "globalThis.__coldDbg = coldDbgTarget;\n"
        "globalThis.__coldProf = coldProfileTarget;\n"
        "1;\n";

    uint8_t *owned_qbc = NULL;
    size_t qbc_len = 0;
    {
        JSRuntime *crt = JS_NewRuntime();
        CHECK(crt != NULL, "T16-QBC2 compile rt");
        QJSDebugScriptRegistry *reg = QJS_DebugRetainScripts(crt);
        CHECK(reg != NULL, "T16-QBC2 retain scripts");
        QJS_SetImmutableSource(crt, kLazyCdpSrc, sizeof(kLazyCdpSrc) - 1);
        JSContext *cctx = JS_NewContext(crt);
        CHECK(cctx != NULL, "T16-QBC2 compile ctx");
        JSValue bc = JS_Eval(cctx, kLazyCdpSrc, sizeof(kLazyCdpSrc) - 1, "lazy_cdp_bundle.js",
                             JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(!JS_IsException(bc), "T16-QBC2 compile ok");
        uint8_t *raw = QJS_WriteLazyBytecode(cctx, &qbc_len, bc, JS_WRITE_OBJ_SOURCE_OFFSETS);
        CHECK(raw != NULL && qbc_len > 32, "T16-QBC2 write ok");
        owned_qbc = (uint8_t *)malloc(qbc_len);
        CHECK(owned_qbc != NULL, "T16-QBC2 malloc");
        memcpy(owned_qbc, raw, qbc_len);
        js_free(cctx, raw);
        JS_FreeValue(cctx, bc);
        QJS_DebugReleaseScripts(reg);
        JS_FreeContext(cctx);
        JS_FreeRuntime(crt);
    }

    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL, "T16-QBC2 rt");
    QJS_SetImmutableSource(rt, kLazyCdpSrc, sizeof(kLazyCdpSrc) - 1);
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL, "T16-QBC2 ctx");

    MemHarness h;
    harness_init(&h);
    QJSCdpSession *s = QJS_CdpCreate(ctx, harness_send_cb, NULL, &h);
    CHECK(s != NULL, "T16-QBC2 cdp create");
    CHECK(QJS_CdpOnClientConnected(s) == 0, "T16-QBC2 connect");

    const char *resp = dispatch_and_get(s, &h, 1, "{\"id\":1,\"method\":\"Debugger.enable\"}");
    CHECK(resp && strstr(resp, "\"debuggerId\"") != NULL, "T16-QBC2 Debugger.enable");
    resp = dispatch_and_get(s, &h, 2, "{\"id\":2,\"method\":\"Profiler.enable\"}");
    CHECK(resp && strstr(resp, "\"result\":{}") != NULL, "T16-QBC2 Profiler.enable");
    resp = dispatch_and_get(
        s, &h, 3,
        "{\"id\":3,\"method\":\"Profiler.setSamplingInterval\",\"params\":{\"interval\":200}}");
    CHECK(resp && strstr(resp, "\"result\":{}") != NULL, "T16-QBC2 setSamplingInterval");

    /* Load QBC v2 root; coldDbgTarget & coldProfileTarget remain unmaterialized stubs. */
    {
        JSValue root = QJS_ReadLazyBytecode(ctx, owned_qbc, qbc_len, NULL, NULL, 0);
        CHECK(!JS_IsException(root), "T16-QBC2 QJS_ReadLazyBytecode");
        JSValue r = JS_EvalFunction(ctx, root);
        CHECK(!JS_IsException(r), "T16-QBC2 eval root");
        JS_FreeValue(ctx, r);
    }

    resp = dispatch_and_get(s, &h, 4, "{\"id\":4,\"method\":\"Profiler.start\"}");
    CHECK(resp && strstr(resp, "\"result\":{}") != NULL, "T16-QBC2 Profiler.start");

    /* Trigger first call to coldDbgTarget (materializes + pauses at debugger; inside coldDbgTarget). */
    harness_clear_msgs(&h);
    {
        JSValue r = eval_ok(ctx, "__coldDbg(20);", "t16_call_dbg.js");
        int32_t v = 0;
        CHECK(JS_ToInt32(ctx, &v, r) == 0 && v == 42, "T16-QBC2 coldDbgTarget(20) == 42");
        JS_FreeValue(ctx, r);
    }
    CHECK(harness_count_events(&h, "Debugger.paused") == 1,
          "T16-QBC2 paused once at debugger; inside freshly materialized coldDbgTarget");
    {
        const char *paused_ev = harness_find_event(&h, "Debugger.paused");
        CHECK(paused_ev && strstr(paused_ev, "\"functionName\":\"coldDbgTarget\"") != NULL &&
                  strstr(paused_ev, "\"reason\":\"debugCommand\"") != NULL,
              "T16-QBC2 paused frame carries coldDbgTarget functionName + debugCommand reason");
    }

    /* Trigger CPU sample inside freshly materialized coldProfileTarget. */
    {
        QJSDebugSignal *sig = QJS_CdpAcquireSignal(s);
        JSValue g = JS_GetGlobalObject(ctx);
        CHECK(sig != NULL, "T16-QBC2 acquire signal");
        g_t8_sample_sig = sig;
        CHECK(JS_SetPropertyStr(ctx, g, "__triggerSample",
                                JS_NewCFunction(ctx, t8_trigger_sample_fn, "__triggerSample", 0)) >=
                  0,
              "T16-QBC2 install __triggerSample");
        JS_FreeValue(ctx, g);
        JSValue r = eval_ok(ctx, "__coldProf();", "t16_call_prof.js");
        JS_FreeValue(ctx, r);
        g_t8_sample_sig = NULL;
        QJS_DebugReleaseSignal(sig);
    }

    resp = dispatch_and_get(s, &h, 5, "{\"id\":5,\"method\":\"Profiler.stop\"}");
    CHECK(resp && strstr(resp, "\"profile\":{") != NULL &&
              strstr(resp, "\"coldProfileTarget\"") != NULL &&
              strstr(resp, "\"positionTicks\"") != NULL,
          "T16-QBC2 Profiler.stop captured coldProfileTarget + positionTicks");

    QJS_CdpOnClientDisconnected(s);
    QJS_CdpDestroy(s);
    harness_free(&h);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    free(owned_qbc);
}

int main(void)
{
    CHECK(QJS_DebugIsSupported() == 1, "QJS_DebugIsSupported == 1");
    test_json_utf8_surrogate_roundtrip();
    test_stateful_cdp_commands();
    test_remote_objects_and_get_properties();
    test_chained_promise_async_stack("Debugger.setAsyncCallStackDepth");
    test_chained_promise_async_stack("Runtime.setAsyncCallStackDepth");
    test_console_hooks_and_watch_isolation();
    test_audit_m2_protocol_regressions();
    test_m4_cdp_profiler_and_heap_profiler();
    test_cdp_embedder_hooks_and_serverless_controls();
    test_audit_cdp_regressions();
    test_audit_2026_12_11_regressions();
    test_audit_2026_12_12_regressions();
    test_audit_2026_12_14_regressions();
    test_audit_2026_12_15_regressions();
    test_lazy_qbc_v2_cdp_debugger_and_profiler();
#if !defined(__EMSCRIPTEN__) && !defined(__wasi__)
    test_loopback_http_and_ws_server();
    test_audit_m2_server_regressions();
#endif
    if (g_failures != 0) {
        fprintf(stderr, "CDP_PROTOCOL_FAIL failures=%d\n", g_failures);
        return 1;
    }
    printf("CDP_PROTOCOL_PASS\n");
    return 0;
}
