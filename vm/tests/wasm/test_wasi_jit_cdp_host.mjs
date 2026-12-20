#!/usr/bin/env node
// Verifies WASM-JIT Layer 1 & Layer 2 x CDP Debugger coexistence on Node.js WASI.
import assert from "node:assert/strict";
import fs from "node:fs";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { WASI } from "node:wasi";
import { bindQuickJSWasmJit } from "../../src/wasm/wasi-jit-host.mjs";

const debugJitWasm = process.argv[2];
const reactorWasm = process.argv[3] || "";
if (!debugJitWasm) {
  console.error(
    "Usage: node test_wasi_jit_cdp_host.mjs <interpreter-test-wasm_jit_debug_cdp> [interpreter-test-wasi_cdp_reactor]",
  );
  process.exit(2);
}

function getWasiImports(wasi) {
  return typeof wasi.getImportObject === "function"
    ? wasi.getImportObject()
    : { wasi_snapshot_preview1: { ...wasi.wasiImport } };
}

async function runDebugJitLayer(wasmBytes, layer) {
  let stdout = "";
  let stderr = "";
  const dec = new TextDecoder();
  const mod = await WebAssembly.compile(wasmBytes);
  const wasi = new WASI({
    version: "preview1",
    args: ["interpreter-test-wasm_jit_debug_cdp"],
    env: {
      QJS_WASM_JIT: "1",
      QJS_WASM_JIT_LAYER: String(layer),
    },
    returnOnExit: true,
  });
  const baseImports = getWasiImports(wasi);
  const origWrite = baseImports.wasi_snapshot_preview1.fd_write;
  let inst = null;
  baseImports.wasi_snapshot_preview1.fd_write = (fd, iovsPtr, iovsLen, nwrittenPtr) => {
    if ((fd === 1 || fd === 2) && inst?.exports?.memory) {
      const dv = new DataView(inst.exports.memory.buffer);
      const u8 = new Uint8Array(inst.exports.memory.buffer);
      let total = 0;
      for (let i = 0; i < iovsLen; i++) {
        const ptr = dv.getUint32(iovsPtr + i * 8, true);
        const len = dv.getUint32(iovsPtr + i * 8 + 4, true);
        const chunk = dec.decode(u8.subarray(ptr, ptr + len), { stream: true });
        if (fd === 1) stdout += chunk;
        else stderr += chunk;
        total += len;
      }
      dv.setUint32(nwrittenPtr, total, true);
      return 0;
    }
    return origWrite(fd, iovsPtr, iovsLen, nwrittenPtr);
  };
  inst = await WebAssembly.instantiate(mod, baseImports);
  const tbl = inst.exports.__indirect_function_table;
  const baseTblLen = tbl.length;
  const jit = layer >= 2 ? bindQuickJSWasmJit(inst) : { bound: false };
  const rc = wasi.start(inst) ?? 0;
  if (rc !== 0) {
    console.error(`Layer ${layer} failed rc=${rc}\nstdout=${stdout}\nstderr=${stderr}`);
    process.exit(1);
  }
  process.stdout.write(stdout);
  assert.match(stdout, /WASM_JIT_DEBUG_CDP_PASS .*live_allocs=0 live_bytes=0/);
  if (layer >= 2) {
    assert.equal(jit.bound, true, "Expected bindQuickJSWasmJit bound on QJS_DEBUGGER=ON build");
    assert.ok(
      tbl.length - baseTblLen >= 5,
      `Expected >= 4 L2 modules compiled, table delta=${tbl.length - baseTblLen}`,
    );
    assert.match(stdout, /layer=2 /);
  } else {
    assert.match(stdout, /layer=1 /);
  }
}

async function verifyDualBridgeReactor(reactorPath) {
  const mod = await WebAssembly.compile(fs.readFileSync(reactorPath));
  const wasi = new WASI({ version: "preview1" });
  const msgs = [];
  let inst = null;
  const imports = {
    ...getWasiImports(wasi),
    env: {
      qjs_cdp_host_send(ptr, len) {
        const txt = Buffer.from(inst.exports.memory.buffer, ptr, len).toString("utf8");
        msgs.push(JSON.parse(txt));
      },
      qjs_cdp_host_pump() {
        return 0;
      },
    },
  };
  inst = await WebAssembly.instantiate(mod, imports);
  wasi.initialize(inst);

  const tbl = inst.exports.__indirect_function_table;
  const baseTblLen = tbl.length;
  const jit = bindQuickJSWasmJit(inst);
  assert.equal(jit.bound, true, "Dual-bridge reactor must expose WASM-JIT Layer 2 exports");
  assert.equal(inst.exports.test_init(), 0, "reactor test_init");

  function evalI32(code, fname = "dual.js") {
    const cb = Buffer.from(code, "utf8");
    const fb = Buffer.from(fname, "utf8");
    const cp = inst.exports.wasm_alloc(cb.length);
    const fp = inst.exports.wasm_alloc(fb.length);
    new Uint8Array(inst.exports.memory.buffer, cp, cb.length).set(cb);
    new Uint8Array(inst.exports.memory.buffer, fp, fb.length).set(fb);
    const v = inst.exports.test_eval_i32(cp, cb.length, fp, fb.length);
    inst.exports.wasm_free(cp);
    inst.exports.wasm_free(fp);
    return v;
  }

  function dispatch(id, method, params = {}) {
    const jb = Buffer.from(JSON.stringify({ id, method, params }), "utf8");
    const jp = inst.exports.wasm_alloc(jb.length);
    new Uint8Array(inst.exports.memory.buffer, jp, jb.length).set(jb);
    const rc = inst.exports.test_dispatch(jp, jb.length);
    inst.exports.wasm_free(jp);
    assert.ok(rc >= 0, `CDP dispatch ${method} failed`);
  }

  const res1 = evalI32(
    "function reactorHot(n){let s=0;for(let i=1;i<=n;i++)s=(s+i)|0;return s;}" +
      "let r=0;for(let k=0;k<40;k++)r=reactorHot(100);r;",
  );
  assert.equal(res1, 5050);
  assert.ok(tbl.length - baseTblLen >= 2, "Reactor compiled reactorHot into Layer-2 .wasm");

  dispatch(1, "HeapProfiler.enable");
  dispatch(2, "HeapProfiler.takeHeapSnapshot", { reportProgress: false });
  assert.ok(
    msgs.some((m) => m.method === "HeapProfiler.addHeapSnapshotChunk"),
    "Dual-bridge reactor emitted HeapSnapshot chunks",
  );
  inst.exports.test_destroy();

  const existingHost = fileURLToPath(new URL("./test_wasi_cdp_host.mjs", import.meta.url));
  const sub = spawnSync(process.execPath, [existingHost, reactorPath], { encoding: "utf8" });
  if (sub.status !== 0) {
    console.error(sub.stdout, sub.stderr);
    throw new Error(`test_wasi_cdp_host.mjs failed rc=${sub.status}`);
  }
}

async function main() {
  const bytes = fs.readFileSync(debugJitWasm);
  await runDebugJitLayer(bytes, 1);
  await runDebugJitLayer(bytes, 2);
  if (reactorWasm && fs.existsSync(reactorWasm)) {
    await verifyDualBridgeReactor(reactorWasm);
  }
  console.log("WASI_JIT_CDP_DUAL_BRIDGE_PASS l1=1 l2=1");
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
