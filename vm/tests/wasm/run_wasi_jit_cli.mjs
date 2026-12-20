#!/usr/bin/env node
// Universal Node.js WASI CLI runner with zero-import Layer-2 WASM-JIT host binding.
import fs from "node:fs";
import path from "node:path";
import { WASI } from "node:wasi";
import { bindQuickJSWasmJit } from "../../src/wasm/wasi-jit-host.mjs";

function parseCli(argv) {
  const preopens = {};
  let requireL2 = false;
  let idx = 2;
  while (idx < argv.length) {
    const a = argv[idx];
    if (a.startsWith("--dir=")) {
      const d = a.slice(6);
      preopens[d] = d;
      if (!preopens["."]) preopens["."] = d;
      idx++;
    } else if (a === "--dir" && idx + 1 < argv.length) {
      const d = argv[idx + 1];
      preopens[d] = d;
      if (!preopens["."]) preopens["."] = d;
      idx += 2;
    } else if (a === "--require-l2") {
      requireL2 = true;
      idx++;
    } else if (a === "--") {
      idx++;
      break;
    } else {
      break;
    }
  }
  if (idx >= argv.length) {
    console.error(
      "Usage: node run_wasi_jit_cli.mjs [--dir=<path>] [--require-l2] [--] <binary.wasm> [args...]",
    );
    process.exit(2);
  }
  const wasmPath = path.resolve(argv[idx]);
  const guestArgs = [wasmPath, ...argv.slice(idx + 1)];
  const cwd = process.cwd();
  if (!preopens[cwd]) preopens[cwd] = cwd;
  if (!preopens["."]) preopens["."] = cwd;
  return { wasmPath, guestArgs, preopens, requireL2 };
}

async function main() {
  const { wasmPath, guestArgs, preopens, requireL2 } = parseCli(process.argv);
  const bytes = fs.readFileSync(wasmPath);
  const mod = await WebAssembly.compile(bytes);

  const nonWasiImports = WebAssembly.Module.imports(mod).filter(
    (imp) => imp.module !== "wasi_snapshot_preview1",
  );
  if (nonWasiImports.length !== 0) {
    throw new Error(`Unexpected non-WASI imports: ${JSON.stringify(nonWasiImports)}`);
  }

  const wasi = new WASI({
    version: "preview1",
    args: guestArgs,
    env: process.env,
    preopens,
    returnOnExit: true,
  });
  const importObj =
    typeof wasi.getImportObject === "function"
      ? wasi.getImportObject()
      : { wasi_snapshot_preview1: wasi.wasiImport };
  const inst = await WebAssembly.instantiate(mod, importObj);
  const tbl = inst.exports.__indirect_function_table;
  const baseTblLen = tbl ? tbl.length : 0;
  const jit = bindQuickJSWasmJit(inst);
  if (requireL2 && !jit.bound) {
    throw new Error(`Expected WASM-JIT L2 bound on ${wasmPath}, got ${JSON.stringify(jit)}`);
  }
  const exitCode = wasi.start(inst) ?? 0;
  if (requireL2 && (!tbl || tbl.length - baseTblLen < 2)) {
    throw new Error(
      `Expected >= 1 Layer-2 .wasm compilation, table delta=${tbl ? tbl.length - baseTblLen : 0}`,
    );
  }
  process.exit(exitCode);
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
