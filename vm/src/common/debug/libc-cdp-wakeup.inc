/* QuickJS-Turbo quickjs-libc idle event-loop CDP wakeup bridge.
 * Included into generated/libc/quickjs-libc.c when QJS_DEBUGGER=ON.
 */

static inline bool js_std_cdp_keep_alive(const JSThreadState *ts)
{
    return ts != NULL && ts->cdp_keep_alive_fn != NULL &&
           ts->cdp_keep_alive_fn(ts->cdp_opaque) != 0;
}

static inline bool js_std_has_event_sources(JSThreadState *ts)
{
    if (!ts)
        return false;
    if (js_std_cdp_keep_alive(ts))
        return true;
    if (!ts->can_js_os_poll)
        return false;
    return !list_empty(&ts->os_timers) || !list_empty(&ts->os_rw_handlers) ||
           !list_empty(&ts->port_list) || (!ts->recv_pipe && os_pending_signals != 0);
}

JS_LIBC_EXTERN void js_std_set_cdp_wakeup(JSRuntime *rt, intptr_t wakeup_handle,
                                          int (*poll_cb)(void *opaque),
                                          int (*keep_alive_fn)(void *opaque), void *opaque)
{
    JSThreadState *ts;
    if (!rt)
        return;
    ts = js_get_thread_state(rt);
    if (!ts)
        return;
    ts->cdp_wakeup_handle = wakeup_handle;
    ts->cdp_poll_cb = poll_cb;
    ts->cdp_keep_alive_fn = keep_alive_fn;
    ts->cdp_opaque = opaque;
}
