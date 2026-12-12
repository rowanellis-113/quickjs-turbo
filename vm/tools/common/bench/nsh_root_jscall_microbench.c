/*
 * Minimal C-to-JS root `JS_Call` microbenchmark reproducing `nsh`'s fine-grained
 * reactive JSX hotspots on QuickJS-Turbo (`quickjs.h` drop-in ABI), while also
 * demonstrating why `FRAME_KIND(b) = 2` must NOT be permanently poisoned.
 *
 * Build against a QuickJS-Turbo static SDK (`$SDK`):
 *   cc -O3 -Wall -Wextra vm/tools/common/bench/nsh_root_jscall_microbench.c \
 *      -I"$SDK/include" "$SDK/lib/libqjs.a" -lm -ldl -lpthread -o nsh_root_jscall_microbench
 *
 * Compare default native + straightline cold-root bypass vs ablation vs legacy floor:
 *   ./nsh_root_jscall_microbench
 *   QJS_DISABLE_STRAIGHTLINE_FILTER=1 ./nsh_root_jscall_microbench
 *   QJS_DISABLE_MIN_CALL_FRAME=1 ./nsh_root_jscall_microbench
 */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

#include "quickjs.h"

static uint64_t now_ns(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER counter;
    if (freq.QuadPart == 0)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    return (uint64_t)((double)counter.QuadPart * 1000000000.0 / (double)freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

/* Simulates nsh's Rust reactive signal getter (`JSCFunction`). */
static int32_t g_signal_val = 42;

static JSValue host_signal_read(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewInt32(ctx, g_signal_val);
}

/* Simulates nsh's Rust native renderer bindings (`createElement` / `bindProp`). */
static JSValue host_dom_op(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc > 0 && JS_IsException(argv[0]))
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, 1);
}

static void bench_root_call(JSContext *ctx, const char *label, JSValueConst fn, int argc,
                            JSValueConst *argv, int iters, int warmup)
{
    for (int i = 0; i < warmup; i++) {
        JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, argc, argv);
        JS_FreeValue(ctx, r);
    }
    uint64_t t0 = now_ns();
    for (int i = 0; i < iters; i++) {
        g_signal_val = i & 1023;
        JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, argc, argv);
        JS_FreeValue(ctx, r);
    }
    uint64_t dt = now_ns() - t0;
    printf("%-44s : %7.1f ns/call (%d calls)\n", label, (double)dt / iters, iters);
}

static void bench_in_js_loop(JSContext *ctx, const char *label, JSValueConst runner, int iters,
                             int warmup)
{
    JSValue warm = JS_NewInt32(ctx, warmup);
    JS_FreeValue(ctx, JS_Call(ctx, runner, JS_UNDEFINED, 1, &warm));
    JS_FreeValue(ctx, warm);

    JSValue n = JS_NewInt32(ctx, iters);
    uint64_t t0 = now_ns();
    JSValue r = JS_Call(ctx, runner, JS_UNDEFINED, 1, &n);
    uint64_t dt = now_ns() - t0;
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, n);
    printf("%-44s : %7.1f ns/iter (%d iters)\n", label, (double)dt / iters, iters);
}

static const char BENCH_JS_SOURCE[] =
    /* 0a. Pure non-closure leaf floor: hits JS_LinuxPublicRoot directly. */
    "globalThis.leaf_floor = (x) => x + 1;\n"

    /* 0b/0c. Straightline closure leaf (closure_var_count == 1, 0 loops):
     *   - 0b calls it from C via public JS_Call (1-shot root entry).
     *   - 0c then calls the SAME function inside a hot JS loop (OP_call).
     *   If 0b permanently poisoned FRAME_KIND(b) = 2, 0c loses native in-frame
     *   dispatch and regresses ~1.8x! */
    "globalThis.closure_leaf = (() => { let k = 10; return (x) => x + k; })();\n"
    "globalThis.js_loop_closure_leaf = (n) => {\n"
    "  const f = globalThis.closure_leaf;\n"
    "  let s = 0;\n"
    "  for (let i = 0; i < n; i++) s = f(i);\n"
    "  return s;\n"
    "};\n"

    /* 1. Fine-grained reactive prop thunk (`GridTs.tsx / update 200 titles`):
     *    0 loops, closure_var_count == 3, 2 C signal OP_calls + string concat. */
    "globalThis.reactive_thunk = (() => {\n"
    "  const sigA = __sig, sigB = __sig, prefix = 'Row ';\n"
    "  return () => `${prefix}${sigA()} · ${sigB()}`;\n"
    "})();\n"

    /* 2. Reactive binding reading a component JS prop getter + calling C DOM op:
     *    0 loops, closure_var_count == 1, triggers JS `get title()` + C host call. */
    "globalThis.prop_getter_thunk = (() => {\n"
    "  const sigA = __sig, sigB = __sig;\n"
    "  const props = {\n"
    "    variant: 'primary',\n"
    "    get title() { return `Row ${sigA()} · ${sigB()}`; }\n"
    "  };\n"
    "  return () => __dom(props.accessibilityLabel ?? props.title,\n"
    "                     props.variant ?? 'primary');\n"
    "})();\n"

    /* 3. Component first-frame mount (`TsButton.tsx` / `PressRust.tsx`):
     *    0 loops, var_count > 0, var_ref_count > 0 (`props` captured by 5 child
     *    thunks), 5x OP_fclosure + 6x C host DOM calls per root JS_Call. */
    "const BASE = 'flex-row items-center justify-center rounded-xl px-4 py-3';\n"
    "const VARIANTS = {\n"
    "  primary: 'bg-neutral-900 text-neutral-50',\n"
    "  secondary: 'bg-neutral-200 text-neutral-900'\n"
    "};\n"
    "globalThis.mount_component = function Button(props) {\n"
    "  const el = __dom('View', 0);\n"
    "  __dom(el, () => props.onPress && props.onPress());\n"
    "  __dom(el, () => props.accessibilityLabel ?? props.title);\n"
    "  __dom(el, () => ({ disabled: !!props.disabled }));\n"
    "  __dom(el, () => `${BASE} ${VARIANTS[props.variant ?? 'primary']} ${props.class ?? ''}`);\n"
    "  __dom(el, () => props.title);\n"
    "  return el;\n"
    "};\n"
    "globalThis.sample_props = {\n"
    "  get title() { return 'Press'; },\n"
    "  variant: 'primary',\n"
    "  disabled: false\n"
    "};\n";

int main(int argc, char **argv)
{
    int smoke = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--smoke") == 0)
            smoke = 1;
    }
    int warmup = smoke ? 16 : 2000;
    int leaf_iters = smoke ? 100 : 500000;
    int thunk_iters = smoke ? 100 : 200000;
    int mount_iters = smoke ? 50 : 100000;

    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);

    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "__sig", JS_NewCFunction(ctx, host_signal_read, "__sig", 0));
    JS_SetPropertyStr(ctx, global, "__dom", JS_NewCFunction(ctx, host_dom_op, "__dom", 2));
    JS_FreeValue(ctx, global);

    JSValue eval_res = JS_Eval(ctx, BENCH_JS_SOURCE, strlen(BENCH_JS_SOURCE),
                               "<nsh_root_jscall_microbench>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(eval_res)) {
        JSValue exc = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, exc);
        fprintf(stderr, "JS_Eval failed: %s\n", msg ? msg : "(unknown)");
        JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, exc);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
        return 1;
    }
    JS_FreeValue(ctx, eval_res);

    global = JS_GetGlobalObject(ctx);
    JSValue leaf_floor = JS_GetPropertyStr(ctx, global, "leaf_floor");
    JSValue closure_leaf = JS_GetPropertyStr(ctx, global, "closure_leaf");
    JSValue js_loop_closure_leaf = JS_GetPropertyStr(ctx, global, "js_loop_closure_leaf");
    JSValue reactive_thunk = JS_GetPropertyStr(ctx, global, "reactive_thunk");
    JSValue prop_getter_thunk = JS_GetPropertyStr(ctx, global, "prop_getter_thunk");
    JSValue mount_component = JS_GetPropertyStr(ctx, global, "mount_component");
    JSValue sample_props = JS_GetPropertyStr(ctx, global, "sample_props");
    JSValue int_arg = JS_NewInt32(ctx, 7);

    bench_root_call(ctx, "0a. C->JS root : leaf_floor (non-closure)", leaf_floor, 1, &int_arg,
                    leaf_iters, warmup);
    bench_root_call(ctx, "0b. C->JS root : closure_leaf (captured k)", closure_leaf, 1, &int_arg,
                    leaf_iters, warmup);
    bench_in_js_loop(ctx, "0c. JS->JS loop: closure_leaf (after 0b)", js_loop_closure_leaf,
                     leaf_iters, warmup);
    bench_root_call(ctx, "1.  C->JS root : reactive_thunk (2x C+concat)", reactive_thunk, 0, NULL,
                    thunk_iters, warmup);
    bench_root_call(ctx, "2.  C->JS root : prop_getter_thunk (get+C)", prop_getter_thunk, 0, NULL,
                    thunk_iters, warmup);
    bench_root_call(ctx, "3.  C->JS root : mount_component (5x fclosure)", mount_component, 1,
                    &sample_props, mount_iters, warmup);

    JS_FreeValue(ctx, int_arg);
    JS_FreeValue(ctx, sample_props);
    JS_FreeValue(ctx, mount_component);
    JS_FreeValue(ctx, prop_getter_thunk);
    JS_FreeValue(ctx, reactive_thunk);
    JS_FreeValue(ctx, js_loop_closure_leaf);
    JS_FreeValue(ctx, closure_leaf);
    JS_FreeValue(ctx, leaf_floor);
    JS_FreeValue(ctx, global);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
