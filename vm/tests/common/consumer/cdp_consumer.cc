/* Clean installed SDK C++11 consumer verifying quickjs-turbo::qjs-cdp linkage,
 * visibility isolation (QJS_CDP_EXTERN vs JS_EXTERN), and loopback server startup. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "quickjs-turbo-debug.h"
#include <cassert>
#include <cstdio>

int main()
{
    assert(QJS_DebugIsSupported() == 1);
    JSRuntime *rt = JS_NewRuntime();
    assert(rt != nullptr);
    JSContext *ctx = JS_NewContext(rt);
    assert(ctx != nullptr);

    QJSCdpServerOptions opts;
    QJS_CdpServerOptionsInit(&opts);
    opts.host = "127.0.0.1";
    opts.port = 0;
    opts.silent_banner = 1;

    QJSCdpSession *session = QJS_CdpStartServer(ctx, &opts);
    assert(session != nullptr);
    assert(QJS_CdpGetBoundPort(session) > 0);
    assert(QJS_CdpGetUuid(session)[0] != '\0');
    std::printf("INSTALLED_CDP_CONSUMER_PASS port=%u\n",
                static_cast<unsigned>(QJS_CdpGetBoundPort(session)));
    QJS_CdpStopServer(session);

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
