/* Shared-library consumer: links static libqjs.a into a PIC .so loaded via dlopen(). */
#include <stdint.h>
#include <string.h>
#include "quickjs-turbo.h"
#include "quickjs.h"

#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("default")))
#endif
int qjs_consumer_shared_run(void)
{
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) {
        return -1;
    }
    QJSTurboInfo info = {0};
    if (QJS_GetTurboInfo(rt, &info) != 0 || !info.backend_name || info.backend_name[0] == '\0') {
        JS_FreeRuntime(rt);
        return -2;
    }
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return -3;
    }
    /* Exercise loops, leaf calls, TypedArray.length, Array/String/Number prototype ICs,
     * closures, and exception unwinding so all hot VM TLS/PIC paths execute inside the .so. */
    const char *src =
        "function leaf(a, b) { var c = a + b; return c + a + b + 1; }\n"
        "function run() {\n"
        "  var s = 0;\n"
        "  var arr = [1, 2, 3];\n"
        "  var ta = new Uint8Array(16);\n"
        "  var str = 'abcdefghij';\n"
        "  for (var i = 0; i < 300; i++) {\n"
        "    s += leaf(i, 1) + ta.length + str.charCodeAt(0) + (i).toFixed(0).length;\n"
        "    arr.push(i);\n"
        "    s += (arr.pop() === i) ? 1 : 0;\n"
        "  }\n"
        "  try { throw s; } catch (e) { return e; }\n"
        "}\n"
        "var total = 0;\n"
        "for (var k = 0; k < 10; k++) total += run();\n"
        "total;\n";
    JSValue val = JS_Eval(ctx, src, strlen(src), "shared_plugin.js", JS_EVAL_TYPE_GLOBAL);
    int32_t out = -4;
    if (!JS_IsException(val)) {
        if (JS_ToInt32(ctx, &out, val) != 0) {
            out = -5;
        }
    }
    JS_FreeValue(ctx, val);
    (void)JS_PurgePropertyIC(rt);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return out;
}
