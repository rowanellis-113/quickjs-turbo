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

if not __debug__:
    raise RuntimeError("The inspector tests require Python assertions to be enabled")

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
        status, *fields = hdr.split("\r\n")
        headers = {
            k.lower(): v.strip() for k, _, v in (field.partition(":") for field in fields if field)
        }
        if (
            status.split()[:2] != ["HTTP/1.1", "101"]
            or headers.get("sec-websocket-accept") != expected_accept
        ):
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


def spawn_qjs(cmd_prefix, args, env=None, cwd=None):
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
        cwd=cwd,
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

        assert "result" in ws.call("Console.enable")
        replayed = ws.wait_event("Console.messageAdded")["params"]["message"]
        assert replayed["level"] == "log" and replayed["text"] == "CLI_LOG 99", replayed
        ws.call("Runtime.evaluate", expression="console.warn('legacy', 42)")
        message = ws.wait_event("Console.messageAdded")["params"]["message"]
        assert message["level"] == "warning" and message["text"] == "legacy 42", message
        assert "result" in ws.call("Console.disable")
        ws.call("Runtime.evaluate", expression="console.log('RUNTIME_ONLY')")
        assert not any(e["method"] == "Console.messageAdded" for e in ws.events)
        ws.wait_event(
            "Runtime.consoleAPICalled",
            lambda e: e["params"]["args"][0].get("value") == "RUNTIME_ONLY",
        )
        assert "result" in ws.call("Console.clearMessages")
        ws.events.clear()
        assert "result" in ws.call("Runtime.disable")
        assert "result" in ws.call("Runtime.enable")
        assert not any(e["method"] == "Runtime.consoleAPICalled" for e in ws.events)

        # Synchronize with the isolated evaluation before sending the abort. Collect
        # both responses by ID since either can arrive first.
        evaluation = ws.send_call(
            "Runtime.evaluate",
            silent=True,
            expression="""(() => {
            console.log('EVAL_STARTED');
            const until = Date.now() + 5000;
            while (Date.now() < until) {}
            return 123;
        })()""",
        )
        ws.wait_event(
            "Runtime.consoleAPICalled",
            lambda e: e["params"]["args"][0].get("value") == "EVAL_STARTED",
        )
        abort = ws.send_call("Runtime.terminateExecution")
        replies = {}
        while len(replies) < 2:
            reply = ws.recv_message()
            if reply.get("id") in (evaluation, abort):
                replies[reply["id"]] = reply
        assert "exceptionDetails" in replies[evaluation]["result"], replies[evaluation]
        assert "result" in replies[abort], replies[abort]
        assert ws.call("Runtime.evaluate", expression="6 * 7")["result"]["result"]["value"] == 42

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


def test_script_id_breakpoint_and_stepping(cmd_prefix, tmp_dir):
    script = tmp_dir / "step.js"
    script.write_bytes(
        b"function twice(x) {\n"
        b"  return x * 2;\n"
        b"}\n"
        b"function caller() {\n"
        b"  const answer = twice(21);\n"
        b"  return answer;\n"
        b"}\n"
        b"console.log(caller());\n"
    )
    proc = spawn_qjs(cmd_prefix, ["--inspect-brk=127.0.0.1:0", script.as_posix()])
    ws = None
    try:
        ws = WsClient(*read_banner(proc))
        assert "result" in ws.call("Debugger.enable")
        assert "result" in ws.call("Runtime.runIfWaitingForDebugger")
        ws.wait_event("Debugger.paused")
        parsed = ws.wait_event(
            "Debugger.scriptParsed", lambda e: e["params"]["url"].endswith("/step.js")
        )
        sid = parsed["params"]["scriptId"]
        bp = ws.call("Debugger.setBreakpoint", location={"scriptId": sid, "lineNumber": 4})[
            "result"
        ]
        assert (
            bp["actualLocation"]["scriptId"] == sid and bp["actualLocation"]["lineNumber"] == 4
        ), bp
        assert "result" in ws.call("Debugger.resume")
        paused = ws.wait_event("Debugger.paused")["params"]
        assert bp["breakpointId"] in paused["hitBreakpoints"], paused
        assert paused["callFrames"][0]["functionName"] == "caller", paused
        assert "result" in ws.call("Debugger.removeBreakpoint", breakpointId=bp["breakpointId"])
        # A call expression may have several executable columns on the same source line.
        for _ in range(8):
            assert "result" in ws.call("Debugger.stepInto")
            frame = ws.wait_event("Debugger.paused")["params"]["callFrames"][0]
            if frame["functionName"] == "twice":
                break
            assert frame["functionName"] == "caller" and frame["location"]["lineNumber"] == 4, frame
        assert frame["functionName"] == "twice" and frame["location"]["scriptId"] == sid, frame
        assert frame["location"]["lineNumber"] == 1, frame
        assert "result" in ws.call("Debugger.stepOut")
        frame = ws.wait_event("Debugger.paused")["params"]["callFrames"][0]
        assert frame["functionName"] == "caller" and frame["location"]["scriptId"] == sid, frame
        assert frame["location"]["lineNumber"] in (4, 5), frame
        assert "result" in ws.call("Debugger.resume")
        rc, out, err = finish_proc(proc)
        assert rc == 0 and out.strip() == "42", (rc, out, err)
    finally:
        if ws:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def test_sources_and_heap_after_reconnect(cmd_prefix, tmp_dir):
    script = tmp_dir / "reconnect.js"
    ready = tmp_dir / "compiled-between-connections"
    later = "globalThis.later = () => 42;\n//# sourceURL=between-connections.js"
    source = (
        "function work(value) {\n"
        "  return value + 1;\n"
        "}\n"
        "function tick() {\n"
        "  work(41);\n"
        "  if (globalThis.compileLater && !globalThis.later) {\n"
        f"    (0, eval)({json.dumps(later)});\n"
        f"    std.open({json.dumps(ready.as_posix())}, 'w').close();\n"
        "  }\n"
        "  if (!globalThis.finished) os.setTimeout(tick, 10);\n"
        "}\n"
        "tick();\n"
    )
    script.write_bytes(source.encode("utf-8"))
    proc = spawn_qjs(cmd_prefix, ["--inspect-brk=127.0.0.1:0", "--std", script.as_posix()])
    ws = None
    try:
        endpoint = read_banner(proc)
        for connection in range(2):
            ws = WsClient(*endpoint)
            assert "result" in ws.call("Runtime.enable")
            assert "result" in ws.call("Debugger.enable")
            assert "result" in ws.call("Runtime.runIfWaitingForDebugger")
            event = ws.wait_event(
                "Debugger.scriptParsed", lambda e: e["params"]["url"].endswith("/reconnect.js")
            )
            sid = event["params"]["scriptId"]
            assert (
                ws.call("Debugger.getScriptSource", scriptId=sid)["result"]["scriptSource"]
                == source
            )
            if connection == 0:
                ws.wait_event("Debugger.paused")
            else:
                gap = ws.wait_event(
                    "Debugger.scriptParsed",
                    lambda e: e["params"]["url"] == "between-connections.js",
                )
                assert (
                    ws.call("Debugger.getScriptSource", scriptId=gap["params"]["scriptId"])[
                        "result"
                    ]["scriptSource"]
                    == later
                )
                assert "result" in ws.call("HeapProfiler.enable")
                assert "result" in ws.call("HeapProfiler.takeHeapSnapshot", reportProgress=True)
                chunks = [
                    e["params"]["chunk"]
                    for e in ws.events
                    if e["method"] == "HeapProfiler.addHeapSnapshotChunk"
                ]
                assert json.loads("".join(chunks))["snapshot"]["node_count"] > 0
            # Reused session-local breakpoint IDs must not inherit the old PC in tick().
            line = 4 if connection == 0 else 1
            bp = ws.call(
                "Debugger.setBreakpointByUrl", url=event["params"]["url"], lineNumber=line
            )["result"]
            assert any(loc["scriptId"] == sid for loc in bp["locations"])
            if connection == 0:
                assert "result" in ws.call("Debugger.resume")
            paused = ws.wait_event("Debugger.paused")
            frame = paused["params"]["callFrames"][0]
            assert frame["functionName"] == ("tick" if connection == 0 else "work")
            assert bp["breakpointId"] in paused["params"]["hitBreakpoints"]
            change = (
                "globalThis.compileLater = true"
                if connection == 0
                else "globalThis.finished = true"
            )
            assert (
                ws.call(
                    "Debugger.evaluateOnCallFrame",
                    callFrameId=frame["callFrameId"],
                    expression=change,
                )["result"]["result"]["value"]
                is True
            )
            # Closing while paused resumes the target; it compiles the second source with no client.
            ws.close()
            ws = None
            if connection == 0:
                deadline = time.monotonic() + 10
                while not ready.exists() and time.monotonic() < deadline:
                    time.sleep(0.01)
                assert ready.exists()
        assert finish_proc(proc)[0] == 0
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
    saved_nofile = None
    if sys.platform != "win32":
        import resource

        soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
        # 64 os.Worker instances allocate 4 pipe fds each (> macOS default soft limit of 256).
        target = 1024 if hard == resource.RLIM_INFINITY else min(hard, 1024)
        if soft != resource.RLIM_INFINITY and soft < target:
            resource.setrlimit(resource.RLIMIT_NOFILE, (target, hard))
            saved_nofile = (soft, hard)
    try:
        proc = spawn_qjs(cmd_prefix, ["--inspect=127.0.0.1:0", "-m", parent.as_posix()])
    finally:
        if saved_nofile is not None:
            resource.setrlimit(resource.RLIMIT_NOFILE, saved_nofile)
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


def validate_v8_heapsnapshot(snap):
    meta = snap["snapshot"]["meta"]
    node_fields = meta["node_fields"]
    edge_fields = meta["edge_fields"]
    nf = len(node_fields)
    ef = len(edge_fields)
    assert nf == 7 and ef == 3, (nf, ef)
    node_count = snap["snapshot"]["node_count"]
    edge_count = snap["snapshot"]["edge_count"]
    nodes = snap["nodes"]
    edges = snap["edges"]
    strings = snap["strings"]
    assert len(nodes) == node_count * nf, (len(nodes), node_count * nf)
    assert len(edges) == edge_count * ef, (len(edges), edge_count * ef)
    assert len(strings) > 0 and strings[0] == "", strings[:3]

    node_type_count = len(meta["node_types"][0])
    edge_type_count = len(meta["edge_types"][0])
    seen_ids = set()
    total_edges = 0
    edge_offsets = []
    for i in range(node_count):
        base = i * nf
        ntype, name_idx, nid, self_size, ec = nodes[base : base + 5]
        assert 0 <= ntype < node_type_count, (i, ntype)
        assert 0 <= name_idx < len(strings), (i, name_idx, len(strings))
        assert nid > 0 and nid not in seen_ids, (i, nid)
        assert self_size >= 0 and ec >= 0, (i, self_size, ec)
        seen_ids.add(nid)
        edge_offsets.append(total_edges)
        total_edges += ec
    edge_offsets.append(total_edges)
    assert total_edges == edge_count, (total_edges, edge_count)

    # Validate every edge and verify BFS reachability from root node 0.
    for ei in range(edge_count):
        eb = ei * ef
        etype, name_or_idx, to_node = edges[eb : eb + 3]
        assert 0 <= etype < edge_type_count, (ei, etype)
        if etype not in (1, 4):  # not element / hidden
            assert 0 <= name_or_idx < len(strings), (ei, etype, name_or_idx)
        assert to_node >= 0 and to_node % nf == 0 and to_node < len(nodes), (ei, to_node)

    visited = bytearray(node_count)
    visited[0] = 1
    queue = [0]
    qi = 0
    while qi < len(queue):
        cur = queue[qi]
        qi += 1
        for ei in range(edge_offsets[cur], edge_offsets[cur + 1]):
            nxt = edges[ei * ef + 2] // nf
            if not visited[nxt]:
                visited[nxt] = 1
                queue.append(nxt)
    assert sum(visited) == node_count, f"unreachable nodes: {node_count - sum(visited)}"
    return seen_ids


def test_m4_cpu_profiler_and_heap_snapshot(cmd_prefix, tmp_dir):
    # 1. Live CPU Profiler over WebSocket (Debugger NOT enabled -> native VM fast path):
    #    verify two-branch exact line attribution (P1-01), setSamplingInterval rejection
    #    while active (P2-02), and -32601 on unsupported coverage/heap sampling methods (P1-04/P2-01).
    prof_script = tmp_dir / "cpu_prof_work.js"
    prof_script.write_text(
        "globalThis.driveBranch = function driveBranch(left) {\n"  # line 1
        "  const end = Date.now() + 260;\n"  # line 2
        "  let total = 0;\n"  # line 3
        "  while (Date.now() < end) total ^= selectedLoop(left);\n"  # line 4
        "  return total;\n"  # line 5
        "};\n"  # line 6
        "function selectedLoop(left) {\n"  # line 7
        "  let index = 0;\n"  # line 8
        "  let value = 123;\n"  # line 9
        "  if (left) {\n"  # line 10
        "    while (index < 600000) {\n"  # line 11
        "      value = ((value + index) ^ (value >>> 3)) | 0;\n"  # line 12
        "      index++;\n"  # line 13
        "    }\n"  # line 14
        "  } else {\n"  # line 15
        "    while (index < 600000) {\n"  # line 16
        "      value = ((value - index) ^ (value >>> 5)) | 0;\n"  # line 17
        "      index++;\n"  # line 18
        "    }\n"  # line 19
        "  }\n"  # line 20
        "  return value;\n"  # line 21
        "}\n",  # line 22
        encoding="utf-8",
    )
    proc = spawn_qjs(cmd_prefix, ["--inspect-wait=127.0.0.1:0", prof_script.as_posix()])
    ws = None
    try:
        host, port, uuid = read_banner(proc)
        ws = WsClient(host, port, uuid)
        assert "result" in ws.call("Runtime.enable")
        assert "result" in ws.call("Profiler.enable")
        assert "result" in ws.call("Profiler.setSamplingInterval", interval=500)

        # P2-01 & P1-04: unsupported coverage / heap sampling / tracking methods return -32601.
        for unsup_method in (
            "Profiler.startPreciseCoverage",
            "Profiler.stopPreciseCoverage",
            "Profiler.takePreciseCoverage",
            "Profiler.getBestEffortCoverage",
            "HeapProfiler.startTrackingHeapObjects",
            "HeapProfiler.stopTrackingHeapObjects",
            "HeapProfiler.startSampling",
            "HeapProfiler.stopSampling",
            "HeapProfiler.getSamplingProfile",
        ):
            ur = ws.call(unsup_method)
            assert "error" in ur and ur["error"].get("code") == -32601, (unsup_method, ur)

        for branch_left, expected_range, forbidden_range in (
            (False, range(16, 20), range(11, 15)),
            (True, range(11, 15), range(16, 20)),
        ):
            assert "result" in ws.call("Profiler.start")
            # P2-02: setSamplingInterval MUST fail with -32000 while recording is active
            # and preserve the prior 500 us interval (NOT 5,000,000 us!).
            mid_err = ws.call("Profiler.setSamplingInterval", interval=5000000)
            assert "error" in mid_err and mid_err["error"].get("code") == -32000, mid_err

            expr = "driveBranch(true)" if branch_left else "driveBranch(false)"
            ev = ws.call("Runtime.evaluate", expression=expr, returnByValue=True)
            assert "result" in ev and isinstance(ev["result"]["result"].get("value"), int), ev

            stopped = ws.call("Profiler.stop")
            assert "result" in stopped and "profile" in stopped["result"], stopped
            prof = stopped["result"]["profile"]
            nodes = prof["nodes"]
            samples = prof["samples"]
            deltas = prof["timeDeltas"]
            assert prof["startTime"] <= prof["endTime"], (prof["startTime"], prof["endTime"])
            assert len(samples) == len(deltas) and len(samples) > 0, (len(samples), len(deltas))
            assert all(d >= 0 for d in deltas), deltas[:10]
            by_id = {n["id"]: n for n in nodes}
            assert 1 in by_id and by_id[1]["callFrame"]["functionName"] == "(root)", by_id.get(1)
            for n in nodes:
                for cid in n.get("children", []):
                    assert cid in by_id, (n["id"], cid)
            for sid in samples:
                assert sid in by_id, sid
            assert sum(n["hitCount"] for n in nodes) == len(samples)

            sel_nodes = [
                n
                for n in nodes
                if n["callFrame"]["functionName"] == "selectedLoop" and n["hitCount"] > 0
            ]
            assert sel_nodes, f"expected selectedLoop samples for left={branch_left}, nodes={nodes}"
            sel_ticks = {}
            for sn in sel_nodes:
                for pt in sn.get("positionTicks", []):
                    sel_ticks[pt["line"]] = sel_ticks.get(pt["line"], 0) + pt["ticks"]
            assert sel_ticks, f"expected positionTicks on selectedLoop for left={branch_left}"
            assert 7 not in sel_ticks, f"P1-01 declaration line 7 ticked: {sel_ticks}"
            assert not any(ln in forbidden_range for ln in sel_ticks), (
                f"P1-01 inactive branch ticked for left={branch_left}: {sel_ticks}"
            )
            allowed_lines = set(expected_range) | {10}
            assert set(sel_ticks).issubset(allowed_lines), (
                f"P1-01 unexpected lines for left={branch_left}: {sel_ticks}"
            )
            assert sum(t for ln, t in sel_ticks.items() if ln in expected_range) > 0, sel_ticks

        # P2-02: setSamplingInterval succeeds again after stop.
        assert "result" in ws.call("Profiler.setSamplingInterval", interval=300)
        assert "result" in ws.call("Profiler.disable")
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

    # 1b. Hot-attach --inspect into an ALREADY-RUNNING native-speed loop and profile mid-loop.
    hot_prof = tmp_dir / "hot_prof.js"
    hot_prof.write_text(
        "function hotRunningLoop() {\n"
        "  std.puts('HOT_LOOP_READY\\n');\n"
        "  std.out.flush();\n"
        "  const t0 = Date.now();\n"
        "  let s = 0;\n"
        "  while (Date.now() - t0 < 800) {\n"
        "    for (let i = 0; i < 8000; i++) s = (s + ((i * 23) ^ (s >>> 2))) | 0;\n"
        "  }\n"
        "  return s;\n"
        "}\n"
        "hotRunningLoop();\n",
        encoding="utf-8",
    )
    proc_hot = spawn_qjs(cmd_prefix, ["--inspect=127.0.0.1:0", "--std", hot_prof.as_posix()])
    ws_hot = None
    try:
        host, port, uuid = read_banner(proc_hot)
        ready = False
        dl = time.monotonic() + 10.0
        while time.monotonic() < dl:
            ln = proc_hot.stdout.readline()
            if not ln:
                break
            if "HOT_LOOP_READY" in ln:
                ready = True
                break
        assert ready, "hot_prof did not print HOT_LOOP_READY"
        ws_hot = WsClient(host, port, uuid)
        assert "result" in ws_hot.call("Profiler.enable")
        assert "result" in ws_hot.call("Profiler.setSamplingInterval", interval=500)
        assert "result" in ws_hot.call("Profiler.start")
        time.sleep(0.18)
        stopped_hot = ws_hot.call("Profiler.stop")
        assert "result" in stopped_hot and "profile" in stopped_hot["result"], stopped_hot
        hprof = stopped_hot["result"]["profile"]
        assert len(hprof["samples"]) > 0 and len(hprof["samples"]) == len(hprof["timeDeltas"])
        hnames = {n["callFrame"]["functionName"] for n in hprof["nodes"] if n["hitCount"] > 0}
        assert "hotRunningLoop" in hnames, f"expected hotRunningLoop in hot profile, got {hnames}"
        hurls = {n["callFrame"]["url"] for n in hprof["nodes"] if n["hitCount"] > 0}
        assert any("hot_prof.js" in u for u in hurls), f"expected hot_prof.js URL, got {hurls}"
        ws_hot.close()
        ws_hot = None
        rc, _, _ = finish_proc(proc_hot)
        assert rc == 0, rc
    finally:
        if ws_hot is not None:
            ws_hot.close()
        if proc_hot.poll() is None:
            proc_hot.kill()
            proc_hot.wait()

    # 2. Live streaming HeapProfiler.takeHeapSnapshot + getHeapObjectId/getObjectByHeapObjectId
    #    + collectGarbage + multi-snapshot Hybrid GC survival.
    heap_script = tmp_dir / "heap_snap_work.js"
    heap_script.write_text(
        "class ProfiledWidget {\n"
        "  constructor(marker) {\n"
        "    this.marker = marker;\n"
        "    this.buf = new ArrayBuffer(8192);\n"
        "    this.view = new Uint8Array(this.buf);\n"
        "    this.rope = 'A'.repeat(180) + 'B'.repeat(180);\n"
        "    this.big = (1n << 128n) + 99n;\n"
        "    this.sym = Symbol('widgetSym');\n"
        "    this.map = new Map([['k1', { nested: 123 }]]);\n"
        "    this.set = new Set(['setItem']);\n"
        "    this.re = /widget_[0-9]+/gi;\n"
        "  }\n"
        "}\n"
        "globalThis.widget = new ProfiledWidget('widget_secret_marker');\n"
        "globalThis.keepBuf = new ArrayBuffer(12345);\n"
        "globalThis.keepStr = 'keep_live_str_' + (54321).toString();\n"
        "globalThis.dropBuf = new ArrayBuffer(2048);\n"
        "globalThis.utf8Bag = {};\n"
        "const utf8Ref = {};\n"
        "const p2 = 'caf' + '\\u00e9'.repeat(8) + '_';\n"
        "const p3 = '\\u6771\\u4eac\\u4e0a\\u6d77'.repeat(4) + '_';\n"
        "const p4 = '\\u{1F600}\\u{1F680}'.repeat(4) + '_';\n"
        "for (let i = 0; i < 800; i++) {\n"
        "  utf8Bag[p2 + i] = utf8Ref;\n"
        "  utf8Bag[p3 + i] = utf8Ref;\n"
        "  utf8Bag[p4 + i] = utf8Ref;\n"
        "}\n"
        "globalThis.churn = function(n) {\n"
        "  for (let i = 0; i < n; i++) {\n"
        "    let a = { i }; let b = { a }; a.b = b;\n"
        "  }\n"
        "  return n;\n"
        "};\n"
        "churn(3000);\n",
        encoding="utf-8",
    )
    proc2 = spawn_qjs(cmd_prefix, ["--inspect-wait=127.0.0.1:0", heap_script.as_posix()])
    ws2 = None
    try:
        host, port, uuid = read_banner(proc2)
        ws2 = WsClient(host, port, uuid)
        assert "result" in ws2.call("Runtime.enable")
        assert "result" in ws2.call("HeapProfiler.enable")

        w_res = ws2.call("Runtime.evaluate", expression="globalThis.widget", objectGroup="wgrp")
        w_oid = w_res["result"]["result"]["objectId"]
        hid_res = ws2.call("HeapProfiler.getHeapObjectId", objectId=w_oid)
        heap_id = hid_res["result"]["heapSnapshotObjectId"]
        assert heap_id.isdigit() and int(heap_id) >= 15, hid_res

        def take_snapshot(*, report_progress=True):
            req_id = ws2.send_call(
                "HeapProfiler.takeHeapSnapshot",
                reportProgress=report_progress,
                treatGlobalObjectsAsRoots=True,
            )
            chunks = []
            progress = []
            deadline = time.monotonic() + 20.0
            while time.monotonic() < deadline:
                msg = ws2.recv_message()
                if msg.get("id") == req_id:
                    assert "result" in msg, msg
                    break
                if msg.get("method") == "HeapProfiler.addHeapSnapshotChunk":
                    # Chrome opens the snapshot reader on the finished progress event.
                    if report_progress and not chunks:
                        assert progress and progress[-1].get("finished") is True, progress
                    chunks.append(msg["params"]["chunk"])
                elif msg.get("method") == "HeapProfiler.reportHeapSnapshotProgress":
                    assert report_progress and not chunks, msg["params"]
                    assert not progress or not progress[-1].get("finished"), progress
                    progress.append(msg["params"])
            else:
                raise AssertionError("Missing takeHeapSnapshot response")
            assert len(chunks) >= 3, f"expected >= 3 chunks across UTF-8 seams, got {len(chunks)}"
            if report_progress:
                assert progress[-1]["done"] == progress[-1]["total"], progress[-1]
            return json.loads("".join(chunks))

        def find_nodes(snap, name, self_size=None, ntype=None):
            nodes = snap["nodes"]
            strings = snap["strings"]
            out = []
            for i in range(snap["snapshot"]["node_count"]):
                nt = nodes[i * 7]
                nm = strings[nodes[i * 7 + 1]]
                nid = nodes[i * 7 + 2]
                sz = nodes[i * 7 + 3]
                if (
                    nm == name
                    and (self_size is None or sz == self_size)
                    and (ntype is None or nt == ntype)
                ):
                    out.append(nid)
            return out

        snap1 = take_snapshot()
        ids1 = validate_v8_heapsnapshot(snap1)
        assert int(heap_id) in ids1, f"widget heap id {heap_id} missing from snapshot"
        strs1 = set(snap1["strings"])
        assert "ProfiledWidget" in strs1, "ProfiledWidget class name missing"
        assert "ArrayBufferData" in strs1, "ArrayBufferData backing store missing"
        assert "widget_secret_marker" in strs1, "widget_secret_marker string missing"

        # P1-03: All 2,400 multi-byte UTF-8 keys (2/3/4-byte) survive CDP chunking verbatim!
        assert not any("\ufffd" in s for s in snap1["strings"]), (
            "U+FFFD found in CDP snapshot strings"
        )
        p2 = "caf" + ("\u00e9" * 8) + "_"
        p3 = ("\u6771\u4eac\u4e0a\u6d77" * 4) + "_"
        p4 = ("\U0001f600\U0001f680" * 4) + "_"
        for i in range(800):
            assert f"{p2}{i}" in strs1, f"missing 2-byte UTF-8 key {i}"
            assert f"{p3}{i}" in strs1, f"missing 3-byte UTF-8 key {i}"
            assert f"{p4}{i}" in strs1, f"missing 4-byte UTF-8 key {i}"

        keep_buf_ids1 = find_nodes(snap1, "ArrayBufferData", self_size=12345)
        drop_buf_ids1 = find_nodes(snap1, "ArrayBufferData", self_size=2048)
        keep_str_ids1 = find_nodes(snap1, "keep_live_str_54321", ntype=2)
        assert len(keep_buf_ids1) == 1 and len(drop_buf_ids1) == 1 and len(keep_str_ids1) == 1, (
            keep_buf_ids1,
            drop_buf_ids1,
            keep_str_ids1,
        )

        by_hid = ws2.call(
            "HeapProfiler.getObjectByHeapObjectId", objectId=heap_id, objectGroup="hgrp"
        )
        resolved_oid = by_hid["result"]["result"]["objectId"]
        props = ws2.call("Runtime.getProperties", objectId=resolved_oid, ownProperties=True)
        prop_map = {p["name"]: p.get("value", {}) for p in props["result"]["result"]}
        assert prop_map.get("marker", {}).get("value") == "widget_secret_marker", prop_map

        # Drop widget & dropBuf, allocate newBuf (6144 B), release groups, churn & GC ->
        # verify surviving ArrayBufferData & string keep IDENTICAL IDs (P1-02) while dead IDs vanish!
        assert "result" in ws2.call("Runtime.releaseObjectGroup", objectGroup="wgrp")
        assert "result" in ws2.call("Runtime.releaseObjectGroup", objectGroup="hgrp")
        assert "result" in ws2.call(
            "Runtime.evaluate",
            expression="globalThis.widget = null; globalThis.dropBuf = null; globalThis.newBuf = new ArrayBuffer(6144); churn(4000);",
            returnByValue=True,
        )
        assert "result" in ws2.call("HeapProfiler.collectGarbage")
        dead_res = ws2.call("HeapProfiler.getObjectByHeapObjectId", objectId=heap_id)
        assert "error" in dead_res, f"collected object should not resolve: {dead_res}"

        snap2 = take_snapshot(report_progress=False)
        ids2 = validate_v8_heapsnapshot(snap2)
        assert int(heap_id) not in ids2, "collected widget still present in snap2"
        keep_buf_ids2 = find_nodes(snap2, "ArrayBufferData", self_size=12345)
        keep_str_ids2 = find_nodes(snap2, "keep_live_str_54321", ntype=2)
        new_buf_ids2 = find_nodes(snap2, "ArrayBufferData", self_size=6144)
        assert keep_buf_ids2 == keep_buf_ids1, (
            f"P1-02 surviving ArrayBufferData ID changed: {keep_buf_ids1} -> {keep_buf_ids2}"
        )
        assert keep_str_ids2 == keep_str_ids1, (
            f"P1-02 surviving string ID changed: {keep_str_ids1} -> {keep_str_ids2}"
        )
        assert drop_buf_ids1[0] not in ids2, "dropped ArrayBufferData ID still in snap2"
        assert len(new_buf_ids2) == 1 and new_buf_ids2[0] not in ids1, (new_buf_ids2, ids1)

        assert "result" in ws2.call("HeapProfiler.disable")
        ws2.close()
        ws2 = None
        rc, _, _ = finish_proc(proc2)
        assert rc == 0, rc
    finally:
        if ws2 is not None:
            ws2.close()
        if proc2.poll() is None:
            proc2.kill()
            proc2.wait()

    # 3. P1-02a: SharedArrayBuffer round-tripped through os.Worker MUST retain its backing-store
    #    node ID when only one JS wrapper is freed, and invalidate it once the last wrapper dies.
    sab_worker = tmp_dir / "m4_sab_worker.mjs"
    sab_worker.write_text(
        "import * as os from 'qjs:os';\n"
        "const port = os.Worker.parent;\n"
        "port.onmessage = ({ data }) => {\n"
        "  new Uint8Array(data)[0] = 73;\n"
        "  port.postMessage(data);\n"
        "  port.onmessage = null;\n"
        "};\n",
        encoding="utf-8",
    )
    sab_main = tmp_dir / "m4_sab_main.mjs"
    sab_main.write_text(
        "import * as os from 'qjs:os';\n"
        "globalThis.primaryBuffer = new SharedArrayBuffer(23457);\n"
        "new Uint8Array(primaryBuffer)[1] = 91;\n"
        "globalThis.sabReady = false;\n"
        "const w = new os.Worker('./m4_sab_worker.mjs');\n"
        "w.onmessage = ({ data }) => {\n"
        "  globalThis.returnedBuffer = data;\n"
        "  globalThis.sabReady = true;\n"
        "  w.onmessage = null;\n"
        "};\n"
        "w.postMessage(primaryBuffer);\n",
        encoding="utf-8",
    )
    proc3 = spawn_qjs(cmd_prefix, ["--inspect-wait=127.0.0.1:0", "-m", sab_main.as_posix()])
    ws3 = None
    try:
        host, port, uuid = read_banner(proc3)
        ws3 = WsClient(host, port, uuid)
        assert "result" in ws3.call("Runtime.enable")
        assert "result" in ws3.call("HeapProfiler.enable")

        ready = False
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            r = ws3.call("Runtime.evaluate", expression="globalThis.sabReady", returnByValue=True)
            if r["result"]["result"].get("value") is True:
                ready = True
                break
            time.sleep(0.02)
        assert ready, "SAB worker did not return SharedArrayBuffer in time"

        def take_sab_snapshot():
            req_id = ws3.send_call("HeapProfiler.takeHeapSnapshot", reportProgress=True)
            chunks = []
            deadline_s = time.monotonic() + 20.0
            while time.monotonic() < deadline_s:
                msg = ws3.recv_message()
                if msg.get("id") == req_id:
                    assert "result" in msg, msg
                    break
                if msg.get("method") == "HeapProfiler.addHeapSnapshotChunk":
                    chunks.append(msg["params"]["chunk"])
            return json.loads("".join(chunks))

        def find_ab_ids(snap, byte_len):
            nodes = snap["nodes"]
            strings = snap["strings"]
            return [
                nodes[i * 7 + 2]
                for i in range(snap["snapshot"]["node_count"])
                if strings[nodes[i * 7 + 1]] == "ArrayBufferData" and nodes[i * 7 + 3] == byte_len
            ]

        # Snapshots 1 & 2 with both wrappers alive -> identical backing-store ID.
        s1 = take_sab_snapshot()
        ids_s1 = validate_v8_heapsnapshot(s1)
        sab_ids1 = find_ab_ids(s1, 23457)
        assert len(sab_ids1) == 1, sab_ids1

        s2 = take_sab_snapshot()
        validate_v8_heapsnapshot(s2)
        sab_ids2 = find_ab_ids(s2, 23457)
        assert sab_ids2 == sab_ids1, (sab_ids1, sab_ids2)

        # Free ONLY the returned wrapper + GC -> primaryBuffer still live, backing-store ID UNCHANGED!
        assert "result" in ws3.call(
            "Runtime.evaluate",
            expression="globalThis.returnedBuffer = null; true",
            returnByValue=True,
        )
        assert "result" in ws3.call("HeapProfiler.collectGarbage")
        chk = ws3.call(
            "Runtime.evaluate",
            expression="[primaryBuffer.byteLength, new Uint8Array(primaryBuffer)[0], new Uint8Array(primaryBuffer)[1]]",
            returnByValue=True,
        )
        assert chk["result"]["result"].get("value") == [23457, 73, 91], chk

        s3 = take_sab_snapshot()
        validate_v8_heapsnapshot(s3)
        sab_ids3 = find_ab_ids(s3, 23457)
        assert sab_ids3 == sab_ids1, (
            f"P1-02a SharedArrayBuffer backing store ID changed when 1 wrapper survived: "
            f"{sab_ids1} -> {sab_ids3}"
        )

        # Free the LAST wrapper + GC + allocate replacement 32123 B SharedArrayBuffer ->
        # old backing-store ID vanishes and new buffer receives a brand-new ID!
        assert "result" in ws3.call(
            "Runtime.evaluate",
            expression="globalThis.primaryBuffer = null; true",
            returnByValue=True,
        )
        assert "result" in ws3.call("HeapProfiler.collectGarbage")
        assert "result" in ws3.call(
            "Runtime.evaluate",
            expression="globalThis.replacementBuffer = new SharedArrayBuffer(32123); true",
            returnByValue=True,
        )

        s4 = take_sab_snapshot()
        ids_s4 = validate_v8_heapsnapshot(s4)
        assert sab_ids1[0] not in ids_s4, f"old SAB ID {sab_ids1[0]} still in s4"
        assert find_ab_ids(s4, 23457) == [], "freed 23457 B SAB still present"
        rep_ids4 = find_ab_ids(s4, 32123)
        assert len(rep_ids4) == 1 and rep_ids4[0] not in ids_s1, (rep_ids4, sab_ids1)

        assert "result" in ws3.call("HeapProfiler.disable")
        ws3.close()
        ws3 = None
        rc, _, _ = finish_proc(proc3)
        assert rc == 0, rc
    finally:
        if ws3 is not None:
            ws3.close()
        if proc3.poll() is None:
            proc3.kill()
            proc3.wait()


def test_help_localhost_and_invalid_spec(cmd_prefix):
    proc_h = spawn_qjs(cmd_prefix, ["--help"])
    rc, out, _ = finish_proc(proc_h)
    assert rc == 0
    assert "--inspect" in out and "--inspect-brk" in out and "--inspect-wait" in out

    proc_bad = spawn_qjs(cmd_prefix, ["--inspect=127.0.0.1:99999", "-e", "1"])
    rc, _, err = finish_proc(proc_bad)
    assert rc != 0 and "invalid inspector address" in err

    proc_bad_v6 = spawn_qjs(cmd_prefix, ["--inspect=::1", "-e", "1"])
    rc, _, err = finish_proc(proc_bad_v6)
    assert rc != 0 and "invalid inspector address" in err and "[::1]:9229" in err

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


def test_private_getter_step_into_warm_before_and_after_attach(cmd_prefix, tmp_dir):
    """P1-02: Debugger.stepInto must enter both direct and lazy #private getters
    whether Property IC warmed after attach or before attach."""
    script_attached = tmp_dir / "priv_getter_step_attached.js"
    script_attached.write_text(
        "class Example {\n"
        "  #value = 42;\n"
        "  #req;\n"
        "  get value() {\n"
        "    return this.#value;\n"
        "  }\n"
        "  get req() {\n"
        "    this.#req ??= { v: this.#value };\n"
        "    return this.#req;\n"
        "  }\n"
        "}\n"
        "const o = new Example();\n"
        "function readDirect(obj, stop) {\n"
        "  if (stop) { debugger; }\n"
        "  return obj.value;\n"
        "}\n"
        "function readLazy(obj, stop) {\n"
        "  if (stop) { debugger; }\n"
        "  return obj.req;\n"
        "}\n"
        "for (let i = 0; i < 40; i++) { readDirect(o, false); readLazy(o, false); }\n"
        "if (readDirect(o, true) !== 42) throw Error('direct');\n"
        "if (readLazy(o, true).v !== 42) throw Error('lazy');\n"
        "debugger;\n",
        encoding="utf-8",
    )

    # Case 1: Attached BEFORE warmup (--inspect-brk).
    proc = spawn_qjs(cmd_prefix, ["--inspect-brk=127.0.0.1:0", str(script_attached)])
    ws = None
    try:
        ws = WsClient(*read_banner(proc))
        for method in ("Runtime.enable", "Debugger.enable", "Runtime.runIfWaitingForDebugger"):
            assert "result" in ws.call(method)
        ws.wait_event("Debugger.paused")
        ws.call("Debugger.resume")
        # Step through readDirect(o, true) -> must enter `get value()` (lines 3-5, 0-based).
        ev = ws.wait_event("Debugger.paused")
        direct_lines = []
        for _ in range(10):
            top = ev["params"]["callFrames"][0]
            direct_lines.append((top["functionName"], top["location"]["lineNumber"]))
            if top["location"]["lineNumber"] in (3, 4):
                break
            ws.call("Debugger.stepInto")
            ev = ws.wait_event("Debugger.paused")
        assert any(ln in (3, 4) for _, ln in direct_lines), direct_lines
        ws.call("Debugger.resume")
        # Step through readLazy(o, true) -> must enter `get req()` (lines 6-9, 0-based).
        ev = ws.wait_event("Debugger.paused")
        lazy_lines = []
        for _ in range(10):
            top = ev["params"]["callFrames"][0]
            lazy_lines.append((top["functionName"], top["location"]["lineNumber"]))
            if top["location"]["lineNumber"] in (6, 7, 8):
                break
            ws.call("Debugger.stepInto")
            ev = ws.wait_event("Debugger.paused")
        assert any(ln in (6, 7, 8) for _, ln in lazy_lines), lazy_lines
        ws.call("Debugger.resume")
        ws.wait_event("Debugger.paused")  # final debugger;
        ws.call("Debugger.resume")
        ws.close()
        ws = None
        rc, _, err = finish_proc(proc)
        assert rc == 0, (rc, err)
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()

    # Case 2: Warmed up BEFORE Debugger.enable (--inspect-wait).
    script_prewarm = tmp_dir / "priv_getter_step_prewarm.js"
    script_prewarm.write_text(
        "class Example {\n"
        "  #value = 42;\n"
        "  #req;\n"
        "  get value() {\n"
        "    return this.#value;\n"
        "  }\n"
        "  get req() {\n"
        "    this.#req ??= { v: this.#value };\n"
        "    return this.#req;\n"
        "  }\n"
        "}\n"
        "globalThis.o = new Example();\n"
        "globalThis.readDirect = function readDirect(obj, stop) {\n"
        "  if (stop) { debugger; }\n"
        "  return obj.value;\n"
        "};\n"
        "globalThis.readLazy = function readLazy(obj, stop) {\n"
        "  if (stop) { debugger; }\n"
        "  return obj.req;\n"
        "};\n"
        "for (let i = 0; i < 64; i++) { readDirect(o, false); readLazy(o, false); }\n",
        encoding="utf-8",
    )
    proc2 = spawn_qjs(cmd_prefix, ["--inspect-wait=127.0.0.1:0", str(script_prewarm)])
    ws = None
    try:
        ws = WsClient(*read_banner(proc2))
        assert "result" in ws.call("Runtime.enable")
        assert "result" in ws.call("Debugger.enable")
        # Trigger pre-warmed readDirect(o, true) now that Debugger is attached.
        req_id = ws.send_call(
            "Runtime.evaluate", expression="readDirect(o, true)", returnByValue=True
        )
        ev = ws.wait_event("Debugger.paused")
        pre_direct = []
        for _ in range(10):
            top = ev["params"]["callFrames"][0]
            pre_direct.append((top["functionName"], top["location"]["lineNumber"]))
            if top["location"]["lineNumber"] in (3, 4):
                break
            ws.call("Debugger.stepInto")
            ev = ws.wait_event("Debugger.paused")
        assert any(ln in (3, 4) for _, ln in pre_direct), pre_direct
        ws.call("Debugger.resume")
        while True:
            msg = ws.events.pop(0) if ws.events else ws.recv_message()
            if msg.get("id") == req_id:
                assert msg["result"]["result"]["value"] == 42, msg
                break
        # Trigger pre-warmed readLazy(o, true) now that Debugger is attached.
        req_id2 = ws.send_call(
            "Runtime.evaluate", expression="readLazy(o, true).v", returnByValue=True
        )
        ev = ws.wait_event("Debugger.paused")
        pre_lazy = []
        for _ in range(10):
            top = ev["params"]["callFrames"][0]
            pre_lazy.append((top["functionName"], top["location"]["lineNumber"]))
            if top["location"]["lineNumber"] in (6, 7, 8):
                break
            ws.call("Debugger.stepInto")
            ev = ws.wait_event("Debugger.paused")
        assert any(ln in (6, 7, 8) for _, ln in pre_lazy), pre_lazy
        ws.call("Debugger.resume")
        while True:
            msg = ws.events.pop(0) if ws.events else ws.recv_message()
            if msg.get("id") == req_id2:
                assert msg["result"]["result"]["value"] == 42, msg
                break
        ws.close()
        ws = None
        rc, _, err = finish_proc(proc2)
        assert rc == 0, (rc, err)
    finally:
        if ws is not None:
            ws.close()
        if proc2.poll() is None:
            proc2.kill()
            proc2.wait()


def test_debugger_off_inspect_hint(off_cmd_prefix):
    if off_cmd_prefix is None:
        return
    for flag in ("--inspect", "--inspect=127.0.0.1:9229", "--inspect-brk", "--inspect-wait"):
        proc = spawn_qjs(off_cmd_prefix, [flag, "-e", "print(1)"])
        rc, _, err = finish_proc(proc)
        assert rc != 0, (flag, rc, err)
        assert "requires a build configured with -DQJS_DEBUGGER=ON" in err, (flag, err)
        assert "unknown option" not in err, (flag, err)

    proc_help = spawn_qjs(off_cmd_prefix, ["--help"])
    _, out_help, err_help = finish_proc(proc_help)
    assert "--inspect" not in out_help and "--inspect" not in err_help, (out_help, err_help)

    for env_key in ("QJS_INSPECT", "QJS_INSPECT_BRK"):
        proc_env = spawn_qjs(off_cmd_prefix, ["-e", "print(42)"], env={env_key: "1"})
        rc, out, err = finish_proc(proc_env)
        assert rc == 0 and out.strip() == "42", (env_key, rc, out, err)
        hint = f"{env_key} requires a build configured with -DQJS_DEBUGGER=ON"
        assert hint in err, (env_key, err)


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
        test_script_id_breakpoint_and_stepping(cmd_prefix, tmp_dir)
        test_sources_and_heap_after_reconnect(cmd_prefix, tmp_dir)
        test_inspect_active_timer_wakeup_and_auto_exit(cmd_prefix, tmp_dir)
        test_hot_first_attach_in_sync_loop(cmd_prefix, tmp_dir)
        test_signal_interrupt_top_level_await(cmd_prefix, tmp_dir)
        test_env_brk_and_quit_skip(cmd_prefix)
        test_module_top_level_await_and_worker(cmd_prefix, tmp_dir)
        test_64_workers_cdp_wakeup_and_last_worker(cmd_prefix, tmp_dir)
        test_no_inspector_timer_vs_microtasks_compat(cmd_prefix, tmp_dir, off_cmd_prefix)
        test_m4_cpu_profiler_and_heap_snapshot(cmd_prefix, tmp_dir)
        test_help_localhost_and_invalid_spec(cmd_prefix)
        test_debugger_off_inspect_hint(off_cmd_prefix)
        test_private_getter_step_into_warm_before_and_after_attach(cmd_prefix, tmp_dir)

    print("CLI_INSPECT_PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
