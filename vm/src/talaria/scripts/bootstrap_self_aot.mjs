#!/usr/bin/env node
import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

function parseArgs(argv) {
  const out = {};
  for (let i = 2; i < argv.length; i += 2) out[argv[i].replace(/^--/, "")] = argv[i + 1];
  return out;
}

const EXPECTED_ABI = {
  QJS_ABI_CONST_JS_CLASS_BYTECODE_FUNCTION: "13",
  QJS_ABI_OFF_JSArrayBuffer_immutable: "9",
  QJS_ABI_OFF_JSObject_class_id: "18",
  QJS_ABI_OFF_JSObject_prop: "32",
  QJS_ABI_OFF_JSObject_shape: "24",
  QJS_ABI_OFF_JSObject_u_array_buffer: "48",
  QJS_ABI_OFF_JSObject_u_array_count: "64",
  QJS_ABI_OFF_JSObject_u_array_u: "56",
  QJS_ABI_OFF_JSObject_u_array_u1: "48",
  QJS_ABI_OFF_JSObject_u_array_u_values: "56",
  QJS_ABI_OFF_JSObject_u_func_function_bytecode: "48",
  QJS_ABI_OFF_JSObject_u_func_var_refs: "56",
  QJS_ABI_OFF_JSObject_u_typed_array: "48",
  QJS_ABI_OFF_JSShape_hash_table: "56",
  QJS_ABI_OFF_JSShape_prop_count: "32",
  QJS_ABI_OFF_JSShape_prop_hash_mask: "24",
  QJS_ABI_OFF_JSShape_proto: "48",
  QJS_ABI_OFF_JSTypedArray_buffer: "24",
  QJS_ABI_OFF_JSVarRef_is_const: "18",
  QJS_ABI_OFF_JSVarRef_pvalue: "24",
};

function verifyAbiHeader(abiHeaderPath) {
  if (!abiHeaderPath || !fs.existsSync(abiHeaderPath)) return;
  const txt = fs.readFileSync(abiHeaderPath, "utf8");
  const found = new Map();
  for (const m of txt.matchAll(/^#define\s+(QJS_ABI_[A-Za-z0-9_]+)\s+(.+)$/gm)) {
    found.set(m[1], m[2].trim().replace(/^\((.+)\)$/, "$1").trim());
  }
  for (const [k, exp] of Object.entries(EXPECTED_ABI)) {
    if (!found.has(k)) continue;
    const act = found.get(k);
    if (act !== exp) {
      throw new Error(`[Talaria ABI Check] ${k} mismatch: expected ${exp}, got ${act} in ${abiHeaderPath}`);
    }
  }
  if (found.has("QJS_ABI_SIZE_JSString")) {
    const strSz = found.get("QJS_ABI_SIZE_JSString");
    if (strSz !== "24" && strSz !== "40") {
      throw new Error(`[Talaria ABI Check] Unexpected QJS_ABI_SIZE_JSString=${strSz} in ${abiHeaderPath}`);
    }
  }
}

function stripModuleSyntax(code) {
  return code
    .replace(/^\s*import\s+[^;]+;\s*$/gm, "")
    .replace(/^(\s*)export\s+(const|let|var|function|class)\b/gm, "$1$2");
}

function bundlePureJsTalaria(vendorDir) {
  const acornPath = path.join(vendorDir, "node_modules/acorn/dist/acorn.mjs");
  const irPath = path.join(vendorDir, "src/core/ir.mjs");
  const dfgPath = path.join(vendorDir, "src/core/dfg_passes.mjs");
  const tbcPath = path.join(vendorDir, "src/tbc_emit.mjs");
  const compPath = path.join(vendorDir, "src/compiler.mjs");

  let acornCode = fs.readFileSync(acornPath, "utf8");
  const expMatch = acornCode.match(/export\s*\{([^}]+)\}\s*;?\s*$/);
  if (!expMatch) throw new Error("Unexpected acorn.mjs export footer");
  const retProps = expMatch[1]
    .split(",")
    .map((s) => s.trim())
    .filter(Boolean)
    .map((item) => {
      const parts = item.split(/\s+as\s+/);
      return parts.length === 2 ? `${parts[1].trim()}: ${parts[0].trim()}` : parts[0].trim();
    })
    .join(", ");
  acornCode = acornCode.slice(0, expMatch.index);

  const irCode = stripModuleSyntax(fs.readFileSync(irPath, "utf8"));
  const dfgCode = stripModuleSyntax(fs.readFileSync(dfgPath, "utf8"));
  const tbcCode = stripModuleSyntax(fs.readFileSync(tbcPath, "utf8"));
  const compCode = stripModuleSyntax(fs.readFileSync(compPath, "utf8"));

  return [
    "/* Auto-bundled Pure-JS Talaria v7 + Acorn for QuickJS-Turbo Self-Hosted qjsc --aot */",
    "const acorn = (() => {",
    acornCode,
    `  return { ${retProps} };`,
    "})();",
    irCode,
    dfgCode,
    tbcCode,
    compCode,
    "",
  ].join("\n");
}

const args = parseArgs(process.argv);
const vendorDir = path.resolve(args["vendor-dir"]);
const abiHeader = args["abi-header"] ? path.resolve(args["abi-header"]) : "";
const outJs = path.resolve(args["out-js"]);
const outC = path.resolve(args["out-c"]);

verifyAbiHeader(abiHeader);
const rawBundle = bundlePureJsTalaria(vendorDir);

const { createTalariaSession } = await import(pathToFileURL(path.join(vendorDir, "src/compiler.mjs")).href);
const t0 = performance.now();
const session = createTalariaSession();
const selfTransformed = session.transformFile(rawBundle, "vm/src/talaria/self_bundle.mjs");
const kernelCount = session.getKernelCount();
const selfKernelsC = session.emitRegistryC("talaria_self_init", false);
const dt = (performance.now() - t0).toFixed(1);

fs.mkdirSync(path.dirname(outJs), { recursive: true });
fs.mkdirSync(path.dirname(outC), { recursive: true });
fs.writeFileSync(outJs, selfTransformed || rawBundle, "utf8");
fs.writeFileSync(outC, selfKernelsC, "utf8");

console.log(
  `[Talaria Self-Bootstrap] Compiled vm/src/talaria (${rawBundle.length} bytes) -> ${kernelCount} Zero-Frame self-hosted C kernels in ${dt} ms`
);
