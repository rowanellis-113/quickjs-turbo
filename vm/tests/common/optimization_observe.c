/* Run one generated synchronous fixture and read the existing private VM observations. */
#include "quickjs.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef QJS_TEST_ARGUMENT_COUNTER
#include <stdatomic.h>
extern _Atomic(uint64_t) JS_FrameArgumentsConstructStats[2];
#endif
extern int js_property_ic_inspect(JSValueConst func, uint32_t counts[7]);

int main(int argc, char **argv)
{
    if (argc != 3)
        return 1;
    JSRuntime *rt = JS_NewRuntime();
    if (!rt)
        return 1;
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) {
        JS_FreeRuntime(rt);
        return 1;
    }
    int status = 1;
    JSValue result =
        JS_Eval(ctx, argv[2], strlen(argv[2]), "optimization-witness.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsBool(result) && JS_ToBool(ctx, result)) {
        if (!strcmp(argv[1], "transitions")) {
            JSValue global = JS_GetGlobalObject(ctx);
            JSValue fn = JS_GetPropertyStr(ctx, global, "assignFields");
            uint32_t counts[7];
            if (js_property_ic_inspect(fn, counts) >= 0) {
                printf("%u\n", counts[5] + counts[6]);
                status = 0;
            }
            JS_FreeValue(ctx, fn);
            JS_FreeValue(ctx, global);
        }
#ifdef QJS_TEST_ARGUMENT_COUNTER
        if (!strcmp(argv[1], "arguments")) {
            printf("%llu\n", (unsigned long long)atomic_load_explicit(
                                 &JS_FrameArgumentsConstructStats[0], memory_order_relaxed));
            status = 0;
        }
#endif
    } else if (JS_IsException(result)) {
        JSValue ex = JS_GetException(ctx);
        const char *message = JS_ToCString(ctx, ex);
        fprintf(stderr, "optimization witness: %s\n", message ? message : "exception");
        JS_FreeCString(ctx, message);
        JS_FreeValue(ctx, ex);
    }
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return status;
}
