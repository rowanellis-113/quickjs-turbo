import fs from "node:fs";
import { WASI } from "node:wasi";

const EXPECTED_EXPORTS = [
  "QJS_WasmCdpAttach",
  "QJS_WasmCdpDetach",
  "QJS_WasmCdpOnConnected",
  "QJS_WasmCdpOnDisconnected",
  "QJS_WasmCdpIsWaiting",
  "QJS_WasmCdpIsPaused",
  "QJS_WasmCdpDispatch",
  "QJS_WasmCdpRequestPause",
  "QJS_WasmCdpTerminateFromPause",
];

const EXPECTED_IMPORTS = ["qjs_cdp_host_send", "qjs_cdp_host_pump"];

const wasmPath = process.argv[2];
const expectNoCdp = process.argv.includes("--expect-no-cdp");
if (!wasmPath) {
  console.error("Usage: node test_wasi_cdp_shipped.mjs <qjs.wasm> [--expect-no-cdp]");
  process.exit(2);
}

async function main() {
  const mod = await WebAssembly.compile(fs.readFileSync(wasmPath));
  const exportNames = new Set(WebAssembly.Module.exports(mod).map((e) => e.name));
  const envImports = new Set(
    WebAssembly.Module.imports(mod)
      .filter((i) => i.module === "env")
      .map((i) => i.name),
  );

  const presentExports = EXPECTED_EXPORTS.filter((n) => exportNames.has(n));
  const presentImports = EXPECTED_IMPORTS.filter((n) => envImports.has(n));

  if (expectNoCdp) {
    if (presentExports.length !== 0 || presentImports.length !== 0) {
      throw new Error(
        `QJS_DEBUGGER=OFF qjs.wasm leaked CDP symbols: exports=${JSON.stringify(presentExports)} imports=${JSON.stringify(presentImports)}`,
      );
    }
    const wasi = new WASI({ version: "preview1" });
    const inst = await WebAssembly.instantiate(
      mod,
      typeof wasi.getImportObject === "function"
        ? wasi.getImportObject()
        : { wasi_snapshot_preview1: wasi.wasiImport },
    );
    wasi.initialize(inst);
    if (inst.exports.qjs_init() !== 0) {
      throw new Error("qjs_init failed on QJS_DEBUGGER=OFF qjs.wasm");
    }
    inst.exports.qjs_destroy();
    console.log("WASI_CDP_SHIPPED_OFF_PASS exports=0 imports=0");
    return;
  }

  if (presentExports.length !== EXPECTED_EXPORTS.length) {
    const missing = EXPECTED_EXPORTS.filter((n) => !exportNames.has(n));
    throw new Error(`Shipped qjs.wasm missing CDP exports: ${JSON.stringify(missing)}`);
  }
  if (presentImports.length !== EXPECTED_IMPORTS.length) {
    const missing = EXPECTED_IMPORTS.filter((n) => !envImports.has(n));
    throw new Error(`Shipped qjs.wasm missing env CDP imports: ${JSON.stringify(missing)}`);
  }

  const wasi = new WASI({ version: "preview1" });
  let inst = null;
  const messages = [];

  const imports = {
    ...(typeof wasi.getImportObject === "function"
      ? wasi.getImportObject()
      : { wasi_snapshot_preview1: wasi.wasiImport }),
    env: {
      qjs_cdp_host_send(ptr, len) {
        const text = Buffer.from(inst.exports.memory.buffer, ptr, len).toString("utf8");
        messages.push(JSON.parse(text));
      },
      qjs_cdp_host_pump(_waitMs) {
        return -1;
      },
    },
  };

  inst = await WebAssembly.instantiate(mod, imports);
  wasi.initialize(inst);

  if (inst.exports.qjs_init() !== 0) {
    throw new Error("qjs_init failed on shipped qjs.wasm");
  }
  const ctx = inst.exports.qjs_get_context();
  if (!ctx) {
    throw new Error("qjs_get_context returned null on shipped qjs.wasm");
  }
  const cdpA = inst.exports.QJS_WasmCdpAttach(ctx, 0);
  if (!cdpA) {
    throw new Error("QJS_WasmCdpAttach returned null on shipped qjs.wasm");
  }
  if (inst.exports.QJS_WasmCdpOnConnected(cdpA) !== 0) {
    throw new Error("QJS_WasmCdpOnConnected failed on shipped qjs.wasm");
  }

  let nextId = 1;
  function dispatch(session, method, params = {}) {
    const id = nextId++;
    const buf = Buffer.from(JSON.stringify({ id, method, params }), "utf8");
    const ptr = inst.exports.malloc(buf.length);
    new Uint8Array(inst.exports.memory.buffer, ptr, buf.length).set(buf);
    const rc = inst.exports.QJS_WasmCdpDispatch(session, ptr, buf.length);
    inst.exports.free(ptr);
    if (rc < 0) {
      throw new Error(`QJS_WasmCdpDispatch failed for ${method}: rc=${rc}`);
    }
    const resp = messages.find((m) => m.id === id);
    if (!resp || resp.error) {
      throw new Error(`CDP ${method} returned error: ${JSON.stringify(resp)}`);
    }
    return resp;
  }

  const BUSY_EXPR = [
    "(function busyWork(n) {",
    "  let acc = 0;",
    "  for (let i = 0; i < n; i++) {",
    "    acc = (acc + ((i * 3) ^ (i >>> 1))) | 0;",
    "  }",
    "  return acc;",
    "})(800000)",
  ].join("\n");

  const EXPECTED_BUSY = (() => {
    let acc = 0;
    for (let i = 0; i < 800000; i++) {
      acc = (acc + ((i * 3) ^ (i >>> 1))) | 0;
    }
    return acc;
  })();

  function recordBusyWork(session, label, alreadyStarted = false) {
    if (!alreadyStarted) {
      dispatch(session, "Profiler.start");
    }
    const evalResp = dispatch(session, "Runtime.evaluate", { expression: BUSY_EXPR });
    const gotVal = evalResp?.result?.result?.value;
    if (gotVal !== EXPECTED_BUSY) {
      throw new Error(`[${label}] Expected busyWork=${EXPECTED_BUSY}, got ${gotVal}`);
    }
    const stopResp = dispatch(session, "Profiler.stop");
    const profile = stopResp?.result?.profile;
    if (!profile || !Array.isArray(profile.samples) || profile.samples.length === 0) {
      throw new Error(
        `[${label}] Expected non-empty CPU profile samples, got ${JSON.stringify(stopResp)}`,
      );
    }
    const hasBusyWork =
      Array.isArray(profile.nodes) &&
      profile.nodes.some((n) => n?.callFrame?.functionName === "busyWork");
    if (!hasBusyWork) {
      throw new Error(
        `[${label}] Expected named JS frame 'busyWork' in profile nodes=${JSON.stringify(profile.nodes)}`,
      );
    }
    return profile.samples.length;
  }

  dispatch(cdpA, "Runtime.enable");
  const evalResp = dispatch(cdpA, "Runtime.evaluate", { expression: "6 * 7" });
  const val = evalResp?.result?.result?.value;
  if (val !== 42) {
    throw new Error(`Expected Runtime.evaluate('6 * 7') === 42, got: ${JSON.stringify(evalResp)}`);
  }

  // P2-01a Sequence 1: A records -> A disconnects (handle kept) -> B connects & records ->
  // delayed Detach(A) -> B must keep capturing named 'busyWork' samples.
  dispatch(cdpA, "Profiler.enable");
  dispatch(cdpA, "Profiler.setSamplingInterval", { interval: 1000 });
  const samplesA = recordBusyWork(cdpA, "A-initial");

  inst.exports.QJS_WasmCdpOnDisconnected(cdpA);

  const cdpB = inst.exports.QJS_WasmCdpAttach(ctx, 0);
  if (!cdpB) {
    throw new Error("Second QJS_WasmCdpAttach(B) returned null");
  }
  if (inst.exports.QJS_WasmCdpOnConnected(cdpB) !== 0) {
    throw new Error("QJS_WasmCdpOnConnected(B) failed after A disconnected");
  }
  dispatch(cdpB, "Runtime.enable");
  dispatch(cdpB, "Profiler.enable");
  dispatch(cdpB, "Profiler.setSamplingInterval", { interval: 1000 });
  const samplesBBeforeDetachA = recordBusyWork(cdpB, "B-before-detach-A");

  // Delayed destroy of old disconnected handle A must NOT clear B's interrupt callback
  inst.exports.QJS_WasmCdpDetach(cdpA);
  const samplesBAfterDetachA = recordBusyWork(cdpB, "B-after-detach-A");

  // P2-01a Sequence 2: While B is connected and actively recording, C attaches,
  // OnConnected(C) is rejected (-1), Detach(C) cleans up C -> B's in-flight and next
  // recordings must both keep capturing named 'busyWork' samples.
  dispatch(cdpB, "Profiler.start");
  const cdpC = inst.exports.QJS_WasmCdpAttach(ctx, 0);
  if (!cdpC) {
    throw new Error("Third QJS_WasmCdpAttach(C) returned null");
  }
  const rcC = inst.exports.QJS_WasmCdpOnConnected(cdpC);
  if (rcC !== -1) {
    throw new Error(`Expected rejected QJS_WasmCdpOnConnected(C) === -1, got ${rcC}`);
  }
  inst.exports.QJS_WasmCdpDetach(cdpC);

  const samplesBInFlight = recordBusyWork(cdpB, "B-inflight-after-rejected-C", true);
  const samplesBNext = recordBusyWork(cdpB, "B-next-after-rejected-C");

  // Sequence 3: Same-handle disconnect and reconnect keeps sampling intact.
  inst.exports.QJS_WasmCdpOnDisconnected(cdpB);
  if (inst.exports.QJS_WasmCdpOnConnected(cdpB) !== 0) {
    throw new Error("Same-handle reconnect QJS_WasmCdpOnConnected(B) failed");
  }
  dispatch(cdpB, "Runtime.enable");
  dispatch(cdpB, "Profiler.enable");
  dispatch(cdpB, "Profiler.setSamplingInterval", { interval: 1000 });
  const samplesBReconnect = recordBusyWork(cdpB, "B-same-handle-reconnect");

  // Sequence 4a: Old session replaces embedder hooks (e.g. sets 2 MiB heap-snapshot budget via
  // QJS_CdpSetEmbedderHooks) before disconnecting; delayed Detach(B) must NOT clear successor D.
  function setSnapshotBudgetHooks(session, maxBytes) {
    // wasm32 layout of QJSCdpEmbedderHooks: struct_size(0), 4 fn ptrs(4..16), max_snapshot_native_bytes(20), allocator(24) => 28 bytes
    const hookSize = 28;
    const hooksPtr = inst.exports.calloc(1, hookSize);
    if (!hooksPtr) {
      throw new Error("calloc failed for QJSCdpEmbedderHooks");
    }
    const view = new DataView(inst.exports.memory.buffer);
    view.setUint32(hooksPtr, hookSize, true);
    view.setUint32(hooksPtr + 20, maxBytes, true);
    inst.exports.QJS_CdpSetEmbedderHooks(session, hooksPtr, 0);
    inst.exports.free(hooksPtr);
  }

  setSnapshotBudgetHooks(cdpB, 2 * 1024 * 1024);
  inst.exports.QJS_WasmCdpOnDisconnected(cdpB);

  const cdpD = inst.exports.QJS_WasmCdpAttach(ctx, 0);
  if (!cdpD || inst.exports.QJS_WasmCdpOnConnected(cdpD) !== 0) {
    throw new Error("Successor cdpD attach/connect failed after budget-overridden cdpB disconnect");
  }
  dispatch(cdpD, "Runtime.enable");
  dispatch(cdpD, "Profiler.enable");
  dispatch(cdpD, "Profiler.setSamplingInterval", { interval: 1000 });
  recordBusyWork(cdpD, "D-before-detach-budget-B");

  inst.exports.QJS_WasmCdpDetach(cdpB);
  const samplesDAfterBudgetDetach = recordBusyWork(cdpD, "D-after-detach-budget-B");

  // Sequence 4b: Even if a caller replaces embedder hooks AND disconnects via raw
  // QJS_CdpOnClientDisconnected (bypassing QJS_WasmCdpOnDisconnected so owns_interrupt_cb stays
  // stale), delayed QJS_WasmCdpDetach(D) must check actual Runtime callback ownership and preserve E.
  let samplesEAfterRawDisconnectDetach = 0;
  if (typeof inst.exports.QJS_CdpOnClientDisconnected === "function") {
    setSnapshotBudgetHooks(cdpD, 2 * 1024 * 1024);
    inst.exports.QJS_CdpOnClientDisconnected(cdpD);

    const cdpE = inst.exports.QJS_WasmCdpAttach(ctx, 0);
    if (!cdpE || inst.exports.QJS_WasmCdpOnConnected(cdpE) !== 0) {
      throw new Error("Successor cdpE attach/connect failed after raw CdpOnClientDisconnected");
    }
    dispatch(cdpE, "Runtime.enable");
    dispatch(cdpE, "Profiler.enable");
    dispatch(cdpE, "Profiler.setSamplingInterval", { interval: 1000 });
    recordBusyWork(cdpE, "E-before-detach-raw-D");

    inst.exports.QJS_WasmCdpDetach(cdpD);
    samplesEAfterRawDisconnectDetach = recordBusyWork(cdpE, "E-after-detach-raw-D");

    inst.exports.QJS_WasmCdpOnDisconnected(cdpE);
    inst.exports.QJS_WasmCdpDetach(cdpE);
  } else {
    inst.exports.QJS_WasmCdpOnDisconnected(cdpD);
    inst.exports.QJS_WasmCdpDetach(cdpD);
  }

  inst.exports.qjs_destroy();

  console.log(
    `WASI_CDP_SHIPPED_PASS exports=${presentExports.length} imports=${presentImports.length} eval=${val} samples_a=${samplesA} samples_b_pre=${samplesBBeforeDetachA} samples_b_handover=${samplesBAfterDetachA} samples_b_inflight=${samplesBInFlight} samples_b_next=${samplesBNext} samples_b_reconnect=${samplesBReconnect} samples_d_budget_handover=${samplesDAfterBudgetDetach} samples_e_raw_handover=${samplesEAfterRawDisconnectDetach}`,
  );
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
