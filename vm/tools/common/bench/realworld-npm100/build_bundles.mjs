#!/usr/bin/env node
/* Bundle all 100 real-world npm workloads into standalone ESM files via esbuild.
 *
 * Usage:
 *   node build_bundles.mjs [--work-dir <dir>] [--install] [--only <slug1,slug2>]
 *
 * Default work-dir: <repo-root>/build/realworld-npm100 (gitignored, keeps vm/ clean).
 */
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = path.resolve(HERE, "../../../../..");
const MANIFEST = JSON.parse(fs.readFileSync(path.join(HERE, "manifest.json"), "utf8"));

function parseArgs(argv) {
  const opts = {
    workDir: path.join(REPO_ROOT, "build", "realworld-npm100"),
    install: false,
    only: null,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--work-dir" && argv[i + 1]) {
      opts.workDir = path.resolve(argv[++i]);
    } else if (a === "--install") {
      opts.install = true;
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

function buildEntrySource(pkg, def, shimImportPath) {
  const bodySrc = def.body.toString();
  const isAsync = Boolean(def.async);
  const defaultIters = def.iters || 20;
  return `import { installWebShim, fnv1aHex, makePrng } from ${JSON.stringify(shimImportPath)};
installWebShim();
const __tLoad0 = performance.now();
${def.importCode}
const __tLoad1 = performance.now();

// Shared fixtures referenced by workload bodies
const SAMPLE_CSS = Array.from(
  { length: 24 },
  (_, i) =>
    \`.card-\${i} > .title[data-state="active"]:hover { color: rgb(\${(i * 11) % 255}, \${(i * 29) % 255}, 180); margin: \${i}px \${i + 4}px; display: flex; gap: 0.75rem; }\\n@media (min-width: \${480 + i * 20}px) { .card-\${i} { grid-template-columns: repeat(3, minmax(0, 1fr)); } }\`,
).join("\\n");
const SAMPLE_JS = Array.from(
  { length: 16 },
  (_, i) =>
    \`export class Service_\${i} { #count = \${i}; compute(items, factor = \${i + 1}) { let acc = 0; for (const item of items) { acc += (item?.value ?? 0) * factor + this.#count; } return { id: "svc_\${i}", acc, ok: acc >= 0 }; } }\`,
).join("\\n");
const SAMPLE_JSX = \`export function App({ items }) { return <main className="grid">{items.map((x, i) => <article key={i} data-id={x.id}><h2>{x.name}</h2><p>{x.score * 2}</p></article>)}</main>; }\\n\`;
const SAMPLE_HTML = \`<!doctype html><html lang="en"><head><meta charset="utf-8"><title>Demo</title></head><body><main id="app">\${Array.from(
  { length: 30 },
  (_, i) =>
    \`<section class="item" data-idx="\${i}"><h3>Item &amp; #\${i}</h3><p>Price: <strong>$\${(i + 1) * 3}.99</strong> &mdash; <a href="/p/\${i}?ref=nav">View</a></p></section>\`,
).join("")}</main></body></html>\`;
const SAMPLE_MD = Array.from(
  { length: 12 },
  (_, i) =>
    \`# Section \${i}\\n\\nParagraph with **bold**, *italic*, \\\`inline_\${i}()\\\`, and [link](https://example.com/\${i}).\\n\\n- item \${i}.1\\n- item \${i}.2\\n\\n| Col A | Col B |\\n| --- | ---: |\\n| alpha_\${i} | \${i * 10} |\\n\\n\\\`\\\`\\\`js\\nconst x\${i} = \${i} * 2;\\n\\\`\\\`\\\`\\n\`,
).join("\\n");
const SAMPLE_USERS = Array.from({ length: 60 }, (_, i) => ({
  id: i + 1,
  name: \`User_\${i}\`,
  email: \`user\${i}@example.com\`,
  age: 18 + (i % 50),
  active: i % 3 !== 0,
  tags: [\`role-\${i % 4}\`, \`team-\${i % 7}\`],
  score: (i * 17) % 100,
}));
const SAMPLE_YAML = \`apiVersion: apps/v1\\nkind: Deployment\\nmetadata:\\n  name: quickjs-turbo\\n  labels:\\n    app: turbo\\n    tier: runtime\\nspec:\\n  replicas: 4\\n  items:\\n\${Array.from(
  { length: 24 },
  (_, i) => \`    - id: \${i}\\n      name: worker-\${i}\\n      enabled: \${i % 2 === 0}\\n      ratio: \${(i + 1) * 0.25}\\n      tags: [alpha, beta-\${i}]\`,
).join("\\n")}\\n\`;
const SAMPLE_JSON5 = \`{\\n  // config file\\n  app: 'quickjs-turbo',\\n  version: 0x11,\\n  /* items list */\\n  items: [\${Array.from({ length: 40 }, (_, i) => \`{ id: \${i}, name: 'k_\${i}', ok: \${i % 2 === 0}, }\`).join(",")}],\\n}\\n\`;
const SAMPLE_INI = Array.from(
  { length: 30 },
  (_, i) => \`[section_\${i}]\\nhost = 10.0.0.\${i}\\nport = \${8000 + i}\\nenabled = \${i % 2 === 0}\\nlabel = worker_\${i}\\n\`,
).join("\\n");
const SAMPLE_XML = \`<catalog>\${Array.from(
  { length: 40 },
  (_, i) => \`<book id="bk\${i}"><author>Author \${i}</author><title>Book &amp; #\${i}</title><price>\${(10 + i * 0.5).toFixed(2)}</price></book>\`,
).join("")}</catalog>\`;
const SAMPLE_TOML = \`title = "quickjs-turbo"\\n\\n\${Array.from(
  { length: 24 },
  (_, i) => \`[[workers]]\\nid = \${i}\\nname = "w-\${i}"\\nactive = \${i % 2 === 0}\\ncreated = 2026-12-07T08:00:\${String(i % 60).padStart(2, "0")}Z\\nports = [\${8000 + i}, \${9000 + i}]\\n\`,
).join("\\n")}\`;
const SAMPLE_CSV = \`id,name,region,amount,active\\n\${Array.from(
  { length: 200 },
  (_, i) => \`\${i},"Item, #\${i}",region-\${i % 5},\${(i * 1.37).toFixed(2)},\${i % 2 === 0}\`,
).join("\\n")}\`;
const SAMPLE_BYTES = (() => {
  const s = JSON.stringify(
    Array.from({ length: 80 }, (_, i) => ({
      id: i,
      title: \`QuickJS-Turbo item #\${i}\`,
      tags: ["vm", "jitless", \`tag-\${i % 7}\`],
      score: i * 1.25,
    })),
  );
  const b = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i) & 0xff;
  return b;
})();
const SAMPLE_OBJ = {
  service: "quickjs-turbo",
  version: 10,
  flags: [true, false, true],
  metrics: { v8: 2374.4, micro56: 35.99, js17: 128.66 },
  items: Array.from({ length: 40 }, (_, i) => ({
    id: i,
    name: \`node-\${i}\`,
    values: [i, i * 2, i * 3],
  })),
};
const PATHS = Array.from(
  { length: 120 },
  (_, i) => \`packages/pkg-\${i % 8}/src/\${i % 2 === 0 ? "components" : "utils"}/file_\${i}.\${i % 3 === 0 ? "ts" : "js"}\`,
);
const DOCS = Array.from({ length: 120 }, (_, i) => ({
  id: i + 1,
  title: \`QuickJS Turbo Engine Module \${i} \${i % 4 === 0 ? "WebAssembly" : "Native"}\`,
  body: \`Fast interpreter dispatch property inline cache hybrid gc benchmark case \${i} region \${i % 7}\`,
}));

const __runBody = ${bodySrc};
const __emit = (line) => {
  if (typeof globalThis.print === "function") globalThis.print(line);
  else console.log(line);
};

async function __main() {
  const iters = ${defaultIters};
  // Warmup run (1/4 scale, at least 1)
  const warmIters = Math.max(1, Math.floor(iters / 4));
  ${isAsync ? "await __runBody(warmIters);" : "__runBody(warmIters);"}
  const t0 = performance.now();
  const digest = ${isAsync ? "await __runBody(iters);" : "__runBody(iters);"}
  const t1 = performance.now();
  __emit(
    "RW_RESULT " +
      JSON.stringify({
        pkg: ${JSON.stringify(pkg.name)},
        slug: ${JSON.stringify(pkg.slug)},
        category: ${JSON.stringify(pkg.category)},
        digest: String(digest),
        load_ms: Number((__tLoad1 - __tLoad0).toFixed(3)),
        body_ms: Number((t1 - t0).toFixed(3)),
        iters,
      }),
  );
}

__main().catch((err) => {
  const msg = err && err.stack ? err.stack : String(err);
  if (typeof globalThis.print === "function") globalThis.print("RW_ERROR " + msg);
  else console.error("RW_ERROR " + msg);
  throw err;
});
`;
}

function runNpmInstall(cwd) {
  const args = ["install", "--no-audit", "--no-fund", "--legacy-peer-deps"];
  if (process.platform === "win32") {
    const npmCli = path.join(
      path.dirname(process.execPath),
      "node_modules",
      "npm",
      "bin",
      "npm-cli.js",
    );
    if (fs.existsSync(npmCli)) {
      execFileSync(process.execPath, [npmCli, ...args], { cwd, stdio: "inherit" });
      return;
    }
    execFileSync(process.env.ComSpec || "cmd.exe", ["/d", "/c", "npm.cmd", ...args], {
      cwd,
      stdio: "inherit",
    });
    return;
  }
  execFileSync("npm", args, { cwd, stdio: "inherit" });
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  fs.mkdirSync(opts.workDir, { recursive: true });
  const entryDir = path.join(opts.workDir, "entries");
  const distDir = path.join(opts.workDir, "dist");
  fs.mkdirSync(entryDir, { recursive: true });
  fs.mkdirSync(distDir, { recursive: true });

  const packages = MANIFEST.packages.filter((p) => !opts.only || opts.only.has(p.slug));
  if (opts.install || !fs.existsSync(path.join(opts.workDir, "node_modules", "esbuild"))) {
    const deps = {};
    for (const p of packages) {
      deps[p.name] = p.version;
    }
    deps.esbuild = "^0.25.0";
    fs.writeFileSync(
      path.join(opts.workDir, "package.json"),
      JSON.stringify(
        { name: "qjs-realworld-npm100", private: true, type: "module", dependencies: deps },
        null,
        2,
      ) + "\n",
      "utf8",
    );
    runNpmInstall(opts.workDir);
  }

  const esbuildMod = await import(
    pathToFileURL(path.join(opts.workDir, "node_modules", "esbuild", "lib", "main.js")).href
  );
  const esbuild = esbuildMod.default || esbuildMod;

  const { PART1 } = await import(
    pathToFileURL(path.join(HERE, "workloads", "part1_parsers_schema.mjs")).href
  );
  const { PART2 } = await import(
    pathToFileURL(path.join(HERE, "workloads", "part2_formats_date_crypto.mjs")).href
  );
  const { PART3 } = await import(
    pathToFileURL(path.join(HERE, "workloads", "part3_binary_state_web.mjs")).href
  );
  const { PART4 } = await import(
    pathToFileURL(path.join(HERE, "workloads", "part4_strings_math_util.mjs")).href
  );
  const allWorkloads = { ...PART1, ...PART2, ...PART3, ...PART4 };

  const shimPath = path.join(HERE, "shim.mjs");
  const assertShimPath = path.join(entryDir, "_assert_shim.cjs");
  fs.writeFileSync(
    assertShimPath,
    `function assert(cond, msg) { if (!cond) throw new Error(msg || "Assertion failed"); }
assert.ok = assert;
assert.strictEqual = function(a, b, m) { if (!Object.is(a, b)) throw new Error(m || "strictEqual"); };
module.exports = assert;
`,
    "utf8",
  );
  let built = 0;
  const failures = [];

  for (const pkg of packages) {
    const def = allWorkloads[pkg.slug];
    if (!def) {
      failures.push({ pkg: pkg.name, err: `Missing workload definition for slug ${pkg.slug}` });
      continue;
    }
    const entryFile = path.join(entryDir, `${pkg.slug}.mjs`);
    const outFile = path.join(distDir, `${pkg.slug}.mjs`);
    fs.writeFileSync(entryFile, buildEntrySource(pkg, def, shimPath), "utf8");
    try {
      const isMicromark = pkg.slug === "micromark";
      await esbuild.build({
        entryPoints: [entryFile],
        outfile: outFile,
        bundle: true,
        format: "esm",
        platform: isMicromark ? "neutral" : "browser",
        target: ["es2022"],
        mainFields: isMicromark ? ["module", "main"] : ["module", "browser", "main"],
        conditions: isMicromark
          ? ["workerd", "import", "default"]
          : ["browser", "import", "default"],
        alias: {
          assert: assertShimPath,
          "node:assert": assertShimPath,
        },
        define: {
          "process.env.NODE_ENV": '"production"',
        },
        logLevel: "silent",
      });
      built++;
    } catch (err) {
      failures.push({ pkg: pkg.name, err: String(err.message || err).slice(0, 300) });
    }
  }

  console.log(`BUNDLED ${built}/${packages.length} packages into ${distDir}`);
  if (failures.length > 0) {
    for (const f of failures) {
      console.error(`BUNDLE_FAIL ${f.pkg}: ${f.err}`);
    }
    process.exit(1);
  }
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
