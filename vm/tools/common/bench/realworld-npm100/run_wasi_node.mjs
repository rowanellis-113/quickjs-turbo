import { readFileSync } from "node:fs";
import { WASI } from "node:wasi";

const [, , wasmPath, distDir, bundleName] = process.argv;
if (!wasmPath || !distDir || !bundleName) {
  console.error("Usage: node run_wasi_node.mjs <qjs.wasm> <distDir> <bundleName>");
  process.exit(2);
}

const wasi = new WASI({
  version: "preview1",
  args: ["qjs", "-m", `/dist/${bundleName}`],
  env: {},
  preopens: { "/dist": distDir },
});

const mod = await WebAssembly.compile(readFileSync(wasmPath));
const inst = await WebAssembly.instantiate(mod, wasi.getImportObject());
const rc = wasi.start(inst);
if (typeof rc === "number" && rc !== 0) process.exit(rc);
