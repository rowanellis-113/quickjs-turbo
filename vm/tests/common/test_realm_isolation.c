/* Cross-context C data calls and queued Promise reactions through the public API. */
#include "quickjs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static JSContext *observed;

static void check(int ok, const char *label)
{
    if (!ok) {
        fprintf(stderr, "realm test failed: %s\n", label);
        exit(1);
    }
}

static JSValue record_context(JSContext *ctx, JSValueConst receiver, int argc, JSValueConst *argv,
                              int magic, JSValue *data)
{
    (void)receiver;
    (void)argc;
    (void)argv;
    (void)magic;
    (void)data;
    observed = ctx;
    return JS_UNDEFINED;
}

static JSValue eval(JSContext *ctx, const char *src)
{
    JSValue v = JS_Eval(ctx, src, strlen(src), "realm-test.js", JS_EVAL_TYPE_GLOBAL);
    check(!JS_IsException(v), src);
    return v;
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    check(rt != NULL, "runtime");
    JSContext *caller = JS_NewContext(rt);
    JSContext *owner = JS_NewContext(rt);
    check(caller && owner, "contexts");
    JSContext *expected = QJS_TEST_REALM_ISOLATION ? owner : caller;
    JSValue callback = JS_NewCFunctionData(owner, record_context, 0, 0, 0, NULL);
    JSValue ret = JS_Call(caller, callback, JS_UNDEFINED, 0, NULL);
    check(!JS_IsException(ret) && observed == expected, "C data callback");
    JS_FreeValue(caller, ret);
    JS_FreeValue(owner, callback);

    JSValue global = JS_GetGlobalObject(caller);
    JSValue handler =
        eval(owner, "globalThis.calls = 0; (function () { ++globalThis.calls }).bind(null)");
    check(JS_SetPropertyStr(caller, global, "handler", handler) >= 0, "install handler");
    const char *programs[] = {
        "Promise.resolve(1).then(handler)",
        "let resolve; new Promise(r => { resolve = r }).then(handler); resolve(2)",
    };
    for (size_t i = 0; i < sizeof(programs) / sizeof(programs[0]); i++) {
        JS_FreeValue(caller, eval(caller, programs[i]));
        check(JS_GetPendingJobContext(rt) == expected, "queued job owner");
        JSContext *actual = NULL;
        check(JS_ExecutePendingJob(rt, &actual) == 1 && actual == expected, "executed job owner");
        check(!JS_IsJobPending(rt), "drained queue");
    }
    JSValue calls = eval(owner, "globalThis.calls");
    int32_t n = 0;
    check(JS_ToInt32(owner, &n, calls) == 0 && n == 2, "delivered reactions");
    JS_FreeValue(owner, calls);
    JS_FreeValue(caller, global);
    JS_FreeContext(caller);
    JS_FreeContext(owner);
    JS_FreeRuntime(rt);
    return 0;
}
