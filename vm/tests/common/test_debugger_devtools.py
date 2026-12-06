"""Consume QuickJS source locations and snapshot events with Chrome's bundled DevTools."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from urllib.parse import urljoin

from test_cli_inspect import WsClient, finish_proc, read_banner, spawn_qjs


def evaluate(page, expression):
    try:
        reply = page.call(
            "Runtime.evaluate", expression=expression, awaitPromise=True, returnByValue=True
        )
    except TimeoutError as exc:
        logs = [
            e
            for e in page.events
            if e.get("method") in ("Runtime.consoleAPICalled", "Runtime.exceptionThrown")
        ]
        raise TimeoutError(
            f"Runtime.evaluate timed out for {expression[:120]!r}; console/exceptions={logs[-10:]}"
        ) from exc
    result = reply["result"]
    assert "exceptionDetails" not in result, result.get("exceptionDetails")
    return result["result"].get("value")


def check_frontend(page, exe, root):
    script = root / "bundle.js"
    proc = spawn_qjs([exe], ["--inspect-brk=127.0.0.1:0", str(script)])
    ws = None
    try:
        ws = WsClient(*read_banner(proc))
        assert "result" in ws.call("Debugger.enable")
        assert "result" in ws.call("Runtime.runIfWaitingForDebugger")
        ws.wait_event("Debugger.paused")
        parsed = ws.wait_event(
            "Debugger.scriptParsed", lambda e: e["params"]["url"].endswith("/bundle.js")
        )["params"]
        sid = parsed["scriptId"]
        assert ws.call("Debugger.getScriptSource", scriptId=sid)["result"][
            "scriptSource"
        ] == script.read_text(encoding="utf-8")
        map_url = urljoin(parsed["url"], parsed["sourceMapURL"])
        assert map_url == (root / "bundle.js.map").as_uri(), map_url
        raw = json.loads((root / "bundle.js.map").read_text(encoding="utf-8"))
        assert set(raw["sources"]) == {"main.ts", "price.ts"}
        assert len(raw["sources"]) == len(raw["sourcesContent"])
        for name, content in zip(raw["sources"], raw["sourcesContent"]):
            assert content == (root / name).read_text(encoding="utf-8")
        loc = evaluate(
            page,
            f"""(async () => {{
            const SDK = await import(new URL('/devtools/core/sdk/sdk.js', document.URL).href);
            globalThis.map = new SDK.SourceMap.SourceMap({json.dumps(parsed["url"])}, {json.dumps(map_url)}, {json.dumps(raw)}, console);
            const price = map.sourceURLs().find(url => url.endsWith('/price.ts'));
            const entry = map.sourceLineMapping(price, 2, 2);
            return {{lineNumber: entry.lineNumber, columnNumber: entry.columnNumber}};
        }})()""",
        )
        bp = ws.call("Debugger.setBreakpoint", location={"scriptId": sid, **loc})["result"]
        assert "result" in ws.call("Debugger.resume")
        paused = ws.wait_event("Debugger.paused")["params"]
        assert bp["breakpointId"] in paused["hitBreakpoints"], paused
        frame = paused["callFrames"][0]
        actual = frame["location"]
        assert actual["scriptId"] == sid and frame["functionName"] == "total", frame
        original = evaluate(
            page, f"map.findEntry({actual['lineNumber']}, {actual['columnNumber']})"
        )
        assert original["sourceURL"].endswith("/price.ts") and original["sourceLineNumber"] == 2, (
            original
        )
        assert (
            ws.call(
                "Debugger.evaluateOnCallFrame",
                callFrameId=frame["callFrameId"],
                expression="doubled",
            )["result"]["result"]["value"]
            == 40
        )

        # Follow the Memory panel's actual stream order: progress creates the loader,
        # chunks feed it, and the response closes it and waits for buildSnapshot.
        assert "result" in ws.call("HeapProfiler.enable")
        request = ws.send_call("HeapProfiler.takeHeapSnapshot", reportProgress=True)
        started = False
        chunks = 0
        while True:
            event = ws.events.pop(0) if ws.events else ws.recv_message()
            if event.get("id") == request:
                assert "result" in event, event
                break
            if event["method"] == "HeapProfiler.reportHeapSnapshotProgress" and event["params"].get(
                "finished"
            ):
                assert not started and not chunks
                evaluate(
                    page,
                    """(async () => {
                    const url = new URL('/devtools/models/heap_snapshot/heap_snapshot.js', document.URL);
                    const {HeapSnapshotProxy} = await import(url.href);
                    globalThis.worker = new HeapSnapshotProxy.HeapSnapshotWorkerProxy(() => {}, console);
                    globalThis.loaded = new Promise(resolve => { globalThis.loader = worker.createLoader(1, resolve); });
                })()""",
                )
                started = True
            elif event["method"] == "HeapProfiler.addHeapSnapshotChunk":
                assert started
                evaluate(page, "loader.write(" + json.dumps(event["params"]["chunk"]) + ")")
                chunks += 1
        assert chunks
        size = evaluate(
            page, "(async () => {await loader.close(); return (await loaded).totalSize;})()"
        )
        assert size > 0, size
        evaluate(page, "worker.dispose()")
        assert "result" in ws.call("Debugger.resume")
        rc, out, err = finish_proc(proc)
        assert rc == 0 and out.strip() == "42", (rc, out, err)
    finally:
        if ws:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--chrome", required=True)
    parser.add_argument("--esbuild-module", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="qjs-devtools-") as tmp:
        root = Path(tmp).resolve()
        (root / "main.ts").write_bytes(b'import {total} from "./price";\nconsole.log(total(20));\n')
        (root / "price.ts").write_bytes(
            b"export function total(x: number) {\n  const doubled = x * 2;\n  return doubled + 2;\n}\n"
        )
        subprocess.run(
            [
                "node",
                "-e",
                "require(process.argv[1]).buildSync({entryPoints:['main.ts'], bundle:true, sourcemap:'linked', outfile:'bundle.js'})",
                str(args.esbuild_module.resolve()),
            ],
            cwd=root,
            check=True,
        )
        profile = root / "chrome"
        chrome_err = root / "chrome-stderr.log"
        # Only the isolated browser receives debugging commands. Its HTTP endpoint
        # serves the same frontend modules and worker as the installed Memory panel.
        flags = []
        if os.name == "nt":
            flags.append("--do-not-de-elevate")
        elif sys.platform == "darwin":
            # Avoid macOS Keychain dialogs, GPU init stalls, and occluded-window worker throttling
            # in headless CI VMs.
            flags.extend(
                [
                    "--use-mock-keychain",
                    "--disable-gpu",
                    "--disable-background-timer-throttling",
                    "--disable-backgrounding-occluded-windows",
                    "--disable-renderer-backgrounding",
                ]
            )
        err_fh = chrome_err.open("wb")
        chrome = subprocess.Popen(
            [
                args.chrome,
                *flags,
                "--headless=new",
                "--disable-background-networking",
                "--no-first-run",
                "--no-default-browser-check",
                "--remote-debugging-port=0",
                "--user-data-dir=" + str(profile),
                "about:blank",
            ],
            stdout=subprocess.DEVNULL,
            stderr=err_fh,
        )
        browser = page = None
        try:
            active = profile / "DevToolsActivePort"
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline:
                try:
                    endpoint = active.read_text(encoding="ascii").splitlines()
                except (FileNotFoundError, PermissionError):
                    # Windows can see the profile file while Chrome still holds its write lock.
                    endpoint = []
                if (
                    len(endpoint) == 2
                    and endpoint[0].isdigit()
                    and endpoint[1].startswith("/devtools/browser/")
                ):
                    port, browser_path = endpoint
                    break
                if chrome.poll() is not None:
                    err_fh.flush()
                    tail = chrome_err.read_text(encoding="utf-8", errors="replace")[-2000:]
                    raise RuntimeError(
                        f"Chrome exited before publishing a debugging port ({chrome.returncode}):\n"
                        + tail
                    )
                time.sleep(0.1)
            else:
                err_fh.flush()
                tail = chrome_err.read_text(encoding="utf-8", errors="replace")[-2000:]
                raise TimeoutError(
                    "Chrome did not publish DevToolsActivePort within 60 seconds:\n" + tail
                )
            browser = WsClient("127.0.0.1", int(port), browser_path.lstrip("/"))
            target = browser.call("Target.createTarget", url="about:blank")["result"]["targetId"]
            page = WsClient("127.0.0.1", int(port), "devtools/page/" + target)
            page.sock.settimeout(30)
            frontend = f"http://127.0.0.1:{port}/devtools/js_app.html"
            assert "result" in page.call("Runtime.enable")
            assert "result" in page.call("Page.enable")
            assert "result" in page.call("Page.bringToFront")
            assert "result" in page.call("Page.setLifecycleEventsEnabled", enabled=True)
            navigation = page.call("Page.navigate", url=frontend)["result"]
            assert "errorText" not in navigation, navigation
            page.wait_event(
                "Page.lifecycleEvent",
                lambda e: e["params"]["loaderId"] == navigation["loaderId"]
                and e["params"]["name"] == "load",
            )
            assert evaluate(page, "document.URL") == frontend
            check_frontend(page, str(args.exe.resolve()), root)
        finally:
            try:
                if page:
                    page.close()
                if browser:
                    try:
                        browser.send_call("Browser.close")
                    finally:
                        browser.close()
            finally:
                try:
                    chrome.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    chrome.kill()
                    chrome.wait()
                finally:
                    err_fh.close()
    print("DEVTOOLS_FRONTEND_PASS")


if __name__ == "__main__":
    main()
