/* Clean installed SDK C++11 consumer linking ONLY quickjs-turbo::qjs-cdp-core
 * (serverless protocol core: zero socket or background-thread dependencies). */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "quickjs-turbo-debug.h"
#include "quickjs-turbo.h"
#include <cassert>
#include <cstdio>
#include <cstring>

struct ConsumerCtx {
    int msg_count = 0;
    int signal_updates = 0;
};

static void on_send(const char *json, size_t len, void *opaque)
{
    auto *c = static_cast<ConsumerCtx *>(opaque);
    assert(json != nullptr && len > 0);
    c->msg_count++;
}

static void on_signal(QJSDebugSignal *sig, void *opaque)
{
    auto *c = static_cast<ConsumerCtx *>(opaque);
    (void)sig;
    c->signal_updates++;
}

int main()
{
    assert(QJS_DebugIsSupported() == 1);
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != nullptr);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != nullptr);

    ConsumerCtx cc;
    QJSCdpSession *session = QJS_CdpCreate(ctx, on_send, nullptr, &cc);
    assert(session != nullptr);

    QJSCdpEmbedderHooks hooks;
    std::memset(&hooks, 0, sizeof(hooks));
    hooks.struct_size = static_cast<uint32_t>(sizeof(hooks));
    hooks.on_signal_update = on_signal;
    QJS_CdpSetEmbedderHooks(session, &hooks, &cc);

    assert(QJS_CdpOnClientConnected(session) == 0);
    const char *req = "{\"id\":1,\"method\":\"Runtime.enable\"}";
    assert(QJS_CdpDispatch(session, req, std::strlen(req)) == 0);
    assert(cc.msg_count >= 1);
    assert(cc.signal_updates >= 1);

    QJS_CdpOnClientDisconnected(session);
    QJS_CdpDestroy(session);

    assert(JS_IsHardUnwindActive(rt) == 0);
    std::printf("INSTALLED_CDP_CORE_CONSUMER_PASS msgs=%d signals=%d\n", cc.msg_count,
                cc.signal_updates);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
