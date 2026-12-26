import fs from "node:fs";
import { WASI } from "node:wasi";

const wasmPath = process.argv[2];
const negativeEmptyChunk = process.argv.includes("--negative-empty-chunk");
if (!wasmPath) {
  console.error("Usage: node test_wasi_cdp_host.mjs <reactor.wasm> [--negative-empty-chunk]");
  process.exit(2);
}

export function validateHeapSnapshotChunks(chunks, resp) {
  if (!resp || resp.error) {
    throw new Error(`HeapProfiler.takeHeapSnapshot failed: ${JSON.stringify(resp)}`);
  }
  if (!Array.isArray(chunks) || chunks.length === 0) {
    throw new Error("Expected >= 1 HeapProfiler.addHeapSnapshotChunk event");
  }
  for (let i = 0; i < chunks.length; i++) {
    if (typeof chunks[i] !== "string" || chunks[i].length === 0) {
      throw new Error(`HeapProfiler.addHeapSnapshotChunk[${i}] is empty or non-string`);
    }
  }
  let snap;
  try {
    snap = JSON.parse(chunks.join(""));
  } catch (err) {
    throw new Error(`Reassembled heap snapshot is not valid JSON: ${err.message}`);
  }
  if (!snap || typeof snap !== "object" || !snap.snapshot || !snap.snapshot.meta) {
    throw new Error("Heap snapshot missing snapshot.meta");
  }
  if (!(snap.snapshot.node_count > 0)) {
    throw new Error(`Heap snapshot node_count must be > 0, got ${snap.snapshot.node_count}`);
  }
  if (!Array.isArray(snap.nodes) || snap.nodes.length === 0) {
    throw new Error("Heap snapshot missing non-empty nodes array");
  }
  if (!Array.isArray(snap.strings) || snap.strings.length === 0) {
    throw new Error("Heap snapshot missing non-empty strings array");
  }
  return snap;
}

async function main() {
  const wasi = new WASI({ version: "preview1" });
  const mod = await WebAssembly.compile(fs.readFileSync(wasmPath));

  let inst = null;
  let nextId = 1;
  const messages = [];
  let pausedFrameId = null;
  let pausedLine = -1;
  const heapChunkPayloads = [];
  let heapNodeCount = 0;
  let pumpStep = 0;

  function writeStr(str) {
    const buf = Buffer.from(str, "utf8");
    const ptr = inst.exports.wasm_alloc(buf.length);
    new Uint8Array(inst.exports.memory.buffer, ptr, buf.length).set(buf);
    return [ptr, buf.length];
  }

  function dispatch(method, params = {}) {
    const id = nextId++;
    const payload = JSON.stringify({ id, method, params });
    const [ptr, len] = writeStr(payload);
    const rc = inst.exports.test_dispatch(ptr, len);
    inst.exports.wasm_free(ptr);
    if (rc < 0) {
      throw new Error(`CDP dispatch failed for ${method}: rc=${rc}`);
    }
    return id;
  }

  const imports = {
    ...(typeof wasi.getImportObject === "function"
      ? wasi.getImportObject()
      : { wasi_snapshot_preview1: wasi.wasiImport }),
    env: {
      qjs_cdp_host_send(ptr, len) {
        const text = Buffer.from(inst.exports.memory.buffer, ptr, len).toString("utf8");
        const msg = JSON.parse(text);
        messages.push(msg);
        if (msg.method === "Debugger.paused") {
          pausedFrameId = msg.params.callFrames[0].callFrameId;
          pausedLine = msg.params.callFrames[0].location.lineNumber + 1;
        } else if (msg.method === "HeapProfiler.addHeapSnapshotChunk") {
          heapChunkPayloads.push(negativeEmptyChunk ? "" : msg.params?.chunk);
        }
      },
      qjs_cdp_host_pump(_waitMs) {
        pumpStep++;
        if (pumpStep === 1) {
          const evalId = dispatch("Debugger.evaluateOnCallFrame", {
            callFrameId: pausedFrameId,
            expression: "c + 100",
          });
          const evalResp = messages.find((m) => m.id === evalId);
          if (!evalResp || evalResp.result?.result?.value !== 142) {
            throw new Error(`Unexpected evaluateOnCallFrame: ${JSON.stringify(evalResp)}`);
          }

          const setId = dispatch("Debugger.setVariableValue", {
            scopeNumber: 0,
            variableName: "c",
            newValue: { value: 50 },
            callFrameId: pausedFrameId,
          });
          const setResp = messages.find((m) => m.id === setId);
          if (!setResp || setResp.error) {
            throw new Error(`setVariableValue failed: ${JSON.stringify(setResp)}`);
          }

          const snapId = dispatch("HeapProfiler.takeHeapSnapshot", { reportProgress: false });
          const snapResp = messages.find((m) => m.id === snapId);
          const snap = validateHeapSnapshotChunks(heapChunkPayloads, snapResp);
          heapNodeCount = snap.snapshot.node_count;

          dispatch("Debugger.resume");
        }
        return 0;
      },
    },
  };

  inst = await WebAssembly.instantiate(mod, imports);
  wasi.initialize(inst);

  if (inst.exports.test_init() !== 0) {
    throw new Error("test_init failed");
  }

  dispatch("Runtime.enable");
  dispatch("Debugger.enable");
  dispatch("HeapProfiler.enable");
  dispatch("Debugger.setBreakpointByUrl", {
    lineNumber: 2,
    url: "app.js",
  });

  const code = "function add(a, b) {\n  let c = a + b;\n  return c * 2;\n}\nadd(19, 23);\n";
  const [cp, cl] = writeStr(code);
  const [fp, fl] = writeStr("app.js");
  const result = inst.exports.test_eval_i32(cp, cl, fp, fl);
  inst.exports.wasm_free(cp);
  inst.exports.wasm_free(fp);

  if (pausedLine !== 3) {
    throw new Error(`Expected breakpoint pause at line 3, got ${pausedLine}`);
  }
  if (result !== 100) {
    throw new Error(`Expected result 100 after live variable edit, got ${result}`);
  }

  // Verify cooperative safepoint CPU profiling captures non-empty samples with named JS frame
  dispatch("Debugger.setBreakpointsActive", { active: false });
  dispatch("Profiler.enable");
  dispatch("Profiler.setSamplingInterval", { interval: 1000 });
  const startId = dispatch("Profiler.start");
  const startResp = messages.find((m) => m.id === startId);
  if (!startResp || startResp.error) {
    throw new Error(`Profiler.start failed: ${JSON.stringify(startResp)}`);
  }

  const hotCode = [
    "function hotWork(n) {",
    "  let acc = 0;",
    "  for (let i = 0; i < n; i++) {",
    "    acc = (acc + ((i * 3) ^ (i >>> 1))) | 0;",
    "  }",
    "  return acc;",
    "}",
    "hotWork(400000);",
  ].join("\n");
  const [hp, hl] = writeStr(hotCode);
  const [hfp, hfl] = writeStr("profile.js");
  const hotResult = inst.exports.test_eval_i32(hp, hl, hfp, hfl);
  inst.exports.wasm_free(hp);
  inst.exports.wasm_free(hfp);
  if (hotResult === -888888 || hotResult === -999999) {
    throw new Error(`hotWork eval failed: ${hotResult}`);
  }

  const stopId = dispatch("Profiler.stop");
  const stopResp = messages.find((m) => m.id === stopId);
  const profile = stopResp?.result?.profile;
  if (!profile || !Array.isArray(profile.samples) || profile.samples.length === 0) {
    throw new Error(`Expected non-empty CPU profile samples, got: ${JSON.stringify(stopResp)}`);
  }
  const hasHotWork =
    Array.isArray(profile.nodes) &&
    profile.nodes.some((n) => n?.callFrame?.functionName === "hotWork");
  if (!hasHotWork) {
    throw new Error(
      `Expected CPU profile to include named JS frame 'hotWork', nodes=${JSON.stringify(profile.nodes)}`,
    );
  }

  inst.exports.test_destroy();

  // Verify two independent JSRuntime sessions coexist and detaching runtime 0 leaves runtime 1
  // fully functional (including cooperative safepoint CPU profiling).
  function dispatchDual(slot, method, params = {}) {
    const id = nextId++;
    const payload = JSON.stringify({ id, method, params });
    const [ptr, len] = writeStr(payload);
    const rc = inst.exports.test_dual_dispatch(slot, ptr, len);
    inst.exports.wasm_free(ptr);
    if (rc < 0) {
      throw new Error(`Dual CDP dispatch failed on slot ${slot} for ${method}: rc=${rc}`);
    }
    const resp = messages.find((m) => m.id === id);
    if (!resp || resp.error) {
      throw new Error(`Dual CDP ${method} failed on slot ${slot}: ${JSON.stringify(resp)}`);
    }
    return resp;
  }

  if (inst.exports.test_dual_init(0) !== 0 || inst.exports.test_dual_init(1) !== 0) {
    throw new Error("test_dual_init failed for slot 0 or slot 1");
  }
  dispatchDual(0, "Runtime.enable");
  dispatchDual(0, "Profiler.enable");
  dispatchDual(0, "Profiler.setSamplingInterval", { interval: 1000 });
  dispatchDual(1, "Runtime.enable");
  dispatchDual(1, "Profiler.enable");
  dispatchDual(1, "Profiler.setSamplingInterval", { interval: 1000 });

  const dualExpr0 =
    "(function dualWork0(n){ let s = 0; for (let i = 0; i < n; i++) s = (s + i) | 0; return s; })(600000)";
  const dualExpr1 =
    "(function dualWork1(n){ let s = 0; for (let i = 0; i < n; i++) s = (s + i) | 0; return s; })(600000)";

  dispatchDual(0, "Profiler.start");
  dispatchDual(0, "Runtime.evaluate", { expression: dualExpr0 });
  const stop0 = dispatchDual(0, "Profiler.stop");
  if (!stop0?.result?.profile?.samples?.length) {
    throw new Error(`Dual runtime 0 captured 0 CPU samples: ${JSON.stringify(stop0)}`);
  }

  // Destroy runtime 0 while runtime 1 stays live
  inst.exports.test_dual_destroy(0);

  dispatchDual(1, "Profiler.start");
  const eval1 = dispatchDual(1, "Runtime.evaluate", { expression: dualExpr1 });
  const stop1 = dispatchDual(1, "Profiler.stop");
  const dualProfile1 = stop1?.result?.profile;
  const dualHasWork1 =
    Array.isArray(dualProfile1?.nodes) &&
    dualProfile1.nodes.some((n) => n?.callFrame?.functionName === "dualWork1");
  if (
    typeof eval1?.result?.result?.value !== "number" ||
    !dualProfile1?.samples?.length ||
    !dualHasWork1
  ) {
    throw new Error(
      `Dual runtime 1 failed after runtime 0 teardown: eval=${JSON.stringify(eval1)} stop=${JSON.stringify(stop1)}`,
    );
  }
  inst.exports.test_dual_destroy(1);

  console.log(
    `WASI_CDP_REACTOR_PASS paused_line=${pausedLine} heap_chunks=${heapChunkPayloads.length} heap_nodes=${heapNodeCount} cpu_samples=${profile.samples.length} dual_rt1_samples=${dualProfile1.samples.length} result=${result}`,
  );
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
