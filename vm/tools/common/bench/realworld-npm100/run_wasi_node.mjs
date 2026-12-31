import { readFileSync } from "node:fs";
import { WASI } from "node:wasi";
import { bindQuickJSWasmJit } from "../../../../src/wasm/wasi-jit-host.mjs";

const [, , wasmPath, distDir, bundleName] = process.argv;
if (!wasmPath || !distDir || !bundleName) {
  console.error("Usage: node run_wasi_node.mjs <qjs.wasm> <distDir> <bundleName>");
  process.exit(2);
}

const forwardedEnv = {};
for (const key of [
  "QJS_WASM_JIT",
  "QJS_WASM_JIT_LAYER",
  "QJS_WASM_JIT_HOT",
  "QJS_WASM_JIT_ALL",
  "QJS_DISABLE_INTERP_FRAME",
]) {
  if (process.env[key] !== undefined) forwardedEnv[key] = process.env[key];
}

const wasi = new WASI({
  version: "preview1",
  args: ["qjs", "-m", `/dist/${bundleName}`],
  env: forwardedEnv,
  preopens: { "/dist": distDir },
});

const mod = await WebAssembly.compile(readFileSync(wasmPath));
const importObj =
  typeof wasi.getImportObject === "function"
    ? wasi.getImportObject()
    : { wasi_snapshot_preview1: wasi.wasiImport };
const inst = await WebAssembly.instantiate(mod, importObj);
if (process.env.QJS_WASM_JIT !== "0" && process.env.QJS_WASM_JIT_LAYER !== "1") {
  bindQuickJSWasmJit(inst);
}
const rc = wasi.start(inst);
if (typeof rc === "number" && rc !== 0) process.exit(rc);
