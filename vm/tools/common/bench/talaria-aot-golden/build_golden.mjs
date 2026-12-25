#!/usr/bin/env node
/* Build standalone classic-script (-C) and ESM (-m) bundles for the Talaria AOT Golden Suite.
 *
 * Usage:
 *   node build_golden.mjs [--work-dir <dir>] [--npm-cache-dir <dir>] [--install]
 *                         [--hermetic-only] [--only <slug1,slug2>]
 */
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

import { GOLDEN_WORKLOADS, SHARED_PRELUDE } from "./workloads.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const VM_ROOT = path.resolve(HERE, "../../../..");
const REPO_ROOT = path.resolve(VM_ROOT, "..");
const MANIFEST = JSON.parse(fs.readFileSync(path.join(HERE, "manifest.json"), "utf8"));
const SHIM_PATH = path.resolve(HERE, "../realworld-npm100/shim.mjs");
const TALARIA_COMPILER = path.resolve(VM_ROOT, "src/talaria/src/compiler.mjs");

function parseArgs(argv) {
  const opts = {
    workDir: path.join(REPO_ROOT, "build", "talaria-aot-golden"),
    npmDir: null,
    install: false,
    hermeticOnly: false,
    only: null,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--work-dir" && argv[i + 1]) {
      opts.workDir = path.resolve(argv[++i]);
    } else if (a === "--npm-cache-dir" && argv[i + 1]) {
      opts.npmDir = path.resolve(argv[++i]);
    } else if (a === "--install") {
      opts.install = true;
    } else if (a === "--hermetic-only") {
      opts.hermeticOnly = true;
    } else if (a === "--only" && argv[i + 1]) {
      opts.only = new Set(
        argv[++i]
          .split(",")
          .map((s) => s.trim())
          .filter(Boolean),
      );
    }
  }
  return opts;
}

function findNodeModulesDir(opts) {
  const candidates = [
    opts.npmDir,
    opts.workDir,
    path.join(REPO_ROOT, "build", "realworld-npm100"),
    path.resolve(REPO_ROOT, "..", "realworld-npm100"),
    path.join(VM_ROOT, "src", "talaria"),
  ].filter(Boolean);
  for (const dir of candidates) {
    if (fs.existsSync(path.join(dir, "node_modules", "esbuild", "lib", "main.js"))) {
      return dir;
    }
  }
  return opts.workDir;
}

function ensurePackagesInstalled(targetDir) {
  fs.mkdirSync(targetDir, { recursive: true });
  const pkgJson = {
    name: "talaria-aot-golden-work",
    private: true,
    type: "module",
    dependencies: MANIFEST.packages,
  };
  fs.writeFileSync(path.join(targetDir, "package.json"), JSON.stringify(pkgJson, null, 2) + "\n");
  execFileSync("npm", ["install", "--no-audit", "--no-fund", "--legacy-peer-deps"], {
    cwd: targetDir,
    stdio: "inherit",
  });
}

function buildEntrySource(item, def) {
  const imp = def.importCode.replace("__TALARIA_COMPILER_ENTRY__", TALARIA_COMPILER);
  return `import { installWebShim } from ${JSON.stringify(SHIM_PATH)};
installWebShim();
const __now = typeof performance !== "undefined" && typeof performance.now === "function" ? () => performance.now() : () => Date.now();
const __tBoot0 = __now();
${imp}
${SHARED_PRELUDE}
${def.runCode}

const __cliArg =
  typeof scriptArgs !== "undefined" && scriptArgs.length > 1
    ? Number(scriptArgs[1])
    : typeof process !== "undefined" && process.argv && process.argv.length > 2
      ? Number(process.argv[2])
      : 0;
const __iters =
  Number.isFinite(__cliArg) && __cliArg > 0
    ? __cliArg | 0
    : typeof globalThis.__GOLDEN_ITERS === "number" && globalThis.__GOLDEN_ITERS > 0
      ? globalThis.__GOLDEN_ITERS | 0
      : ${item.steady_iters};

const __tRun0 = __now();
const __digest = runWorkload(__iters);
const __tEnd = __now();
const __line = \`GOLDEN_RESULT slug=${item.slug} iters=\${__iters} run_ms=\${(__tEnd - __tRun0).toFixed(3)} total_ms=\${(__tEnd - __tBoot0).toFixed(3)} digest=\${__digest}\`;
if (typeof print === "function") print(__line);
else console.log(__line);
`;
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  if (opts.install) {
    ensurePackagesInstalled(opts.workDir);
  }
  const modBase = findNodeModulesDir(opts);
  const esbuildMain = path.join(modBase, "node_modules", "esbuild", "lib", "main.js");
  if (!fs.existsSync(esbuildMain)) {
    throw new Error(
      `esbuild not found under ${modBase}/node_modules; pass --install or --npm-cache-dir`,
    );
  }
  const esbuildMod = await import(pathToFileURL(esbuildMain).href);
  const esbuild = esbuildMod.default || esbuildMod;

  const entriesDir = path.join(opts.workDir, "entries");
  const esmDir = path.join(opts.workDir, "dist_esm");
  const cjsDir = path.join(opts.workDir, "dist_cjs");
  fs.mkdirSync(entriesDir, { recursive: true });
  fs.mkdirSync(esmDir, { recursive: true });
  fs.mkdirSync(cjsDir, { recursive: true });

  const assertShimPath = path.join(entriesDir, "_assert_shim.cjs");
  fs.writeFileSync(
    assertShimPath,
    `function assert(cond, msg) { if (!cond) throw new Error(msg || "Assertion failed"); }
assert.ok = assert;
assert.strictEqual = function(a, b, m) { if (!Object.is(a, b)) throw new Error(m || "strictEqual"); };
module.exports = assert;
`,
    "utf8",
  );

  const nodePaths = [
    path.join(modBase, "node_modules"),
    path.join(VM_ROOT, "src", "talaria", "node_modules"),
  ].filter((p) => fs.existsSync(p));

  const commonBuildOpts = {
    bundle: true,
    platform: "browser",
    mainFields: ["module", "browser", "main"],
    conditions: ["browser", "import", "default"],
    target: ["es2022"],
    nodePaths,
    alias: {
      assert: assertShimPath,
      "node:assert": assertShimPath,
    },
    define: {
      "process.env.NODE_ENV": '"production"',
    },
    logLevel: "warning",
  };

  const built = [];
  for (const item of MANIFEST.workloads) {
    if (opts.only && !opts.only.has(item.slug)) continue;
    if (opts.hermeticOnly && !item.hermetic) continue;
    const def = GOLDEN_WORKLOADS[item.slug];
    if (!def) throw new Error(`Missing workload definition for ${item.slug}`);

    const entryFile = path.join(entriesDir, `${item.slug}.entry.mjs`);
    fs.writeFileSync(entryFile, buildEntrySource(item, def));

    const outEsm = path.join(esmDir, `${item.slug}.mjs`);
    const outCjs = path.join(cjsDir, `${item.slug}.js`);

    await esbuild.build({
      ...commonBuildOpts,
      entryPoints: [entryFile],
      outfile: outEsm,
      format: "esm",
    });

    await esbuild.build({
      ...commonBuildOpts,
      entryPoints: [entryFile],
      outfile: outCjs,
      format: "iife",
    });

    built.push({
      slug: item.slug,
      quadrant: item.quadrant,
      esmBytes: fs.statSync(outEsm).size,
      cjsBytes: fs.statSync(outCjs).size,
    });
  }

  fs.writeFileSync(
    path.join(opts.workDir, "build_receipt.json"),
    JSON.stringify({ builtAt: new Date().toISOString(), count: built.length, built }, null, 2) +
      "\n",
  );
  console.log(
    `[Talaria AOT Golden] Built ${built.length} workloads (ESM + Classic Script) in ${opts.workDir}`,
  );
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
