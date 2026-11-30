"""Compare CDP observability for source and the three qjsc bytecode modes."""

import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from test_cli_inspect import WsClient, finish_proc, read_banner, spawn_qjs


PAYLOAD = """function quote(quantity) {
  const price = quantity + 2;
  return price * 2;
}
const answer = quote(19);
try { throw 17; } catch (e) { if (e !== 17) throw e; }
function workPayload() {
  const end = Date.now() + 300;
  while (Date.now() < end) {}
}
workPayload();
console.log("PAYLOAD_DONE", answer);
"""
BYTECODE_LOADER = """const bytes = std.loadFile("payload.qbc", {binary: true});
const fn = bjson.read(bytes.buffer, bytes.byteOffset, bytes.byteLength, bjson.READ_OBJ_BYTECODE);
std.evalScript(fn, {eval_function: true});
"""


def check_payload(exe, cwd, source):
    body = 'std.loadScript("payload.js");' if source else BYTECODE_LOADER
    loader = (
        "function run() {\n"
        + body
        + "\n}\n"
        + (
            'function wait() { if (os.stat("go")[1] === 0) run(); else os.setTimeout(wait, 10); }\nwait();\n'
        )
    )
    (cwd / "loader.js").write_text(loader, encoding="utf-8")
    proc = spawn_qjs(exe, ["--std", "--inspect-wait=127.0.0.1:0", "loader.js"], cwd=cwd)
    ws = None
    try:
        ws = WsClient(*read_banner(proc))
        for method in ("Runtime.enable", "Debugger.enable", "Profiler.enable"):
            assert "result" in ws.call(method)
        bp = ws.call("Debugger.setBreakpointByUrl", urlRegex=r"(^|/)payload\.js$", lineNumber=2)
        bp_id = bp["result"]["breakpointId"]
        assert "result" in ws.call("Debugger.setPauseOnExceptions", state="all")
        assert "result" in ws.call("Profiler.start")
        assert "result" in ws.call("Runtime.runIfWaitingForDebugger")
        (cwd / "go").touch()
        parsed = hit = caught = False
        while True:
            event = ws.events.pop(0) if ws.events else ws.recv_message()
            method = event.get("method")
            p = event.get("params", {})
            if (
                method == "Debugger.scriptParsed"
                and p["url"].replace("\\", "/").split("/")[-1] == "payload.js"
            ):
                assert (
                    ws.call("Debugger.getScriptSource", scriptId=p["scriptId"])["result"][
                        "scriptSource"
                    ]
                    == PAYLOAD
                )
                parsed = True
            elif method == "Debugger.paused":
                frame = p["callFrames"][0]
                if bp_id in p.get("hitBreakpoints", []):
                    assert (
                        frame["functionName"] == "quote" and frame["location"]["lineNumber"] == 2
                    ), frame
                    value = ws.call(
                        "Debugger.evaluateOnCallFrame",
                        callFrameId=frame["callFrameId"],
                        expression="price",
                    )
                    assert value["result"]["result"]["value"] == 21, value
                    hit = True
                if p["reason"] == "exception":
                    assert (frame["location"]["scriptId"] != "0") == source, frame
                    caught = True
                assert "result" in ws.call("Debugger.resume")
            elif (
                method == "Runtime.consoleAPICalled" and p["args"][0].get("value") == "PAYLOAD_DONE"
            ):
                assert p["args"][1]["value"] == 42, p
                break
        assert (parsed, hit, caught) == (source, source, True), (parsed, hit, caught)
        profile = ws.call("Profiler.stop")["result"]["profile"]
        assert profile["samples"] and len(profile["samples"]) == len(profile["timeDeltas"])
        sampled_ids = set(profile["samples"])
        assert any(
            n["id"] in sampled_ids and n["callFrame"]["functionName"] == "workPayload"
            for n in profile["nodes"]
        ), profile["nodes"]
        assert "result" in ws.call("HeapProfiler.enable")
        assert "result" in ws.call("HeapProfiler.takeHeapSnapshot", reportProgress=False)
        chunks = [
            e["params"]["chunk"]
            for e in ws.events
            if e["method"] == "HeapProfiler.addHeapSnapshotChunk"
        ]
        assert json.loads("".join(chunks))["snapshot"]["node_count"] > 0
        ws.close()
        ws = None
        rc, out, err = finish_proc(proc)
        assert rc == 0 and "PAYLOAD_DONE 42" in out, (rc, out, err)
    finally:
        if ws:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--qjsc", required=True, type=Path)
    parser.add_argument("--runner", nargs=argparse.REMAINDER, default=[])
    args = parser.parse_args()
    exe = [*args.runner, str(args.exe.resolve())]
    qjsc = [*args.runner, str(args.qjsc.resolve())]
    with tempfile.TemporaryDirectory(prefix="qjs-bytecode-") as tmp:
        root = Path(tmp)
        (root / "payload.js").write_bytes(PAYLOAD.encode())
        check_payload(exe, root, True)
        for name, flags in (("full", []), ("strip-source", ["-s"]), ("strip-debug", ["-s", "-s"])):
            case = root / name
            case.mkdir()
            subprocess.run(
                [
                    *qjsc,
                    "-b",
                    "-C",
                    *flags,
                    "-n",
                    "payload.js",
                    "-o",
                    str(case / "payload.qbc"),
                    "payload.js",
                ],
                cwd=root,
                check=True,
            )
            check_payload(exe, case, False)
    print("DEBUGGER_BYTECODE_PASS")


if __name__ == "__main__":
    main()
