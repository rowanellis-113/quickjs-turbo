/* C++11 installed SDK consumer exercising RAII, memory limits, interrupts,
 * callbacks, modules, Promises and OOM recovery without private headers. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "quickjs-turbo.h"
#include "quickjs.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct InterruptState {
    int calls;
    int limit;
};

int on_interrupt(JSContext *ctx, void *opaque)
{
    (void)ctx;
    InterruptState *state = static_cast<InterruptState *>(opaque);
    state->calls++;
    return state->limit > 0 && state->calls >= state->limit;
}

JSValue relay_callback(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    assert(argc == 2);
    return JS_Call(ctx, argv[0], JS_UNDEFINED, 1, argv + 1);
}

void release_qbc(void *opaque, const uint8_t *buf, size_t len)
{
    (void)buf;
    (void)len;
    std::free(opaque);
}

class ScopedRuntime {
  public:
    ScopedRuntime() : rt_(JS_NewRuntime())
    {
        assert(rt_ != nullptr);
    }
    ~ScopedRuntime()
    {
        if (rt_ != nullptr)
            JS_FreeRuntime(rt_);
    }
    ScopedRuntime(const ScopedRuntime &) = delete;
    ScopedRuntime &operator=(const ScopedRuntime &) = delete;

    JSRuntime *get() const
    {
        return rt_;
    }

  private:
    JSRuntime *rt_;
};

class ScopedContext {
  public:
    explicit ScopedContext(JSRuntime *rt) : ctx_(JS_NewContext(rt))
    {
        assert(ctx_ != nullptr);
    }
    ~ScopedContext()
    {
        if (ctx_ != nullptr)
            JS_FreeContext(ctx_);
    }
    ScopedContext(const ScopedContext &) = delete;
    ScopedContext &operator=(const ScopedContext &) = delete;

    JSContext *get() const
    {
        return ctx_;
    }

  private:
    JSContext *ctx_;
};

} /* namespace */

int main()
{
    ScopedRuntime rt;
    const size_t memory_limit = 8u * 1024u * 1024u;
    JS_SetMemoryLimit(rt.get(), memory_limit);

    InterruptState interrupt_state = {0, 0};
    JS_SetInterruptHandler(rt.get(), on_interrupt, &interrupt_state);

    ScopedContext ctx(rt.get());
    JSValue global = JS_GetGlobalObject(ctx.get());
    assert(!JS_IsException(global));
    assert(JS_SetPropertyStr(ctx.get(), global, "relay",
                             JS_NewCFunction(ctx.get(), relay_callback, "relay", 2)) >= 0);

    const char *fn_src = "(function(a){let b=relay(x=>x+1,a);try{throw b+2}catch(e){return e}})";
    JSValue fn =
        JS_Eval(ctx.get(), fn_src, std::strlen(fn_src), "cxx_consumer.js", JS_EVAL_TYPE_GLOBAL);
    assert(!JS_IsException(fn));
    for (int i = 0; i < 300; i++) {
        JSValue arg = JS_NewInt32(ctx.get(), i);
        JSValue res = JS_Call(ctx.get(), fn, JS_UNDEFINED, 1, &arg);
        int32_t out = 0;
        assert(!JS_IsException(res));
        assert(JS_ToInt32(ctx.get(), &out, res) == 0 && out == i + 3);
        JS_FreeValue(ctx.get(), res);
        JS_FreeValue(ctx.get(), arg);
    }
    JS_FreeValue(ctx.get(), fn);

    const char *mod_src = "globalThis.cxxTotal = 0;"
                          "Promise.resolve(40).then(v => { globalThis.cxxTotal = v + 2; });";
    JSValue mod_promise =
        JS_Eval(ctx.get(), mod_src, std::strlen(mod_src), "cxx_mod.mjs", JS_EVAL_TYPE_MODULE);
    assert(!JS_IsException(mod_promise));
    assert(JS_IsPromise(mod_promise));
    assert(JS_PromiseState(ctx.get(), mod_promise) == JS_PROMISE_FULFILLED);
    JS_FreeValue(ctx.get(), mod_promise);

    JSContext *job_ctx = nullptr;
    int job_status = 0;
    while ((job_status = JS_ExecutePendingJob(rt.get(), &job_ctx)) > 0) {
        assert(job_ctx == ctx.get());
    }
    assert(job_status == 0);

    JSValue total_val = JS_GetPropertyStr(ctx.get(), global, "cxxTotal");
    int32_t total = 0;
    assert(JS_ToInt32(ctx.get(), &total, total_val) == 0 && total == 42);
    JS_FreeValue(ctx.get(), total_val);

    const char *oom_src = "new ArrayBuffer(16 * 1024 * 1024);";
    JSValue oom_res = JS_Eval(ctx.get(), oom_src, std::strlen(oom_src), "oom.js", 0);
    assert(JS_IsException(oom_res));
    JS_FreeValue(ctx.get(), oom_res);
    JSValue exc = JS_GetException(ctx.get());
    assert(!JS_IsUndefined(exc));
    JS_FreeValue(ctx.get(), exc);

    interrupt_state.calls = 0;
    interrupt_state.limit = 1;
    const char *loop_src = "for (;;) {}";
    JSValue loop_res = JS_Eval(ctx.get(), loop_src, std::strlen(loop_src), "loop.js", 0);
    assert(JS_IsException(loop_res));
    JS_FreeValue(ctx.get(), loop_res);
    JSValue loop_exc = JS_GetException(ctx.get());
    assert(!JS_IsUndefined(loop_exc));
    JS_FreeValue(ctx.get(), loop_exc);
    assert(interrupt_state.calls >= 1);
    interrupt_state.limit = 0;

    JS_FreeValue(ctx.get(), global);

    /* Smoke-test v0.18.0-turbo.3 additive C++11 SDK symbols (QBC v2 & dynamic-code guard). */
    {
        assert(QJS_GetAllowDynamicCode(ctx.get()) == true);
        QJS_SetAllowDynamicCode(ctx.get(), false);
        assert(QJS_GetAllowDynamicCode(ctx.get()) == false);
        JSValue blocked =
            JS_Eval(ctx.get(), "eval('1+1')", 11, "dyn_guard.js", JS_EVAL_TYPE_GLOBAL);
        assert(JS_IsException(blocked));
        JSValue b_exc = JS_GetException(ctx.get());
        JSValue err_fn = JS_UNDEFINED;
        int err_line = 0, err_col = -1;
        QJS_GetErrorSourceLocation(ctx.get(), b_exc, &err_fn, &err_line, &err_col);
        assert(JS_IsString(err_fn));
        const char *err_fn_cstr = JS_ToCString(ctx.get(), err_fn);
        assert(err_fn_cstr != nullptr && std::strcmp(err_fn_cstr, "dyn_guard.js") == 0);
        JS_FreeCString(ctx.get(), err_fn_cstr);
        assert(err_line == 1);
        assert(err_col >= 0);
        JS_FreeValue(ctx.get(), err_fn);
        JS_FreeValue(ctx.get(), b_exc);
        QJS_SetAllowDynamicCode(ctx.get(), true);
        assert(QJS_GetAllowDynamicCode(ctx.get()) == true);

        const char *lazy_src = "function add(x){return x+1;} add(41);";
        JSValue compiled = JS_Eval(ctx.get(), lazy_src, std::strlen(lazy_src), "cxx_lazy.js",
                                   JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        assert(!JS_IsException(compiled));
        size_t qbc_len = 0;
        uint8_t *qbc_buf = QJS_WriteLazyBytecode(ctx.get(), &qbc_len, compiled, 0);
        assert(qbc_buf != nullptr && qbc_len > 0);
        JS_FreeValue(ctx.get(), compiled);

        uint8_t *qbc_owned = static_cast<uint8_t *>(std::malloc(qbc_len));
        assert(qbc_owned != nullptr);
        std::memcpy(qbc_owned, qbc_buf, qbc_len);
        js_free(ctx.get(), qbc_buf);

        JSValue lazy_root =
            QJS_ReadLazyBytecode(ctx.get(), qbc_owned, qbc_len, release_qbc, qbc_owned, 0);
        assert(!JS_IsException(lazy_root));
        JSValue lazy_res = JS_EvalFunction(ctx.get(), lazy_root);
        assert(!JS_IsException(lazy_res));
        int32_t lazy_out = 0;
        assert(JS_ToInt32(ctx.get(), &lazy_out, lazy_res) == 0 && lazy_out == 42);
        JS_FreeValue(ctx.get(), lazy_res);
        JS_RunGC(rt.get());

        QJSTurboOptions fp_opts;
        QJS_TurboOptionsInit(&fp_opts);
        fp_opts.flags = QJS_TURBO_OPT_FAST_POOLS_ON;
        assert(JS_SetRuntimeTurboOptions(rt.get(), &fp_opts) == 0);
        QJSTurboInfo tinfo;
        std::memset(&tinfo, 0, sizeof(tinfo));
        tinfo.struct_size = static_cast<uint32_t>(sizeof(tinfo));
        // The cap suspends the requested policy without clearing it.
        assert(QJS_GetTurboInfo(rt.get(), &tinfo) == 0);
        assert(tinfo.fast_value_pools_enabled == 0u);
        JS_SetMemoryLimit(rt.get(), 0);
        assert(QJS_GetTurboInfo(rt.get(), &tinfo) == 0);
        assert(tinfo.fast_value_pools_enabled == 1u);
        JS_SetMemoryLimit(rt.get(), memory_limit);
        assert(QJS_GetTurboInfo(rt.get(), &tinfo) == 0);
        assert(tinfo.fast_value_pools_enabled == 0u);
    }

    JS_RunGC(rt.get());

    JSMemoryUsage usage;
    JS_ComputeMemoryUsage(rt.get(), &usage);
    assert(usage.malloc_limit == static_cast<int64_t>(memory_limit));
    assert(usage.malloc_size > 0 && usage.malloc_size <= static_cast<int64_t>(memory_limit));

    std::puts("INSTALLED_CXX11_CONSUMER_PASS");
    return 0;
}
