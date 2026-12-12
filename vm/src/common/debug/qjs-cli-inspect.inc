/* QuickJS-Turbo qjs CLI --inspect / --inspect-brk / --inspect-wait helper.
 * Included into generated/cli/qjs.c. When QJS_DEBUGGER=OFF, emits a clear
 * diagnostic instead of an opaque "unknown option" error.
 */

#if !defined(QJS_DEBUGGER) || (!defined(__EMSCRIPTEN__) && !defined(__wasi__))
static int qjs_cli_ascii_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z')
            ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
            cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb)
            return 0;
    }
    return *a == '\0' && *b == '\0';
}

static int qjs_cli_env_is_active(const char *val)
{
    return val && val[0] && strcmp(val, "0") != 0 && !qjs_cli_ascii_ieq(val, "false");
}
#endif

#ifdef QJS_DEBUGGER
#if !defined(__EMSCRIPTEN__) && !defined(__wasi__)
static int qjs_cli_parse_inspect_spec(const char *spec, char *host_buf, size_t host_cap,
                                      uint16_t *out_port)
{
    const char *colon;
    unsigned long pval;
    char *endp = NULL;

    snprintf(host_buf, host_cap, "127.0.0.1");
    *out_port = 9229;

    if (!spec || !spec[0])
        return 0;

    if (spec[0] == '[') {
        const char *rb = strchr(spec, ']');
        size_t hlen;
        if (!rb)
            return -1;
        hlen = (size_t)(rb - spec - 1);
        if (hlen == 0 || hlen >= host_cap)
            return -1;
        memcpy(host_buf, spec + 1, hlen);
        host_buf[hlen] = '\0';
        if (rb[1] == '\0')
            return 0;
        if (rb[1] != ':' || rb[2] == '\0')
            return -1;
        if (rb[2] < '0' || rb[2] > '9')
            return -1;
        pval = strtoul(rb + 2, &endp, 10);
        if (!endp || *endp != '\0' || pval > 65535ul)
            return -1;
        *out_port = (uint16_t)pval;
        return 0;
    }

    colon = strrchr(spec, ':');
    if (colon) {
        size_t hlen = (size_t)(colon - spec);
        if (strchr(spec, ':') != colon)
            return -1;
        if (colon[1] == '\0' || colon[1] < '0' || colon[1] > '9')
            return -1;
        if (hlen > 0) {
            if (hlen >= host_cap)
                return -1;
            memcpy(host_buf, spec, hlen);
            host_buf[hlen] = '\0';
        }
        pval = strtoul(colon + 1, &endp, 10);
        if (!endp || *endp != '\0' || pval > 65535ul)
            return -1;
        *out_port = (uint16_t)pval;
        return 0;
    }

    /* Digits only -> port; otherwise hostname/IP with default port 9229. */
    if (spec[0] >= '0' && spec[0] <= '9') {
        pval = strtoul(spec, &endp, 10);
        if (endp && *endp == '\0') {
            if (pval > 65535ul)
                return -1;
            *out_port = (uint16_t)pval;
            return 0;
        }
    }
    if (strlen(spec) >= host_cap)
        return -1;
    snprintf(host_buf, host_cap, "%s", spec);
    return 0;
}

static int qjs_cli_cdp_poll_cb(void *opaque)
{
    return QJS_CdpPoll((QJSCdpSession *)opaque);
}

static int qjs_cli_cdp_keep_alive_cb(void *opaque)
{
    return QJS_CdpShouldKeepAlive((const QJSCdpSession *)opaque);
}
#endif /* !__EMSCRIPTEN__ && !__wasi__ */

static int qjs_cli_inspect_start(JSRuntime *rt, JSContext *ctx, int inspect_mode, int inspect_brk,
                                 int inspect_wait, const char *inspect_spec,
                                 const char *target_title, const char *target_url,
                                 QJSCdpSession **out_session)
{
#if defined(__EMSCRIPTEN__) || defined(__wasi__)
    (void)rt;
    (void)ctx;
    (void)inspect_brk;
    (void)inspect_wait;
    (void)inspect_spec;
    (void)target_title;
    (void)target_url;
    *out_session = NULL;
    if (inspect_mode) {
        fprintf(stderr, "qjs: inspector server is not supported on this platform\n");
        return -1;
    }
    return 0;
#else
    QJSCdpSession *s = NULL;

    *out_session = NULL;
    if (inspect_mode) {
        char host_buf[128];
        uint16_t port = 9229;
        QJSCdpServerOptions opts;

        if (qjs_cli_parse_inspect_spec(inspect_spec, host_buf, sizeof(host_buf), &port) < 0) {
            fprintf(stderr,
                    "qjs: invalid inspector address '%s' (expected [host:]port, host, or "
                    "[ipv6][:port] such as [::1]:9229)\n",
                    inspect_spec ? inspect_spec : "");
            return -1;
        }
        QJS_CdpServerOptionsInit(&opts);
        opts.host = host_buf;
        opts.port = port;
        opts.break_on_start = inspect_brk ? 1 : 0;
        opts.wait_for_disconnect = inspect_wait ? 1 : 0;
        opts.console_flags = QJS_CDP_CONSOLE_DEFAULT;
        opts.target_title = (target_title && target_title[0]) ? target_title : "qjs";
        opts.target_url = (target_url && target_url[0]) ? target_url : "";
        s = QJS_CdpStartServer(ctx, &opts);
        if (!s) {
            fprintf(stderr, "qjs: cannot start inspector on %s:%" PRIu16 "\n", host_buf, port);
            return -1;
        }
    } else {
        const char *env_brk = getenv("QJS_INSPECT_BRK");
        const char *env_ins = getenv("QJS_INSPECT");
        const char *env_name = NULL;
        const char *env_val = NULL;
        if (qjs_cli_env_is_active(env_brk)) {
            env_name = "QJS_INSPECT_BRK";
            env_val = env_brk;
        } else if (qjs_cli_env_is_active(env_ins)) {
            env_name = "QJS_INSPECT";
            env_val = env_ins;
        } else {
            return 0;
        }
        s = QJS_CdpStartFromEnv(ctx);
        if (!s) {
            fprintf(stderr, "qjs: cannot start inspector from %s='%s'\n", env_name, env_val);
            return -1;
        }
    }

    js_std_set_cdp_wakeup(rt, QJS_CdpGetWakeupHandle(s), qjs_cli_cdp_poll_cb,
                          qjs_cli_cdp_keep_alive_cb, s);
    *out_session = s;

    if (inspect_brk || inspect_wait || QJS_CdpIsWaitingForDebugger(s)) {
        if (QJS_CdpWaitForAttach(s, -1) < 0)
            return -1;
    }
    return 0;
#endif
}

static void qjs_cli_inspect_stop(JSRuntime *rt, QJSCdpSession **psession)
{
#if defined(__EMSCRIPTEN__) || defined(__wasi__)
    (void)rt;
    if (psession)
        *psession = NULL;
#else
    if (!psession || !*psession)
        return;
    js_std_set_cdp_wakeup(rt, -1, NULL, NULL, NULL);
    QJS_CdpStopServer(*psession);
    *psession = NULL;
#endif
}
#else  /* !QJS_DEBUGGER */
static int qjs_cli_inspect_start(JSRuntime *rt, JSContext *ctx, int inspect_mode, int inspect_brk,
                                 int inspect_wait, const char *inspect_spec,
                                 const char *target_title, const char *target_url,
                                 void **out_session)
{
    const char *env_brk;
    const char *env_ins;
    const char *env_name = NULL;

    (void)rt;
    (void)ctx;
    (void)inspect_spec;
    (void)target_title;
    (void)target_url;
    if (out_session)
        *out_session = NULL;
    if (inspect_mode) {
        const char *flag =
            inspect_brk ? "--inspect-brk" : (inspect_wait ? "--inspect-wait" : "--inspect");
        fprintf(stderr, "qjs: '%s' requires a build configured with -DQJS_DEBUGGER=ON\n", flag);
        return -1;
    }
    env_brk = getenv("QJS_INSPECT_BRK");
    env_ins = getenv("QJS_INSPECT");
    if (qjs_cli_env_is_active(env_brk))
        env_name = "QJS_INSPECT_BRK";
    else if (qjs_cli_env_is_active(env_ins))
        env_name = "QJS_INSPECT";
    if (env_name) {
        fprintf(stderr,
                "qjs: %s requires a build configured with -DQJS_DEBUGGER=ON "
                "(continuing without inspector)\n",
                env_name);
    }
    return 0;
}

static void qjs_cli_inspect_stop(JSRuntime *rt, void **psession)
{
    (void)rt;
    if (psession)
        *psession = NULL;
}
#endif /* QJS_DEBUGGER */
