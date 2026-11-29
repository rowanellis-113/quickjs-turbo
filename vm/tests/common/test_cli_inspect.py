"""End-to-end M3 CLI --inspect / --inspect-brk / --inspect-wait and idle loop test suite."""

import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
BANNER_RE = re.compile(r"Debugger listening on ws://([^:\s]+|\[[^\]]+\]):(\d+)/([0-9a-f-]+)")


def http_get(host, port, path):
    with socket.create_connection((host, port), timeout=5.0) as sock:
        req = f"GET {path} HTTP/1.1\r\nHost: {host}:{port}\r\nConnection: close\r\n\r\n"
        sock.sendall(req.encode("ascii"))
        chunks = []
        while True:
            data = sock.recv(4096)
            if not data:
                break
            chunks.append(data)
    raw = b"".join(chunks)
    header, _, body = raw.partition(b"\r\n\r\n")
    return header.decode("utf-8", errors="replace"), body.decode("utf-8", errors="replace")


class WsClient:
    """Minimal pure-stdlib RFC 6455 masked WebSocket client for CDP CLI tests."""

    def __init__(self, host, port, uuid_path):
        self.sock = socket.create_connection((host, port), timeout=10.0)
        self.sock.settimeout(10.0)
        self.buf = bytearray()
        self.seq = 0
        self.events = []

        key = base64.b64encode(os.urandom(16)).decode("ascii")
        expected_accept = base64.b64encode(
            hashlib.sha1((key + WS_GUID).encode("ascii")).digest()
        ).decode("ascii")
        req = (
            f"GET /{uuid_path} HTTP/1.1\r\n"
            f"Host: {host}:{port}\r\n"
            f"Upgrade: websocket\r\n"
            f"Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            f"Sec-WebSocket-Version: 13\r\n\r\n"
        )
        self.sock.sendall(req.encode("ascii"))
        while b"\r\n\r\n" not in self.buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("EOF during WebSocket handshake")
            self.buf.extend(chunk)
        hdr_end = self.buf.index(b"\r\n\r\n") + 4
        hdr = bytes(self.buf[:hdr_end]).decode("utf-8", errors="replace")
        del self.buf[:hdr_end]
        if "101 Switching Protocols" not in hdr or expected_accept not in hdr:
            raise RuntimeError(f"WebSocket handshake failed: {hdr!r}")

    def _read_exact(self, n):
        while len(self.buf) < n:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("WebSocket closed")
            self.buf.extend(chunk)
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out

    def send_frame(self, opcode, payload):
        mask = os.urandom(4)
        length = len(payload)
        hdr = bytearray([0x80 | (opcode & 0x0F)])
        if length <= 125:
            hdr.append(0x80 | length)
        elif length <= 65535:
            hdr.append(0x80 | 126)
            hdr.extend(struct.pack("!H", length))
        else:
            hdr.append(0x80 | 127)
            hdr.extend(struct.pack("!Q", length))
        hdr.extend(mask)
        masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
        self.sock.sendall(bytes(hdr) + masked)

    def send_text(self, text):
        self.send_frame(0x1, text.encode("utf-8"))

    def recv_message(self):
        while True:
            b0, b1 = self._read_exact(2)
            opcode = b0 & 0x0F
            masked = (b1 & 0x80) != 0
            length = b1 & 0x7F
            if length == 126:
                (length,) = struct.unpack("!H", self._read_exact(2))
            elif length == 127:
                (length,) = struct.unpack("!Q", self._read_exact(8))
            mask = self._read_exact(4) if masked else None
            payload = self._read_exact(length)
            if mask:
                payload = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
            if opcode == 0x9:
                self.send_frame(0xA, payload)
                continue
            if opcode == 0x8:
                raise EOFError("WebSocket Close received")
            if opcode == 0x1:
                return json.loads(payload.decode("utf-8"))

    def send_call(self, method, **params):
        self.seq += 1
        req_id = self.seq
        msg = {"id": req_id, "method": method}
        if params:
            msg["params"] = params
        self.send_text(json.dumps(msg))
        return req_id

    def call(self, method, **params):
        req_id = self.send_call(method, **params)
        while True:
            reply = self.recv_message()
            if reply.get("id") == req_id:
                return reply
            if "method" in reply:
                self.events.append(reply)

    def wait_event(self, method, predicate=None):
        for idx, ev in enumerate(self.events):
            if ev.get("method") == method and (predicate is None or predicate(ev)):
                return self.events.pop(idx)
        while True:
            msg = self.recv_message()
            if msg.get("method") == method and (predicate is None or predicate(msg)):
                return msg
            if "method" in msg:
                self.events.append(msg)

    def close(self):
        try:
            self.send_frame(0x8, struct.pack("!H", 1000))
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass


def read_banner(proc):
    deadline = time.monotonic() + 10.0
    lines = []
    while time.monotonic() < deadline:
        line = proc.stderr.readline()
        if not line:
            break
        lines.append(line)
        m = BANNER_RE.search(line)
        if m:
            host = m.group(1)
            if host.startswith("[") and host.endswith("]"):
                host = host[1:-1]
            return host, int(m.group(2)), m.group(3)
    raise RuntimeError(f"Did not receive inspector banner; stderr={''.join(lines)!r}")


def spawn_qjs(cmd_prefix, args, env=None):
    full_env = os.environ.copy()
    full_env.pop("QJS_INSPECT", None)
    full_env.pop("QJS_INSPECT_BRK", None)
    if env:
        full_env.update(env)
    return subprocess.Popen(
        cmd_prefix + args,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        env=full_env,
    )


def finish_proc(proc, timeout=10.0):
    out, err = proc.communicate(timeout=timeout)
    return proc.returncode, out, err


def test_idle_wait_zero_timers(cmd_prefix):
    proc = spawn_qjs(cmd_prefix, ["--inspect-wait=127.0.0.1:0", "-e", "globalThis.val = 41;"])
    ws = None
    try:
        host, port, uuid = read_banner(proc)
        assert host == "127.0.0.1" and port > 0

        hdr, ver_body = http_get(host, port, "/json/version")
        assert "200 OK" in hdr, hdr
        ver = json.loads(ver_body)
        assert "quickjs-turbo/" in ver["Browser"]

        hdr, list_body = http_get(host, port, "/json/list")
        assert "200 OK" in hdr, hdr
        targets = json.loads(list_body)
        assert len(targets) == 1 and targets[0]["type"] == "node"
        assert f"ws://127.0.0.1:{port}/{uuid}" == targets[0]["webSocketDebuggerUrl"]
        assert "&ws=ws://" not in targets[0]["devtoolsFrontendUrl"]

        ws = WsClient(host, port, uuid)
        assert "result" in ws.call("Runtime.enable")
        r = ws.call("Runtime.evaluate", expression="val + 1", returnByValue=True)
        assert r["result"]["result"]["value"] == 42, r

        r = ws.call("Runtime.evaluate", expression="console.log('CLI_LOG', 99)", returnByValue=True)
        assert "result" in r, r
        ev = ws.wait_event("Runtime.consoleAPICalled")
        assert ev["params"]["type"] == "log"
        assert ev["params"]["args"][0]["value"] == "CLI_LOG"

        ws.close()
        ws = None
        rc, out, _ = finish_proc(proc)
        assert rc == 0, f"expected rc=0, got {rc}"
        assert "Debugger listening on" not in out
        assert "CLI_LOG 99" in out
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def test_inspect_brk_devtools_flow(cmd_prefix, tmp_dir):
    script = tmp_dir / "app.js"
    script.write_text(
        "function add(a, b) {\n"
        "  let sum = a + b;\n"
        "  return sum;\n"
        "}\n"
        "console.log('RES=' + add(20, 22));\n"
        "os.setTimeout(() => {\n"
        "  console.log('TIMER_DONE');\n"
        "}, 30);\n"
        "//# sourceMappingURL=app.js.map\n",
        encoding="utf-8",
    )
    proc = spawn_qjs(cmd_prefix, ["--inspect-brk=127.0.0.1:0", "--std", str(script)])
    ws = None
    try:
        host, port, uuid = read_banner(proc)
        ws = WsClient(host, port, uuid)
        assert "result" in ws.call("Runtime.enable")
        assert "result" in ws.call("Debugger.enable")
        assert "result" in ws.call("Runtime.runIfWaitingForDebugger")

        # Must pause on first user statement in app.js (NOT inside --std internal <input> stub).
        paused = ws.wait_event("Debugger.paused")
        top_url = paused["params"]["callFrames"][0]["url"]
        assert "app.js" in top_url, paused
        sp = ws.wait_event(
            "Debugger.scriptParsed", lambda e: "app.js" in e["params"].get("url", "")
        )
        assert sp["params"]["sourceMapURL"] == "app.js.map", sp

        # Set breakpoint inside add() via urlRegex.
        bp = ws.call(
            "Debugger.setBreakpointByUrl",
            lineNumber=1,
            urlRegex=r".*app\.js",
        )
        assert len(bp["result"]["locations"]) >= 1, bp
        bp_id = bp["result"]["breakpointId"]

        assert "result" in ws.call("Debugger.resume")
        paused2 = ws.wait_event("Debugger.paused")
        cf = paused2["params"]["callFrames"][0]
        assert cf["functionName"] == "add", paused2
        assert bp_id in paused2["params"].get("hitBreakpoints", []), paused2

        # Watch evaluation and variable mutation on paused call frame.
        w1 = ws.call(
            "Debugger.evaluateOnCallFrame",
            callFrameId=cf["callFrameId"],
            expression="a + b",
            returnByValue=True,
        )
        assert w1["result"]["result"]["value"] == 42, w1
        assert "result" in ws.call(
            "Debugger.setVariableValue",
            scopeNumber=0,
            variableName="a",
            newValue={"value": 100},
            callFrameId=cf["callFrameId"],
        )
        cf3 = cf
        for _ in range(4):
            assert "result" in ws.call("Debugger.stepOver")
            paused3 = ws.wait_event("Debugger.paused")
            cf3 = paused3["params"]["callFrames"][0]
            if cf3["location"]["lineNumber"] >= 2:
                break
        assert cf3["location"]["lineNumber"] == 2, cf3
        w2 = ws.call(
            "Debugger.evaluateOnCallFrame",
            callFrameId=cf3["callFrameId"],
            expression="sum",
            returnByValue=True,
        )
        assert w2["result"]["result"]["value"] == 122, w2

        # Resume and keep WS open: CLI must exit automatically after the 30ms timer completes!
        assert "result" in ws.call("Debugger.resume")
        rc, out, _ = finish_proc(proc)
        assert rc == 0, f"expected rc=0, got {rc}"
        assert "RES=122" in out, out
        assert "TIMER_DONE" in out, out
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def test_inspect_active_timer_wakeup_and_auto_exit(cmd_prefix, tmp_dir):
    script = tmp_dir / "timer.js"
    script.write_text(
        "globalThis.injected = 0;\n"
        "os.setTimeout(() => {\n"
        "  console.log('INJECTED=' + globalThis.injected);\n"
        "}, 400);\n",
        encoding="utf-8",
    )
    proc = spawn_qjs(cmd_prefix, ["--inspect=127.0.0.1:0", "--std", str(script)])
    ws = None
    try:
        host, port, uuid = read_banner(proc)
        t0 = time.monotonic()
        ws = WsClient(host, port, uuid)
        r = ws.call("Runtime.evaluate", expression="globalThis.injected = 777", returnByValue=True)
        elapsed_ms = (time.monotonic() - t0) * 1000.0
        assert r["result"]["result"]["value"] == 777, r
        assert elapsed_ms < 2000.0, elapsed_ms
        # Keep WS open; CLI must auto-exit once the 400ms timer completes.
        rc, out, _ = finish_proc(proc)
        assert rc == 0, f"expected rc=0, got {rc}"
        assert "INJECTED=777" in out, out
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def test_hot_first_attach_in_sync_loop(cmd_prefix, tmp_dir):
    script = tmp_dir / "hot_work.js"
    script.write_text(
        "function afterWork(acc) {\n"
        "  console.log('AFTER_WORK:' + acc);\n"
        "}\n"
        "function work() {\n"
        "  console.log('WORK_READY');\n"
        "  const deadline = Date.now() + 1500;\n"
        "  let acc = 0;\n"
        "  while (Date.now() < deadline) {\n"
        "    for (let i = 0; i < 2000; i++) acc = (acc + i) | 0;\n"
        "  }\n"
        "  os.setTimeout(() => afterWork(acc), 25);\n"
        "}\n"
        "work();\n",
        encoding="utf-8",
    )
    proc = spawn_qjs(cmd_prefix, ["--inspect=127.0.0.1:0", "--std", script.as_posix()])
    ws = None
    try:
        host, port, uuid = read_banner(proc)
        ready_line = ""
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            line = proc.stdout.readline()
            if not line:
                break
            if "WORK_READY" in line:
                ready_line = line
                break
        assert "WORK_READY" in ready_line, "script did not reach WORK_READY"

        t0 = time.monotonic()
        ws = WsClient(host, port, uuid)
        en = ws.call("Debugger.enable")
        en_ms = (time.monotonic() - t0) * 1000.0
        assert "result" in en, en
        assert en_ms < 1000.0, f"Debugger.enable waited for loop end ({en_ms:.1f} ms)"

        assert "result" in ws.call("Debugger.pause")
        paused = ws.wait_event("Debugger.paused")
        frame_names = [cf.get("functionName", "") for cf in paused["params"]["callFrames"]]
        assert "work" in frame_names, f"expected 'work' frame in hot pause, got {frame_names}"

        assert "result" in ws.call("Debugger.resume")
        rc, out, _ = finish_proc(proc)
        assert rc == 0, f"expected rc=0, got {rc}"
        assert "AFTER_WORK:" in out, out
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()

    # P1-01a: Read-only Runtime.evaluate queued FIRST must not block subsequent
    # Debugger.enable + Debugger.pause from pausing inside the active work() loop.
    proc2 = spawn_qjs(cmd_prefix, ["--inspect=127.0.0.1:0", "--std", script.as_posix()])
    ws = None
    try:
        host, port, uuid = read_banner(proc2)
        ready_line = ""
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            line = proc2.stdout.readline()
            if not line:
                break
            if "WORK_READY" in line:
                ready_line = line
                break
        assert "WORK_READY" in ready_line, "script did not reach WORK_READY (queued eval)"

        t0 = time.monotonic()
        ws = WsClient(host, port, uuid)
        eval_id = ws.send_call("Runtime.evaluate", expression="1 + 2", returnByValue=True)
        en_id = ws.send_call("Debugger.enable")
        pause_id = ws.send_call("Debugger.pause")

        replies = {}
        paused = None
        paused_ms = None
        wait_deadline = time.monotonic() + 10.0
        while time.monotonic() < wait_deadline and (
            paused is None
            or eval_id not in replies
            or en_id not in replies
            or pause_id not in replies
        ):
            msg = ws.recv_message()
            if "id" in msg:
                replies[msg["id"]] = msg
            elif msg.get("method") == "Debugger.paused" and paused is None:
                paused = msg
                paused_ms = (time.monotonic() - t0) * 1000.0

        assert paused is not None, f"missing Debugger.paused; replies={replies}"
        assert paused_ms < 1000.0, f"queued eval blocked Debugger.pause ({paused_ms:.1f} ms)"
        frame_names = [cf.get("functionName", "") for cf in paused["params"]["callFrames"]]
        assert "work" in frame_names, f"expected 'work' frame with queued eval, got {frame_names}"
        assert "result" in replies.get(en_id, {}), replies
        assert "result" in replies.get(pause_id, {}), replies
        assert replies[eval_id]["result"]["result"].get("value") == 3, replies[eval_id]

        assert "result" in ws.call("Debugger.resume")
        rc, out, _ = finish_proc(proc2)
        assert rc == 0, f"expected rc=0, got {rc}"
        assert "AFTER_WORK:" in out, out
    finally:
        if ws is not None:
            ws.close()
        if proc2.poll() is None:
            proc2.kill()
            proc2.wait()


def test_signal_interrupt_top_level_await(cmd_prefix, tmp_dir):
    if os.name == "nt" or not hasattr(signal, "SIGUSR1"):
        return
    # Skip signal delivery through emulators that do not forward SIGUSR1 to guest.
    if len(cmd_prefix) > 1 and any("qemu" in part for part in cmd_prefix[:-1]):
        return

    mod = tmp_dir / "sig_await.mjs"
    mod.write_text(
        "import * as os from 'qjs:os';\n"
        "const [rfd, wfd] = os.pipe();\n"
        "let sigHits = 0;\n"
        "os.setReadHandler(rfd, () => {});\n"
        "os.signal(os.SIGUSR1, () => { sigHits++; });\n"
        "console.log('AWAIT_ARMED');\n"
        "const val = await new Promise(r => os.setTimeout(() => r(42), 350));\n"
        "os.setReadHandler(rfd, null);\n"
        "os.signal(os.SIGUSR1, null);\n"
        "os.close(rfd);\n"
        "os.close(wfd);\n"
        "console.log('AWAIT_VAL=' + val + ' SIG=' + sigHits);\n",
        encoding="utf-8",
    )

    # Test BOTH without inspector (no CDP wakeup registered) and with --inspect-wait.
    for extra_args, use_ws in (([], False), (["--inspect-wait=127.0.0.1:0"], True)):
        proc = spawn_qjs(cmd_prefix, extra_args + ["-m", mod.as_posix()])
        ws = None
        try:
            if use_ws:
                host, port, uuid = read_banner(proc)
                ws = WsClient(host, port, uuid)
            armed = False
            deadline = time.monotonic() + 5.0
            while time.monotonic() < deadline:
                line = proc.stdout.readline()
                if not line:
                    break
                if "AWAIT_ARMED" in line:
                    armed = True
                    break
            assert armed, f"sig_await did not arm ({extra_args})"
            time.sleep(0.08)
            os.kill(proc.pid, signal.SIGUSR1)
            if use_ws:
                got_line = ""
                val_deadline = time.monotonic() + 5.0
                while time.monotonic() < val_deadline:
                    line = proc.stdout.readline()
                    if not line:
                        break
                    if "AWAIT_VAL=" in line:
                        got_line = line
                        break
                assert "AWAIT_VAL=42 SIG=1" in got_line, repr(got_line)
                ws.close()
                ws = None
                rc, _, _ = finish_proc(proc)
                assert rc == 0, rc
            else:
                rc, out, _ = finish_proc(proc)
                assert rc == 0, rc
                assert "AWAIT_VAL=42 SIG=1" in out, repr(out)
        finally:
            if ws is not None:
                ws.close()
            if proc.poll() is None:
                proc.kill()
                proc.wait()


def test_env_brk_and_quit_skip(cmd_prefix):
    # -q must skip inspector even when QJS_INSPECT is set.
    proc_q = spawn_qjs(cmd_prefix, ["-q"], env={"QJS_INSPECT": "127.0.0.1:0"})
    rc, out, err = finish_proc(proc_q)
    assert rc == 0 and "Debugger listening on" not in err and "Debugger listening on" not in out

    # Disabled env values ("0", "false") run normally without error.
    for disabled in ("0", "false"):
        proc_dis = spawn_qjs(
            cmd_prefix,
            ["-e", "console.log('ENV_DISABLED_OK');"],
            env={"QJS_INSPECT_BRK": disabled},
        )
        rc, out, err = finish_proc(proc_dis)
        assert rc == 0 and "ENV_DISABLED_OK" in out and not err.strip(), (disabled, rc, out, err)

    # Invalid address in QJS_INSPECT_BRK or QJS_INSPECT must fail fast without executing script.
    for var_name in ("QJS_INSPECT_BRK", "QJS_INSPECT"):
        proc_bad = spawn_qjs(
            cmd_prefix,
            ["-e", "console.log('SHOULD_NOT_RUN');"],
            env={var_name: "127.0.0.1:99999"},
        )
        rc, out, err = finish_proc(proc_bad)
        assert rc != 0, (var_name, rc, out, err)
        assert "SHOULD_NOT_RUN" not in out, (var_name, out)
        assert err.strip(), (var_name, err)

    # Occupied port in QJS_INSPECT_BRK must fail fast without executing script.
    blocker = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        blocker.bind(("127.0.0.1", 0))
        blocker.listen(1)
        busy_port = blocker.getsockname()[1]
        proc_busy = spawn_qjs(
            cmd_prefix,
            ["-e", "console.log('SHOULD_NOT_RUN_BUSY');"],
            env={"QJS_INSPECT_BRK": f"127.0.0.1:{busy_port}"},
        )
        rc, out, err = finish_proc(proc_busy)
        assert rc != 0, (rc, out, err)
        assert "SHOULD_NOT_RUN_BUSY" not in out, out
        assert err.strip(), err
    finally:
        blocker.close()

    # QJS_INSPECT_BRK activates inspector & breaks on first statement.
    proc = spawn_qjs(
        cmd_prefix, ["-e", "console.log('ENV_BRK_OK');"], env={"QJS_INSPECT_BRK": "127.0.0.1:0"}
    )
    ws = None
    try:
        host, port, uuid = read_banner(proc)
        ws = WsClient(host, port, uuid)
        assert "result" in ws.call("Runtime.enable")
        assert "result" in ws.call("Debugger.enable")
        assert "result" in ws.call("Runtime.runIfWaitingForDebugger")
        ws.wait_event("Debugger.paused")
        assert "result" in ws.call("Debugger.resume")
        rc, out, _ = finish_proc(proc)
        assert rc == 0 and "ENV_BRK_OK" in out
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def test_module_top_level_await_and_worker(cmd_prefix, tmp_dir):
    # ES module multi-microtask top-level await with zero timers / zero qjs:os import,
    # followed by an await resolved asynchronously via DevTools Runtime.evaluate.
    mod_micro = tmp_dir / "mod_micro.mjs"
    mod_micro.write_text(
        "const a = await Promise.resolve(20);\n"
        "const b = await Promise.resolve(22);\n"
        "globalThis.microSum = a + b;\n"
        "globalThis.extVal = await new Promise(r => { globalThis.resolveExt = r; });\n",
        encoding="utf-8",
    )
    proc_m = spawn_qjs(cmd_prefix, ["--inspect-wait=127.0.0.1:0", "-m", mod_micro.as_posix()])
    ws = None
    try:
        host, port, uuid = read_banner(proc_m)
        ws = WsClient(host, port, uuid)
        # Wait until microtasks finished and resolveExt is published (must not deadlock!).
        ready = False
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            r = ws.call(
                "Runtime.evaluate",
                expression="globalThis.microSum === 42 && typeof globalThis.resolveExt === 'function'",
                returnByValue=True,
            )
            if r["result"]["result"].get("value") is True:
                ready = True
                break
            time.sleep(0.02)
        assert ready, "multi-microtask top-level await stalled under --inspect-wait"
        ws.call("Runtime.evaluate", expression="globalThis.resolveExt(99)", returnByValue=True)
        ext_val = 0
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            r = ws.call("Runtime.evaluate", expression="globalThis.extVal", returnByValue=True)
            ext_val = r["result"]["result"].get("value", 0)
            if ext_val == 99:
                break
            time.sleep(0.02)
        assert ext_val == 99, ext_val
        ws.close()
        ws = None
        rc, _, _ = finish_proc(proc_m)
        assert rc == 0, rc
    finally:
        if ws is not None:
            ws.close()
        if proc_m.poll() is None:
            proc_m.kill()
            proc_m.wait()

    # Unsettled top-level await with zero timers / zero handles / zero qjs:os import:
    # disconnecting without resolving the Promise must exit cleanly instead of hanging.
    proc_unsettled = spawn_qjs(
        cmd_prefix, ["--inspect-wait=127.0.0.1:0", "-m", mod_micro.as_posix()]
    )
    ws = None
    try:
        host, port, uuid = read_banner(proc_unsettled)
        ws = WsClient(host, port, uuid)
        ready = False
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            r = ws.call(
                "Runtime.evaluate",
                expression="typeof globalThis.resolveExt === 'function'",
                returnByValue=True,
            )
            if r["result"]["result"].get("value") is True:
                ready = True
                break
            time.sleep(0.02)
        assert ready, "unsettled top-level await did not reach pending state"
        ws.close()
        ws = None
        t_disc = time.monotonic()
        rc, _, _ = finish_proc(proc_unsettled, timeout=3.0)
        elapsed = time.monotonic() - t_disc
        assert rc == 0, f"expected clean rc=0 on disconnect, got {rc}"
        assert elapsed < 2.5, f"unsettled top-level await took too long to exit ({elapsed:.2f}s)"
    finally:
        if ws is not None:
            ws.close()
        if proc_unsettled.poll() is None:
            proc_unsettled.kill()
            proc_unsettled.wait()

    # ES module top-level await with timer and --inspect-wait.
    mod = tmp_dir / "mod.mjs"
    mod.write_text(
        "import * as os from 'qjs:os';\n"
        "globalThis.mval = 0;\n"
        "globalThis.mval = await new Promise(r => os.setTimeout(() => r(55), 35));\n",
        encoding="utf-8",
    )
    proc = spawn_qjs(cmd_prefix, ["--inspect-wait=127.0.0.1:0", "-m", mod.as_posix()])
    ws = None
    try:
        host, port, uuid = read_banner(proc)
        ws = WsClient(host, port, uuid)
        mval = 0
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            r = ws.call("Runtime.evaluate", expression="globalThis.mval", returnByValue=True)
            mval = r["result"]["result"].get("value", 0)
            if mval == 55:
                break
            time.sleep(0.02)
        assert mval == 55, mval
        ws.close()
        ws = None
        rc, _, _ = finish_proc(proc)
        assert rc == 0, rc
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()

    # os.Worker must not spawn a conflicting inspector server.
    worker_js = tmp_dir / "worker_child.js"
    worker_js.write_text(
        "import * as os from 'qjs:os';\n"
        "const parent = os.Worker.parent;\n"
        "parent.onmessage = (e) => {\n"
        "  parent.postMessage('WORKER_PONG:' + e.data);\n"
        "  parent.onmessage = null;\n"
        "};\n",
        encoding="utf-8",
    )
    main_js = tmp_dir / "worker_main.js"
    main_js.write_text(
        "import * as os from 'qjs:os';\n"
        "globalThis.workerReply = '';\n"
        "const w = new os.Worker('./worker_child.js');\n"
        "w.onmessage = (e) => { globalThis.workerReply = e.data; w.onmessage = null; };\n"
        "w.postMessage(42);\n",
        encoding="utf-8",
    )
    proc_w = spawn_qjs(cmd_prefix, ["--inspect-wait=127.0.0.1:0", "-m", main_js.as_posix()])
    ws = None
    try:
        host, port, uuid = read_banner(proc_w)
        ws = WsClient(host, port, uuid)
        got = ""
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline:
            r = ws.call("Runtime.evaluate", expression="globalThis.workerReply", returnByValue=True)
            got = r["result"]["result"].get("value", "")
            if got:
                break
            time.sleep(0.02)
        assert got == "WORKER_PONG:42", got
        ws.close()
        ws = None
        rc, _, _ = finish_proc(proc_w)
        assert rc == 0, rc
    finally:
        if ws is not None:
            ws.close()
        if proc_w.poll() is None:
            proc_w.kill()
            proc_w.wait()


def test_64_workers_cdp_wakeup_and_last_worker(cmd_prefix, tmp_dir):
    # 64 active Worker ports (filling MAXIMUM_WAIT_OBJECTS on Windows) must not
    # crowd out CDP wakeup, and the 64th Worker's message must still be delivered
    # well before a long user timer expires.
    child = tmp_dir / "cap_worker.js"
    child.write_text(
        "import * as os from 'qjs:os';\n"
        "const parent = os.Worker.parent;\n"
        "let myId = -1;\n"
        "parent.onmessage = (e) => {\n"
        "  if (typeof e.data === 'number') {\n"
        "    myId = e.data;\n"
        "    parent.postMessage('READY');\n"
        "  } else if (e.data === 'PING') {\n"
        "    parent.postMessage('LAST_PONG:' + myId);\n"
        "  } else if (e.data === 'STOP') {\n"
        "    parent.postMessage('BYE');\n"
        "    parent.onmessage = null;\n"
        "  }\n"
        "};\n",
        encoding="utf-8",
    )
    parent = tmp_dir / "cap_main.js"
    parent.write_text(
        "import * as os from 'qjs:os';\n"
        "const N = 64;\n"
        "const workers = [];\n"
        "globalThis.readyCount = 0;\n"
        "globalThis.lastPong = '';\n"
        "let byeCount = 0;\n"
        "let safetyTimer = null;\n"
        "for (let i = 0; i < N; i++) {\n"
        "  const w = new os.Worker('./cap_worker.js');\n"
        "  workers.push(w);\n"
        "  w.onmessage = (e) => {\n"
        "    if (e.data === 'READY') {\n"
        "      globalThis.readyCount++;\n"
        "      if (globalThis.readyCount === N) {\n"
        "        safetyTimer = os.setTimeout(() => { console.log('SAFETY_TIMER_FIRED'); }, 1800);\n"
        "        console.log('ALL_WORKERS_READY');\n"
        "      }\n"
        "    } else if (typeof e.data === 'string' && e.data.startsWith('LAST_PONG:')) {\n"
        "      globalThis.lastPong = e.data;\n"
        "    } else if (e.data === 'BYE') {\n"
        "      w.onmessage = null;\n"
        "      byeCount++;\n"
        "    }\n"
        "  };\n"
        "  w.postMessage(i);\n"
        "}\n"
        "globalThis.pingLast = () => { workers[N - 1].postMessage('PING'); return true; };\n"
        "globalThis.shutdownAll = () => {\n"
        "  if (safetyTimer !== null) { os.clearTimeout(safetyTimer); safetyTimer = null; }\n"
        "  for (let i = 0; i < N; i++) workers[i].postMessage('STOP');\n"
        "  return true;\n"
        "};\n",
        encoding="utf-8",
    )
    proc = spawn_qjs(cmd_prefix, ["--inspect=127.0.0.1:0", "-m", parent.as_posix()])
    ws = None
    try:
        host, port, uuid = read_banner(proc)
        got_ready = False
        deadline = time.monotonic() + 25.0
        while time.monotonic() < deadline:
            line = proc.stdout.readline()
            if not line:
                break
            if "ALL_WORKERS_READY" in line:
                got_ready = True
                break
        assert got_ready, "64 workers did not report ALL_WORKERS_READY"

        # 1. CDP evaluation must wake immediately while all 64 worker ports are idle.
        t0 = time.monotonic()
        ws = WsClient(host, port, uuid)
        r = ws.call("Runtime.evaluate", expression="globalThis.readyCount", returnByValue=True)
        eval_ms = (time.monotonic() - t0) * 1000.0
        assert r["result"]["result"].get("value") == 64, r
        assert eval_ms < 800.0, f"64-worker CDP wakeup stalled ({eval_ms:.1f} ms)"

        # 2. The 64th worker's message must still be delivered before the 1800ms safety timer.
        t1 = time.monotonic()
        assert "result" in ws.call("Runtime.evaluate", expression="globalThis.pingLast()")
        last_pong = ""
        pong_deadline = time.monotonic() + 1.0
        while time.monotonic() < pong_deadline:
            rp = ws.call("Runtime.evaluate", expression="globalThis.lastPong", returnByValue=True)
            last_pong = rp["result"]["result"].get("value", "")
            if last_pong:
                break
            time.sleep(0.01)
        pong_ms = (time.monotonic() - t1) * 1000.0
        assert last_pong == "LAST_PONG:63", (last_pong, pong_ms)
        assert pong_ms < 800.0, f"64th worker message stalled ({pong_ms:.1f} ms)"

        # 3. Cleanly stop all 64 workers and confirm the safety timer never fired.
        assert "result" in ws.call("Runtime.evaluate", expression="globalThis.shutdownAll()")
        rc, out, _ = finish_proc(proc, timeout=15.0)
        assert rc == 0, f"expected rc=0, got {rc}"
        assert "SAFETY_TIMER_FIRED" not in out, out
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def test_no_inspector_timer_vs_microtasks_compat(cmd_prefix, tmp_dir, off_cmd_prefix=None):
    # P1-02b: Without any active inspector, QJS_DEBUGGER=ON must preserve upstream
    # js_std_await scheduling parity (0-ms timer vs 32-step microtask chain -> 'timer').
    mod = tmp_dir / "timer_jobs.mjs"
    mod.write_text(
        "import * as os from 'qjs:os';\n"
        "let winner = '';\n"
        "let ticks = 0;\n"
        "let resolveTop;\n"
        "const p = new Promise(r => { resolveTop = r; });\n"
        "os.setTimeout(() => {\n"
        "  if (!winner) winner = 'timer';\n"
        "  resolveTop(winner);\n"
        "}, 0);\n"
        "let chain = Promise.resolve();\n"
        "for (let i = 0; i < 32; i++) {\n"
        "  chain = chain.then(() => {\n"
        "    ticks++;\n"
        "    if (ticks === 32 && !winner) {\n"
        "      winner = 'jobs';\n"
        "      resolveTop(winner);\n"
        "    }\n"
        "  });\n"
        "}\n"
        "const got = await p;\n"
        "console.log('WINNER=' + got + ' TICKS=' + ticks);\n",
        encoding="utf-8",
    )

    def run_once(prefix):
        proc = spawn_qjs(prefix, ["-m", mod.as_posix()])
        rc, out, err = finish_proc(proc)
        assert rc == 0 and not err.strip(), (prefix, rc, out, err)
        m = re.search(r"WINNER=(\w+) TICKS=(\d+)", out)
        assert m, (prefix, out)
        return m.group(1), int(m.group(2))

    for _ in range(3):
        on_winner, on_ticks = run_once(cmd_prefix)
        assert on_winner == "timer" and on_ticks < 32, (on_winner, on_ticks)
        if off_cmd_prefix is not None:
            off_winner, off_ticks = run_once(off_cmd_prefix)
            assert on_winner == off_winner == "timer" and off_ticks < 32, (
                on_winner,
                on_ticks,
                off_winner,
                off_ticks,
            )


def test_help_localhost_and_invalid_spec(cmd_prefix):
    proc_h = spawn_qjs(cmd_prefix, ["--help"])
    rc, out, _ = finish_proc(proc_h)
    assert rc == 0
    assert "--inspect" in out and "--inspect-brk" in out and "--inspect-wait" in out

    proc_bad = spawn_qjs(cmd_prefix, ["--inspect=127.0.0.1:99999", "-e", "1"])
    rc, _, err = finish_proc(proc_bad)
    assert rc != 0 and "invalid inspector address" in err

    proc_lo = spawn_qjs(cmd_prefix, ["--inspect-wait=localhost:0", "-e", "globalThis.lo = 7;"])
    ws = None
    try:
        _, port, uuid = read_banner(proc_lo)
        ws = WsClient("127.0.0.1", port, uuid)
        r = ws.call("Runtime.evaluate", expression="lo", returnByValue=True)
        assert r["result"]["result"]["value"] == 7, r
        ws.close()
        ws = None
        rc, _, _ = finish_proc(proc_lo)
        assert rc == 0
    finally:
        if ws is not None:
            ws.close()
        if proc_lo.poll() is None:
            proc_lo.kill()
            proc_lo.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, help="Path to qjs executable")
    parser.add_argument("--off-exe", default=None, help="Optional QJS_DEBUGGER=OFF qjs for parity")
    parser.add_argument(
        "--runner", nargs=argparse.REMAINDER, default=[], help="Optional emulator prefix"
    )
    args = parser.parse_args()
    cmd_prefix = list(args.runner) + [args.exe]
    off_cmd_prefix = (list(args.runner) + [args.off_exe]) if args.off_exe else None

    with tempfile.TemporaryDirectory(prefix="qjs-cli-inspect-") as td:
        tmp_dir = Path(td)
        test_idle_wait_zero_timers(cmd_prefix)
        test_inspect_brk_devtools_flow(cmd_prefix, tmp_dir)
        test_inspect_active_timer_wakeup_and_auto_exit(cmd_prefix, tmp_dir)
        test_hot_first_attach_in_sync_loop(cmd_prefix, tmp_dir)
        test_signal_interrupt_top_level_await(cmd_prefix, tmp_dir)
        test_env_brk_and_quit_skip(cmd_prefix)
        test_module_top_level_await_and_worker(cmd_prefix, tmp_dir)
        test_64_workers_cdp_wakeup_and_last_worker(cmd_prefix, tmp_dir)
        test_no_inspector_timer_vs_microtasks_compat(cmd_prefix, tmp_dir, off_cmd_prefix)
        test_help_localhost_and_invalid_spec(cmd_prefix)

    print("CLI_INSPECT_PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
