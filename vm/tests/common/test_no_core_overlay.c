/* Full 25-symbol public quickjs-turbo.h link & fallback smoke test.
 * Verifies every JS_EXTERN symbol declared in quickjs-turbo.h links cleanly and obeys
 * documented contracts both with QJS_ENABLE_TURBO_CORE_OVERLAY=ON and OFF. MIT. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs-turbo.h"
#include "quickjs.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)

static void dummy_release_cb(void *opaque, const uint8_t *buf, size_t len)
{
    int *called = (int *)opaque;
    (void)buf;
    (void)len;
    if (called)
        (*called)++;
}

int main(void)
{
    /* 1-2: QJS_GetTurboDefaults / QJS_SetTurboDefaults */
    QJSTurboOptions defaults;
    QJS_TurboOptionsInit(&defaults);
    QJS_GetTurboDefaults(&defaults);
    CHECK(QJS_SetTurboDefaults(&defaults) == 0);

    JSRuntime *rt = JS_NewRuntime();
    CHECK(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    CHECK(ctx != NULL);

    /* 3: JS_SetRuntimeTurboOptions */
    QJSTurboOptions rtopts;
    QJS_TurboOptionsInit(&rtopts);
    CHECK(JS_SetRuntimeTurboOptions(rt, &rtopts) == 0);

    /* 4: QJS_GetTurboInfo */
    QJSTurboInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(QJS_GetTurboInfo(rt, &info) == 0);
    CHECK(info.api_version == QJS_TURBO_API_VERSION);
    CHECK(info.backend_name != NULL);

#if defined(QJS_TEST_HAS_CORE_OVERLAY) && !QJS_TEST_HAS_CORE_OVERLAY
    /* Reject unavailable pools before changing any process defaults. */
    rtopts.flags = QJS_TURBO_OPT_FAST_POOLS_OFF;
    CHECK(QJS_SetTurboDefaults(&rtopts) == 0);
    CHECK(JS_SetRuntimeTurboOptions(rt, &rtopts) == 0);
    QJS_GetTurboDefaults(&defaults);
    CHECK(defaults.flags == QJS_TURBO_OPT_FAST_POOLS_OFF);
    rtopts.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
    rtopts.property_ic_warmup = defaults.property_ic_warmup == 7 ? 8 : 7;
    CHECK(QJS_SetTurboDefaults(&rtopts) == -1);
    CHECK(JS_SetRuntimeTurboOptions(rt, &rtopts) == -1);
    QJSTurboOptions after;
    QJS_GetTurboDefaults(&after);
    CHECK(after.flags == defaults.flags);
    CHECK(after.property_ic_warmup == defaults.property_ic_warmup);
    CHECK(QJS_GetTurboInfo(rt, &info) == 0 && !info.fast_value_pools_enabled);
    QJS_TurboOptionsInit(&rtopts);
    rtopts.flags = QJS_TURBO_OPT_FAST_POOLS_DEFAULT;
    CHECK(QJS_SetTurboDefaults(&rtopts) == 0);
    CHECK(JS_SetRuntimeTurboOptions(rt, &rtopts) == 0);
    QJS_GetTurboDefaults(&after);
    CHECK(after.flags == 0);
#endif

    /* 5: JS_PurgePropertyIC */
    (void)JS_PurgePropertyIC(rt);

    /* 6: QJS_GetDateValue (must read [[DateValue]] without invoking Date.prototype or globalThis.Date) */
    {
        JSValue dt = JS_Eval(ctx, "new Date(1700000000000)", 23, "<date>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(dt));
        double ms = 0.0;
        CHECK(QJS_GetDateValue(ctx, dt, &ms) == 0);
        CHECK(fabs(ms - 1700000000000.0) < 1.0);

        /* Adversarial tamper: hijack Date.prototype.getTime AND delete globalThis.Date. */
        static const char kTamper[] =
            "Date.prototype.getTime = function() { throw new Error('hijack'); };"
            "delete globalThis.Date;";
        JSValue t = JS_Eval(ctx, kTamper, sizeof(kTamper) - 1, "<tamper>", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(t));
        JS_FreeValue(ctx, t);

        ms = -1.0;
        CHECK(QJS_GetDateValue(ctx, dt, &ms) == 0);
        CHECK(!JS_HasException(ctx));
        CHECK(fabs(ms - 1700000000000.0) < 1.0);
        JS_FreeValue(ctx, dt);

        JSValue dt_nan = JS_NewDate(ctx, NAN);
        CHECK(!JS_IsException(dt_nan));
        ms = 0.0;
        CHECK(QJS_GetDateValue(ctx, dt_nan, &ms) == 0 && isnan(ms));
        JS_FreeValue(ctx, dt_nan);

        JSValue dt_zero = JS_NewDate(ctx, 0.0);
        CHECK(!JS_IsException(dt_zero));
        ms = 123.0;
        CHECK(QJS_GetDateValue(ctx, dt_zero, &ms) == 0 && ms == 0.0);
        JS_FreeValue(ctx, dt_zero);

        JSValue dt_neg = JS_NewDate(ctx, -86400000.0);
        CHECK(!JS_IsException(dt_neg));
        ms = 0.0;
        CHECK(QJS_GetDateValue(ctx, dt_neg, &ms) == 0 && fabs(ms - (-86400000.0)) < 1.0);
        JS_FreeValue(ctx, dt_neg);

        JSValue not_dt = JS_NewInt32(ctx, 7);
        CHECK(QJS_GetDateValue(ctx, not_dt, &ms) < 0);
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
        JS_FreeValue(ctx, not_dt);
    }

    /* 7: QJS_NewArrayBufferAlias */
    {
        uint8_t backing[16] = {1, 2, 3, 4};
        JSValue ab = JS_NewArrayBufferCopy(ctx, backing, sizeof(backing));
        CHECK(!JS_IsException(ab));
        JSValue alias = QJS_NewArrayBufferAlias(ctx, ab);
#if defined(QJS_TEST_HAS_CORE_OVERLAY) && !QJS_TEST_HAS_CORE_OVERLAY
        CHECK(JS_IsException(alias));
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
#else
        CHECK(!JS_IsException(alias));
        JS_FreeValue(ctx, alias);
#endif
        JS_FreeValue(ctx, ab);
    }

    /* 8-9: JS_IsHardUnwindActive / JS_ConsumeHardUnwindException */
    {
        CHECK(JS_IsHardUnwindActive(rt) == 0);
        JSHardUnwindDiag diag;
        memset(&diag, 0xA5, sizeof(diag));
        CHECK(JS_ConsumeHardUnwindException(ctx, &diag) == 0);
        CHECK(JS_ConsumeHardUnwindException(NULL, &diag) < 0);
    }

    /* 10-12: QJS_SetGCScheduler / QJS_SetGCFrameMode / QJS_RunGCIdle */
    {
        QJSGCSchedulerConfig gcfg;
        QJS_GCSchedulerConfigInit(&gcfg);
        CHECK(QJS_SetGCScheduler(rt, &gcfg) == 0);
        gcfg.sync_free_budget = 64;
#if defined(QJS_TEST_HAS_CORE_OVERLAY) && !QJS_TEST_HAS_CORE_OVERLAY
        CHECK(QJS_SetGCScheduler(rt, &gcfg) < 0);
#else
        (void)QJS_SetGCScheduler(rt, &gcfg);
#endif
        QJS_SetGCFrameMode(rt, 1);
        QJS_SetGCFrameMode(rt, 0);
        QJSGCIdleStatus st = QJS_RunGCIdle(rt, 100);
        CHECK(st == QJS_GC_IDLE_DONE || st == QJS_GC_IDLE_MORE_WORK ||
              st == QJS_GC_IDLE_FULL_PENDING);
    }

    /* 13-14: QJS_BeginStartupGCWindow / QJS_EndStartupGCWindow */
    QJS_BeginStartupGCWindow(rt, 4u * 1024u * 1024u);
    QJS_EndStartupGCWindow(rt);

    /* 15: QJS_SetImmutableSource */
    static const char kSrc[] = "function add(a, b) { return a + b; } add(20, 22);";
    QJS_SetImmutableSource(rt, kSrc, sizeof(kSrc) - 1);

    /* 16-17: QJS_SetAllowDynamicCode / QJS_GetAllowDynamicCode */
    CHECK(QJS_GetAllowDynamicCode(ctx) == true);
    QJS_SetAllowDynamicCode(ctx, true);
    CHECK(!JS_HasException(ctx));
    CHECK(QJS_GetAllowDynamicCode(ctx) == true);
    QJS_SetAllowDynamicCode(ctx, false);
#if defined(QJS_TEST_HAS_CORE_OVERLAY) && !QJS_TEST_HAS_CORE_OVERLAY
    CHECK(JS_HasException(ctx));
    CHECK(QJS_GetAllowDynamicCode(ctx) == true);
    {
        JSValue exc = JS_GetException(ctx);
        const char *emsg = JS_ToCString(ctx, exc);
        CHECK(emsg != NULL && strstr(emsg, "InternalError") != NULL);
        JS_FreeCString(ctx, emsg);
        JS_FreeValue(ctx, exc);
    }
#else
    CHECK(!JS_HasException(ctx));
    CHECK(QJS_GetAllowDynamicCode(ctx) == false);
    QJS_SetAllowDynamicCode(ctx, true);
    CHECK(QJS_GetAllowDynamicCode(ctx) == true);
#endif

    /* 18: QJS_GetErrorSourceLocation */
    {
        JSValue err = JS_Eval(ctx, "new Error('loc')", 16, "loc.js", JS_EVAL_TYPE_GLOBAL);
        CHECK(!JS_IsException(err));
        JSValue fn = JS_UNDEFINED;
        int line = -1, col = -1;
        QJS_GetErrorSourceLocation(ctx, err, &fn, &line, &col);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, err);
    }

    /* 19-25: QJS_WriteLazyBytecode / QJS_WriteLazyBytecodeEntries / QJS_ReadLazyBytecode /
     * QJS_RetainLazyImage / QJS_ReleaseLazyImage / QJS_NewLazyClosure / QJS_GetLazyBytecodeStats */
    {
        JSValue compiled = JS_Eval(ctx, kSrc, sizeof(kSrc) - 1, "lazy.js",
                                   JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        CHECK(!JS_IsException(compiled));
        size_t len = 0;
        uint8_t *bc_raw = QJS_WriteLazyBytecode(ctx, &len, compiled, 0);
        CHECK(bc_raw != NULL && len > 0);
        uint8_t *bc = (uint8_t *)malloc(len);
        CHECK(bc != NULL);
        memcpy(bc, bc_raw, len);
        js_free(ctx, bc_raw);

        size_t elen = 0;
        uint32_t fid = 99u;
        uint8_t *ebc = QJS_WriteLazyBytecodeEntries(ctx, &elen, 1u, &compiled, &fid, 0);
        CHECK(ebc != NULL && elen > 0 && fid == 0u);
        js_free(ctx, ebc);

        int rel_called = 0;
        JSValue loaded = QJS_ReadLazyBytecode(ctx, bc, len, dummy_release_cb, &rel_called, 0);
        CHECK(!JS_IsException(loaded));

        QJSLazyImage *img = QJS_RetainLazyImage(ctx, loaded);
#if defined(QJS_TEST_HAS_CORE_OVERLAY) && !QJS_TEST_HAS_CORE_OVERLAY
        CHECK(img == NULL);
        JSValue cl = QJS_NewLazyClosure(ctx, NULL, 0u);
        CHECK(JS_IsException(cl));
        JSValue exc = JS_GetException(ctx);
        JS_FreeValue(ctx, exc);
#else
        CHECK(img != NULL);
        JSValue cl = QJS_NewLazyClosure(ctx, img, 0u);
        CHECK(!JS_IsException(cl));
        JS_FreeValue(ctx, cl);
#endif
        QJS_ReleaseLazyImage(rt, img);

        JSValue res = JS_EvalFunction(ctx, loaded);
        CHECK(!JS_IsException(res));
        int32_t out = 0;
        CHECK(JS_ToInt32(ctx, &out, res) == 0 && out == 42);
        JS_FreeValue(ctx, res);

        QJSLazyBytecodeStats lstats;
        memset(&lstats, 0xA5, sizeof(lstats));
        QJS_GetLazyBytecodeStats(rt, &lstats);
#if defined(QJS_TEST_HAS_CORE_OVERLAY) && !QJS_TEST_HAS_CORE_OVERLAY
        CHECK(lstats.funcs_total == 0 && lstats.funcs_materialized == 0);
#else
        CHECK(lstats.funcs_total >= 2 && lstats.funcs_materialized >= 1);
#endif

        JS_FreeValue(ctx, compiled);
        JS_FreeContext(ctx);
        JS_RunGC(rt);
        JS_FreeRuntime(rt);
        CHECK(rel_called == 1);
        free(bc);
    }

    printf("NO_CORE_OVERLAY_25_SYMBOLS_PASS overlay=%d\n",
#if defined(QJS_TEST_HAS_CORE_OVERLAY) && !QJS_TEST_HAS_CORE_OVERLAY
           0
#else
           1
#endif
    );
    return 0;
}
