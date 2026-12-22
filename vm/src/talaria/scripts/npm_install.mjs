#!/usr/bin/env node
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";

function parseArgs(argv) {
  const out = {};
  for (let i = 2; i < argv.length; i += 2) out[argv[i].replace(/^--/, "")] = argv[i + 1];
  return out;
}

const args = parseArgs(process.argv);
const vendorDir = path.resolve(args["vendor-dir"] || process.cwd());
const npmBin = args["npm"] || (process.platform === "win32" ? "npm.cmd" : "npm");
const stampPath = path.resolve(args["stamp"]);
const acornEntry = path.join(vendorDir, "node_modules/acorn/dist/acorn.mjs");

const env = {
  ...process.env,
  npm_config_user_agent:
    process.env.npm_config_user_agent ||
    "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)",
};

const hasLock = fs.existsSync(path.join(vendorDir, "package-lock.json"));
const subcmd = hasLock ? "ci" : "install";
const isWin = process.platform === "win32";
const cmdBin = isWin && npmBin.includes(" ") ? `"${npmBin}"` : npmBin;
const res = spawnSync(cmdBin, [subcmd, "--prefer-offline", "--no-audit", "--no-fund"], {
  cwd: vendorDir,
  env,
  stdio: "inherit",
  shell: isWin,
});

if (res.status !== 0 && !fs.existsSync(acornEntry)) {
  const candidates = ["/usr/share/nodejs/acorn", "/opt/homebrew/share/nodejs/acorn", "/usr/local/share/nodejs/acorn"];
  const sysAcorn = candidates.find((p) => fs.existsSync(path.join(p, "dist/acorn.mjs")));
  if (sysAcorn) {
    console.warn(`[Talaria npm] Offline fallback: copying ${sysAcorn}`);
    fs.mkdirSync(path.join(vendorDir, "node_modules"), { recursive: true });
    fs.cpSync(sysAcorn, path.join(vendorDir, "node_modules/acorn"), { recursive: true });
  } else {
    process.exit(res.status || 1);
  }
}

if (!fs.existsSync(acornEntry)) {
  console.error(`[Talaria npm] Missing ${acornEntry} after npm ${subcmd}`);
  process.exit(1);
}

fs.mkdirSync(path.dirname(stampPath), { recursive: true });
fs.writeFileSync(stampPath, `ok ${new Date().toISOString()}\n`, "utf8");
