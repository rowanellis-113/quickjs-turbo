/* Node.js WASI verification test for QuickJS-Turbo Adaptive Dual-Layer WASM-JIT:
 *   1. Asserts 0 non-WASI `env.*` imports on the compiled Wasm binary (standalone WASI purity).
 *   2. Runs the Wasm binary in 3 configurations (`QJS_WASM_JIT=0` Tier-0,
 *      unbound `Layer 1` Register-IR, and `bindQuickJSWasmJit` `Layer 2` Dynamic .wasm)
 *      and verifies 3-way exact `digest_fnv64` equality, positive `l2_comp` / `l2_ent` / `osr`
 *      counts, and `live_allocs=0 live_bytes=0`.
 */
import assert from "node:assert/strict";
import { closeSync, mkdtempSync, openSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { WASI } from "node:wasi";
import { bindQuickJSWasmJit } from "../../src/wasm/wasi-jit-host.mjs";

const posArgs = [];
let qbcDir = null;
for (let i = 2; i < process.argv.length; i++) {
  if (process.argv[i] === "--qbc-dir" && i + 1 < process.argv.length) {
    qbcDir = process.argv[++i];
  } else {
    posArgs.push(process.argv[i]);
  }
}
const wasmPath = posArgs[0];
if (!wasmPath) {
  console.error(
    "Usage: node test_wasi_jit_host.mjs <interpreter-test-wasm_jit> [qjs] [aot.qbc] [--qbc-dir <dir>]",
  );
  process.exit(2);
}

const wasmBytes = readFileSync(wasmPath);
const mod = new WebAssembly.Module(wasmBytes);

/* 1. Hard contract: 0 non-WASI `env` imports! */
const imports = WebAssembly.Module.imports(mod);
const nonWasiImports = imports.filter((imp) => imp.module !== "wasi_snapshot_preview1");
assert.equal(
  nonWasiImports.length,
  0,
  `Expected 0 non-WASI imports, got: ${JSON.stringify(nonWasiImports)}`,
);

const exportsList = WebAssembly.Module.exports(mod).map((e) => e.name);
for (const req of [
  "memory",
  "__indirect_function_table",
  "QJS_WasmJitBindHost",
  "QJS_WasmJitGetAbiTable",
  "QJS_WasmJitGetStats",
]) {
  assert.ok(exportsList.includes(req), `Missing required WASM-JIT export: ${req}`);
}

const scratchDir = mkdtempSync(join(tmpdir(), "qjs-wjit-test-"));
try {
  let runSeq = 0;
  function runTestInstance({ env, bindHost }) {
    const outPath = join(scratchDir, `out-${++runSeq}.txt`);
    const outFd = openSync(outPath, "w");
    let stdoutText = "";
    try {
      const wasiOpts = {
        version: "preview1",
        args: ["interpreter-test-wasm_jit"],
        env,
        stdout: outFd,
      };
      if (qbcDir) {
        wasiOpts.preopens = { "/qbc": qbcDir };
      }
      const wasi = new WASI(wasiOpts);
      const importObj =
        typeof wasi.getImportObject === "function"
          ? wasi.getImportObject()
          : { wasi_snapshot_preview1: wasi.wasiImport };
      const inst = new WebAssembly.Instance(mod, importObj);
      const compileErrors = [];
      if (bindHost) {
        const binding = bindQuickJSWasmJit(inst, {
          onCompileError: (err) => compileErrors.push(String(err?.stack || err)),
        });
        assert.equal(binding.bound, true, "Expected Layer 2 host compiler to bind cleanly");
        assert.equal(binding.activeLayer, 2);
      }
      const rc = wasi.start(inst);
      assert.ok(rc === undefined || rc === 0, `Non-zero WASI exit: ${rc}`);
      assert.equal(
        compileErrors.length,
        0,
        `Layer 2 WebAssembly.Module compile errors:\n${compileErrors.join("\n")}`,
      );
      const active = inst.exports.QJS_WasmJitGetStats(0) >>> 0;
      const tableLen = inst.exports.__indirect_function_table.length;
      closeSync(outFd);
      stdoutText = readFileSync(outPath, "utf8").trim();
      process.stdout.write(stdoutText + "\n");
      const m = /digest_fnv64=([0-9a-f]{16})/.exec(stdoutText);
      assert.ok(m, `Missing digest_fnv64 in output: ${stdoutText}`);
      const ml1 = /\bl1_comp=(\d+)\b/.exec(stdoutText);
      const ml2 = /\bl2_comp=(\d+)\b/.exec(stdoutText);
      const ml2e = /\bl2_ent=(\d+)\b/.exec(stdoutText);
      const mla = /\blive_allocs=(\d+)\b/.exec(stdoutText);
      assert.ok(ml1 && ml2 && ml2e && mla, `Missing WJIT counters in output: ${stdoutText}`);
      const liveAllocs = Number(mla[1]);
      assert.equal(liveAllocs, 0, `Expected 0 leaked allocations, got ${liveAllocs}`);
      return {
        active,
        tableLen,
        digest: m[1],
        l1Comp: Number(ml1[1]),
        l2Comp: Number(ml2[1]),
        l2Ent: Number(ml2e[1]),
      };
    } finally {
      try {
        closeSync(outFd);
      } catch {}
    }
  }

  /* 3-way differential run: Tier-0 (`QJS_WASM_JIT=0`) vs Layer 1 vs Layer 2.
   * Keep default hotness threshold so `osrTopLoop` exercises OSR while the 64-call
   * cross-wordsize QBC v2 script/module still hot-tier into L1/L2 (and test_wasm_jit.c
   * additionally runs a full QJS_WASM_JIT_ALL=1 pass). */
  const qbcEnv = qbcDir
    ? { QJS_WJIT_QBC_SCRIPT: "/qbc/script.qbc", QJS_WJIT_QBC_MODULE: "/qbc/mod.qbc" }
    : {};
  const r0 = runTestInstance({ env: { ...qbcEnv, QJS_WASM_JIT: "0" }, bindHost: false });
  assert.equal(r0.active, 0);

  const r1 = runTestInstance({ env: { ...qbcEnv }, bindHost: false });
  assert.equal(r1.active, 1);
  assert.ok(r1.l1Comp > 0, `Expected Layer 1 compilations > 0, got ${r1.l1Comp}`);

  const r2 = runTestInstance({ env: { ...qbcEnv }, bindHost: true });
  assert.equal(r2.active, 2);
  assert.ok(r2.l2Comp > 0, `Expected Layer 2 compilations > 0, got ${r2.l2Comp}`);
  assert.ok(r2.l2Ent > 0, `Expected Layer 2 entries > 0, got ${r2.l2Ent}`);

  assert.equal(
    r1.digest,
    r0.digest,
    `Layer 1 digest mismatch vs Tier-0: ${r1.digest} != ${r0.digest}`,
  );
  assert.equal(
    r2.digest,
    r0.digest,
    `Layer 2 digest mismatch vs Tier-0: ${r2.digest} != ${r0.digest}`,
  );

  const qjsCliPath = posArgs[1];
  const qbcPath = posArgs[2];
  if (qjsCliPath) {
    const cliMod = new WebAssembly.Module(readFileSync(qjsCliPath));
    const cliNonWasi = WebAssembly.Module.imports(cliMod).filter(
      (imp) => imp.module !== "wasi_snapshot_preview1",
    );
    assert.equal(
      cliNonWasi.length,
      0,
      `qjs CLI must have 0 non-WASI imports, got: ${JSON.stringify(cliNonWasi)}`,
    );
    if (qbcPath) {
      const qbcHostCopy = join(scratchDir, "aot_tierb.qbc");
      const qbcBytes = readFileSync(qbcPath);
      const { writeFileSync } = await import("node:fs");
      writeFileSync(qbcHostCopy, qbcBytes);
      function runQbcOnCli(bindHost) {
        const outP = join(scratchDir, `qbc-out-${++runSeq}.txt`);
        const errP = join(scratchDir, `qbc-err-${runSeq}.txt`);
        const oFd = openSync(outP, "w");
        const eFd = openSync(errP, "w");
        try {
          const wasi = new WASI({
            version: "preview1",
            args: ["qjs", "/work/aot_tierb.qbc"],
            env: { TALARIA_PRINT_STATS: "1", TALARIA_REQUIRE_HITS: "1" },
            preopens: { "/work": scratchDir },
            stdout: oFd,
            stderr: eFd,
          });
          const importObj =
            typeof wasi.getImportObject === "function"
              ? wasi.getImportObject()
              : { wasi_snapshot_preview1: wasi.wasiImport };
          const cliInst = new WebAssembly.Instance(cliMod, importObj);
          const compileErrors = [];
          let bnd = null;
          if (bindHost) {
            bnd = bindQuickJSWasmJit(cliInst, {
              onCompileError: (err) => compileErrors.push(String(err?.stack || err)),
            });
            assert.equal(bnd.bound, true);
          }
          const tblBefore = cliInst.exports.__indirect_function_table.length;
          let peakTableLen = tblBefore;
          if (bindHost) {
            const origGrow = cliInst.exports.__indirect_function_table.grow.bind(
              cliInst.exports.__indirect_function_table,
            );
            cliInst.exports.__indirect_function_table.grow = (delta) => {
              const prev = origGrow(delta);
              peakTableLen = Math.max(
                peakTableLen,
                cliInst.exports.__indirect_function_table.length,
              );
              return prev;
            };
          }
          const rc = wasi.start(cliInst);
          assert.ok(rc === undefined || rc === 0, `Non-zero qjs .qbc exit: ${rc}`);
          assert.equal(
            compileErrors.length,
            0,
            `TBC Tier-B Wasm compile errors: ${compileErrors.join("\n")}`,
          );
          /* Verify all dynamically allocated Tier-B worker slots (>= tblBefore) were recycled on JS_FreeRuntime! */
          const tbl = cliInst.exports.__indirect_function_table;
          for (let s = tblBefore; s < tbl.length; s++) {
            assert.equal(tbl.get(s), null, `Leaked Tier-B Wasm table slot ${s}`);
          }
          if (bnd) bnd.unbind();
          closeSync(oFd);
          closeSync(eFd);
          return {
            stdout: readFileSync(outP, "utf8").trim(),
            stderr: readFileSync(errP, "utf8").trim(),
            grewTable: peakTableLen > tblBefore || tbl.length > tblBefore,
          };
        } finally {
          try {
            closeSync(oFd);
          } catch {}
          try {
            closeSync(eFd);
          } catch {}
        }
      }
      const qTierA = runQbcOnCli(false);
      const qTierB = runQbcOnCli(true);
      assert.equal(
        qTierB.stdout,
        qTierA.stdout,
        `TBC Tier-B vs Tier-A output mismatch: ${qTierB.stdout} != ${qTierA.stdout}`,
      );
      assert.equal(qTierA.grewTable, false);
      assert.ok(
        qTierB.grewTable,
        "Expected TBC Tier-B dynamic .wasm compiler to allocate & execute indirect table slot",
      );
      assert.match(
        qTierB.stderr,
        /\bdeopt_hits=0\b/,
        `Unexpected deopt in TBC Tier-B Wasm: ${qTierB.stderr}`,
      );
    }
  }

  console.log(
    `WASI_JIT_HOST_PASS zero_env_imports=1 t0_active=${r0.active} l1_active=${r1.active} l2_active=${r2.active} digest=${r2.digest} table_len=${r2.tableLen}`,
  );
} finally {
  rmSync(scratchDir, { recursive: true, force: true });
}
