"""Keep pinned libc inputs intact and isolate its bounded file-buffer growth and CDP wakeup."""

import hashlib
import json
from pathlib import Path

SOURCE_SHA256 = "60b8af33a1404a842f00de2ccf70d97ebc9a789bdcbe075a6c01b4df47c081a6"


def _apply_replace_once(text, old, new, label):
    if text.count(old) != 1:
        raise ValueError(f"upstream libc changed: review {label} anchor (count={text.count(old)})")
    return text.replace(old, new, 1)


def _apply_cdp_wakeup_overlay(text):
    # 1. Extend JSThreadState with CDP wakeup fields at end of struct.
    text = _apply_replace_once(
        text,
        "    JSInterruptHandler *prev_interrupt_handler;\n"
        "    void *prev_interrupt_opaque;\n"
        "} JSThreadState;",
        "    JSInterruptHandler *prev_interrupt_handler;\n"
        "    void *prev_interrupt_opaque;\n"
        "    intptr_t cdp_wakeup_handle;\n"
        "    int (*cdp_poll_cb)(void *opaque);\n"
        "    int (*cdp_keep_alive_fn)(void *opaque);\n"
        "    void *cdp_opaque;\n"
        "    uint32_t cdp_win_wait_offset;\n"
        "} JSThreadState;",
        "JSThreadState",
    )

    # 2. Include helper definitions right after js_get_thread_state.
    text = _apply_replace_once(
        text,
        "static JSThreadState *js_get_thread_state(JSRuntime *rt)\n"
        "{\n"
        "    return (JSThreadState *)js_std_cmd(/*GetOpaque*/0, rt);\n"
        "}\n",
        "static JSThreadState *js_get_thread_state(JSRuntime *rt)\n"
        "{\n"
        "    return (JSThreadState *)js_std_cmd(/*GetOpaque*/0, rt);\n"
        "}\n"
        '#include "src/common/debug/libc-cdp-wakeup.inc"\n',
        "js_get_thread_state",
    )

    # 3. Initialize cdp_wakeup_handle = -1 in js_std_init_handlers (0 is stdin FD on POSIX).
    text = _apply_replace_once(
        text,
        "    ts->next_timer_id = 1;\n\n    js_set_thread_state(rt, ts);\n",
        "    ts->next_timer_id = 1;\n"
        "    ts->cdp_wakeup_handle = -1;\n\n"
        "    js_set_thread_state(rt, ts);\n",
        "js_std_init_handlers",
    )

    # 4. Clear CDP wakeup fields in js_std_free_handlers.
    text = _apply_replace_once(
        text,
        "void js_std_free_handlers(JSRuntime *rt)\n"
        "{\n"
        "    JSThreadState *ts = js_get_thread_state(rt);\n"
        "    struct list_head *el, *el1;\n",
        "void js_std_free_handlers(JSRuntime *rt)\n"
        "{\n"
        "    JSThreadState *ts = js_get_thread_state(rt);\n"
        "    struct list_head *el, *el1;\n"
        "    ts->cdp_wakeup_handle = -1;\n"
        "    ts->cdp_poll_cb = NULL;\n"
        "    ts->cdp_keep_alive_fn = NULL;\n"
        "    ts->cdp_opaque = NULL;\n",
        "js_std_free_handlers",
    )

    # 5. Patch Windows and POSIX js_os_poll_internal separately (identical early-exit anchor).
    win_marker = "#if defined(_WIN32)\nstatic int js_os_poll_internal("
    posix_marker = "#else // !defined(_WIN32)\nstatic int js_os_poll_internal("
    end_marker = "#endif // defined(_WIN32)\n"
    if text.count(win_marker) != 1 or text.count(posix_marker) != 1:
        raise ValueError("upstream libc changed: review js_os_poll_internal platform boundaries")
    win_start = text.index(win_marker)
    posix_start = text.index(posix_marker, win_start)
    posix_end = text.index(end_marker, posix_start)

    win_sec = text[win_start:posix_start]
    win_sec = _apply_replace_once(
        win_sec,
        "    int min_delay, count;\n",
        "    int min_delay, count, cdp_handle_idx = -1, cdp_worker_overflow = 0;\n",
        "win32 poll locals",
    )
    win_sec = _apply_replace_once(
        win_sec,
        "        if (min_delay < 0)\n"
        "            if (list_empty(&ts->os_rw_handlers) && list_empty(&ts->port_list))\n"
        "                return -1; /* no more events */\n",
        "        if (min_delay < 0)\n"
        "            if (list_empty(&ts->os_rw_handlers) && list_empty(&ts->port_list) &&\n"
        "                !js_std_cdp_keep_alive(ts))\n"
        "                return -1; /* no more events */\n",
        "win32 poll early exit",
    )
    win_sec = _apply_replace_once(
        win_sec,
        "    count = 0;\n",
        "    count = 0;\n"
        "    if (ts->cdp_poll_cb && ts->cdp_wakeup_handle != -1) {\n"
        "        cdp_handle_idx = count;\n"
        "        handles[count++] = (HANDLE)ts->cdp_wakeup_handle;\n"
        "    }\n",
        "win32 poll reserve wakeup handle",
    )
    win_sec = _apply_replace_once(
        win_sec,
        "    if (flags & JS_OS_POLL_WORKERS) {\n"
        "        list_for_each(el, &ts->port_list) {\n"
        "            JSWorkerMessageHandler *port = list_entry(el, JSWorkerMessageHandler, link);\n"
        "            if (JS_IsNull(port->on_message_func))\n"
        "                continue;\n"
        "            handles[count++] = port->recv_pipe->waker.handle;\n"
        "            if (count == (int)countof(handles))\n"
        "                break;\n"
        "        }\n"
        "    }\n",
        "    if (flags & JS_OS_POLL_WORKERS) {\n"
        "        int total_ports = 0;\n"
        "        int avail = (int)countof(handles) - count;\n"
        "        list_for_each(el, &ts->port_list) {\n"
        "            JSWorkerMessageHandler *port = list_entry(el, JSWorkerMessageHandler, link);\n"
        "            if (!JS_IsNull(port->on_message_func))\n"
        "                total_ports++;\n"
        "        }\n"
        "        if (total_ports <= avail) {\n"
        "            list_for_each(el, &ts->port_list) {\n"
        "                JSWorkerMessageHandler *port = list_entry(el, JSWorkerMessageHandler, link);\n"
        "                if (JS_IsNull(port->on_message_func))\n"
        "                    continue;\n"
        "                handles[count++] = port->recv_pipe->waker.handle;\n"
        "            }\n"
        "        } else if (avail > 0) {\n"
        "            int start_idx = (int)(ts->cdp_win_wait_offset % (uint32_t)total_ports);\n"
        "            int idx = 0, added = 0;\n"
        "            if (cdp_handle_idx >= 0 &&\n"
        "                WaitForSingleObject((HANDLE)ts->cdp_wakeup_handle, 0) == WAIT_OBJECT_0) {\n"
        "                (void)ts->cdp_poll_cb(ts->cdp_opaque);\n"
        "                goto done;\n"
        "            }\n"
        "            list_for_each(el, &ts->port_list) {\n"
        "                JSWorkerMessageHandler *port = list_entry(el, JSWorkerMessageHandler, link);\n"
        "                if (JS_IsNull(port->on_message_func))\n"
        "                    continue;\n"
        "                if (WaitForSingleObject(port->recv_pipe->waker.handle, 0) == WAIT_OBJECT_0) {\n"
        "                    if (handle_posted_message(rt, ctx, port))\n"
        "                        goto done;\n"
        "                }\n"
        "            }\n"
        "            list_for_each(el, &ts->port_list) {\n"
        "                JSWorkerMessageHandler *port = list_entry(el, JSWorkerMessageHandler, link);\n"
        "                if (JS_IsNull(port->on_message_func))\n"
        "                    continue;\n"
        "                if (idx >= start_idx && added < avail) {\n"
        "                    handles[count++] = port->recv_pipe->waker.handle;\n"
        "                    added++;\n"
        "                }\n"
        "                idx++;\n"
        "            }\n"
        "            if (added < avail) {\n"
        "                idx = 0;\n"
        "                list_for_each(el, &ts->port_list) {\n"
        "                    JSWorkerMessageHandler *port = list_entry(el, JSWorkerMessageHandler, link);\n"
        "                    if (JS_IsNull(port->on_message_func))\n"
        "                        continue;\n"
        "                    if (idx < start_idx && added < avail) {\n"
        "                        handles[count++] = port->recv_pipe->waker.handle;\n"
        "                        added++;\n"
        "                    }\n"
        "                    idx++;\n"
        "                }\n"
        "            }\n"
        "            ts->cdp_win_wait_offset = (uint32_t)((start_idx + 1) % total_ports);\n"
        "            cdp_worker_overflow = 1;\n"
        "        }\n"
        "    }\n",
        "win32 poll worker overflow rotation",
    )
    win_sec = _apply_replace_once(
        win_sec,
        "        ret = WaitForMultipleObjects(count, handles, FALSE, timeout);\n"
        "        if (ret < (DWORD)count) {\n"
        "            list_for_each(el, &ts->os_rw_handlers) {\n"
        "                rh = list_entry(el, JSOSRWHandler, link);\n"
        "                if (rh->fd == 0 && !JS_IsNull(rh->rw_func[0])) {\n",
        "        if (cdp_worker_overflow && (timeout == INFINITE || timeout > 10))\n"
        "            timeout = 10;\n"
        "        ret = WaitForMultipleObjects(count, handles, FALSE, timeout);\n"
        "        if (ret < (DWORD)count) {\n"
        "            if (cdp_handle_idx >= 0 && ret == (DWORD)cdp_handle_idx) {\n"
        "                (void)ts->cdp_poll_cb(ts->cdp_opaque);\n"
        "                goto done;\n"
        "            }\n"
        "            list_for_each(el, &ts->os_rw_handlers) {\n"
        "                rh = list_entry(el, JSOSRWHandler, link);\n"
        "                if (rh->fd == 0 && !JS_IsNull(rh->rw_func[0]) &&\n"
        "                    (HANDLE)_get_osfhandle(rh->fd) == handles[ret]) {\n",
        "win32 poll dispatch wakeup handle",
    )

    posix_sec = text[posix_start:posix_end]
    posix_sec = _apply_replace_once(
        posix_sec,
        "        if (min_delay < 0)\n"
        "            if (list_empty(&ts->os_rw_handlers) && list_empty(&ts->port_list))\n"
        "                return -1; /* no more events */\n",
        "        if (min_delay < 0)\n"
        "            if (list_empty(&ts->os_rw_handlers) && list_empty(&ts->port_list) &&\n"
        "                !js_std_cdp_keep_alive(ts))\n"
        "                return -1; /* no more events */\n",
        "posix poll early exit",
    )
    posix_sec = _apply_replace_once(
        posix_sec,
        "    if (nfds == 0) {\n",
        "    if (ts->cdp_poll_cb && ts->cdp_wakeup_handle != -1)\n"
        "        nfds++;\n"
        "    if (nfds == 0) {\n",
        "posix poll count wakeup fd",
    )
    posix_sec = _apply_replace_once(
        posix_sec,
        "    // FIXME(bnoordhuis) the loop below is quadratic in theory but\n",
        "    if (ts->cdp_poll_cb && ts->cdp_wakeup_handle != -1)\n"
        "        *pfd++ = (struct pollfd){(int)ts->cdp_wakeup_handle, POLLIN, 0};\n"
        "    // FIXME(bnoordhuis) the loop below is quadratic in theory but\n",
        "posix poll register wakeup fd",
    )
    posix_sec = _apply_replace_once(
        posix_sec,
        "    for (pfd = pfds; poll_nfds-- > 0; pfd++) {\n",
        "    for (pfd = pfds; poll_nfds-- > 0; pfd++) {\n"
        "        if (ts->cdp_poll_cb && ts->cdp_wakeup_handle != -1 &&\n"
        "            pfd->fd == (int)ts->cdp_wakeup_handle) {\n"
        "            if (pfd->revents & (POLLIN | POLLHUP | POLLERR)) {\n"
        "                (void)ts->cdp_poll_cb(ts->cdp_opaque);\n"
        "                goto done;\n"
        "            }\n"
        "            continue;\n"
        "        }\n",
        "posix poll dispatch wakeup fd",
    )

    text = text[:win_start] + win_sec + posix_sec + text[posix_end:]

    # 6. Patch js_std_loop and js_std_await for zero-os-import idle CDP wakeup & keep-alive.
    text = _apply_replace_once(
        text,
        "        js_std_promise_rejection_check(ctx);\n"
        "\n"
        "        if (!ts->can_js_os_poll || js_os_poll(ctx))\n"
        "            break;\n",
        "        if (ts->cdp_poll_cb && ts->cdp_poll_cb(ts->cdp_opaque) > 0)\n"
        "            continue;\n"
        "\n"
        "        js_std_promise_rejection_check(ctx);\n"
        "\n"
        "        if ((!ts->can_js_os_poll && !js_std_cdp_keep_alive(ts)) || js_os_poll(ctx))\n"
        "            break;\n",
        "js_std_loop",
    )
    text = _apply_replace_once(
        text,
        "            if (err == 0)\n"
        "                js_std_promise_rejection_check(ctx);\n"
        "            if (ts->can_js_os_poll)\n"
        "                js_os_poll(ctx);\n",
        "            if (ts->cdp_poll_cb) {\n"
        "                if (ts->cdp_poll_cb(ts->cdp_opaque) > 0)\n"
        "                    continue;\n"
        "                if (err == 0) {\n"
        "                    js_std_promise_rejection_check(ctx);\n"
        "                    if (!js_std_has_event_sources(ts)) {\n"
        "                        JS_FreeValue(ctx, obj);\n"
        "                        ret = JS_UNDEFINED;\n"
        "                        break;\n"
        "                    }\n"
        "                    if (js_os_poll(ctx) != 0 &&\n"
        "                        (JS_HasException(ctx) || !js_std_has_event_sources(ts))) {\n"
        "                        JS_FreeValue(ctx, obj);\n"
        "                        ret = JS_HasException(ctx) ? JS_EXCEPTION : JS_UNDEFINED;\n"
        "                        break;\n"
        "                    }\n"
        "                }\n"
        "            } else {\n"
        "                if (err == 0)\n"
        "                    js_std_promise_rejection_check(ctx);\n"
        "                if (ts->can_js_os_poll)\n"
        "                    js_os_poll(ctx);\n"
        "            }\n",
        "js_std_await",
    )
    return text


def compiler_input(root, build, debugger=False):
    root, build = Path(root), Path(build)
    original = root / "quickjs-libc.c"
    if not original.is_file() and (root.parent / "quickjs-libc.c").is_file():
        original = root.parent / "quickjs-libc.c"
    raw = original.read_bytes()
    data = raw.replace(b"\r\n", b"\n")
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError("upstream libc changed: review the file-loading overlay")
    text = data.decode("utf-8")
    signature = "uint8_t *js_load_file(JSContext *ctx, size_t *pbuf_len, const char *filename)\n"
    if text.count(signature) != 1:
        raise ValueError("review upstream file-loading function boundary")
    start = text.index(signature)
    end = text.index("/* load and evaluate a file */", start)
    legacy = text[start:end].replace(
        "uint8_t *js_load_file(", "static uint8_t *js_load_file_legacy(", 1
    )
    if legacy.count("static uint8_t *js_load_file_legacy(") != 1 or "js_load_file_legacy" in text:
        raise ValueError("review legacy file-loader identity")
    shared = root / "src/common/io/file-load.inc"
    head = text[:start]
    tail = text[end:]
    if debugger:
        combined = _apply_cdp_wakeup_overlay(
            '#line 1 "'
            + original.as_posix()
            + '"\n'
            + head
            + legacy
            + '#include "src/common/io/file-load.inc"\n'
            + "#line "
            + str(text[:end].count("\n") + 1)
            + ' "'
            + original.as_posix()
            + '"\n'
            + tail
        )
        content = combined.encode("utf-8")
    else:
        content = (
            '#line 1 "'
            + original.as_posix()
            + '"\n'
            + head
            + legacy
            + '#include "src/common/io/file-load.inc"\n'
            + "#line "
            + str(text[:end].count("\n") + 1)
            + ' "'
            + original.as_posix()
            + '"\n'
            + tail
        ).encode("utf-8")
    # Keep this separate from the private core's value64 quickjs.h overlay.
    directory = build.resolve() / "generated/libc"
    directory.mkdir(parents=True, exist_ok=True)
    target = directory / "quickjs-libc.c"
    if not target.exists() or target.read_bytes() != content:
        target.write_bytes(content)
    receipt = dict(
        schema=1,
        upstream_source=str(original),
        upstream_source_sha256=SOURCE_SHA256,
        upstream_checkout_sha256=hashlib.sha256(raw).hexdigest(),
        original_file_modified=False,
        shared_source=str(shared),
        shared_source_sha256=hashlib.sha256(shared.read_bytes()).hexdigest(),
        compiler_input=str(target),
        compiler_input_sha256=hashlib.sha256(content).hexdigest(),
        mechanism="Geometric streaming reads, then exact-size input handoff before parsing",
        ablation="QJS_DISABLE_FILE_LOAD_GROWTH presence, checked per load; original body and allocation policy",
        compaction_ablation="QJS_DISABLE_FILE_LOAD_COMPACT presence retains geometric spare capacity",
        scope="Declared libc overlay only; original loader when source overlays are disabled",
    )
    if debugger:
        cdp_inc = root / "src/common/debug/libc-cdp-wakeup.inc"
        receipt["debugger"] = True
        receipt["cdp_wakeup_source"] = str(cdp_inc)
        receipt["cdp_wakeup_source_sha256"] = hashlib.sha256(cdp_inc.read_bytes()).hexdigest()
    (directory / "FILE-LOADER.json").write_text(
        json.dumps(receipt, indent=2) + "\n", encoding="utf-8"
    )
    return target
