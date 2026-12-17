#!/usr/bin/env python3
"""Run real upstream repository unit tests for curated Tier-1 Pure JS/TS libraries on QuickJS-Turbo vs Node.

Clones shallow upstream test suites into <work-dir>/upstream-tests/, bundles them with
esbuild + a tiny pure-JS assert/test shim, and executes them identically on both Node.js
(golden oracle) and QuickJS-Turbo (requiring passed > 0 and exact pass-count parity).
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[4]

# Curated Tier-1 pure-JS libraries with real upstream test suites
TIER1_UPSTREAM = [
    {
        "name": "decimal.js",
        "repo": "https://github.com/MikeMcl/decimal.js.git",
        "entry_globs": [
            "test/modules/abs.js",
            "test/modules/add.js",
            "test/modules/div.js",
            "test/modules/mul.js",
            "test/modules/sqrt.js",
            "test/modules/pow.js",
            "test/modules/toFixed.js",
            "test/modules/trigonometric.js",
        ],
        "mode": "mikemcl_iife",
        "global_var": "T",
    },
    {
        "name": "bignumber.js",
        "repo": "https://github.com/MikeMcl/bignumber.js.git",
        "entry_globs": [
            "test/methods/dividedBy.js",
            "test/methods/multipliedBy.js",
            "test/methods/plus.js",
            "test/methods/squareRoot.js",
            "test/methods/toFormat.js",
        ],
        "mode": "mikemcl_iife",
        "global_var": "Test",
    },
    {
        "name": "ms",
        "repo": "https://github.com/vercel/ms.git",
        "entry_globs": ["src/index.test.ts"],
        "mode": "esm_runner",
    },
    {
        "name": "smol-toml",
        "repo": "https://github.com/squirrelchat/smol-toml.git",
        "entry_globs": ["test/parse.test.ts", "test/stringify.test.ts"],
        "mode": "esm_runner",
    },
    {
        "name": "big.js",
        "repo": "https://github.com/MikeMcl/big.js.git",
        "entry_globs": [
            "test/methods/abs.js",
            "test/methods/cmp.js",
            "test/methods/div.js",
            "test/methods/minus.js",
            "test/methods/mod.js",
            "test/methods/neg.js",
            "test/methods/plus.js",
            "test/methods/pow.js",
        ],
        "mode": "mikemcl_iife",
        "global_var": "test",
    },
    {
        "name": "clsx",
        "repo": "https://github.com/lukeed/clsx.git",
        "entry_globs": ["test/index.js", "test/lite.js", "test/classnames.js"],
        "mode": "esm_runner",
    },
    {
        "name": "dequal",
        "repo": "https://github.com/lukeed/dequal.git",
        "entry_globs": ["test/lite.js"],
        "mode": "esm_runner",
    },
    {
        "name": "picomatch",
        "repo": "https://github.com/micromatch/picomatch.git",
        "entry_globs": ["test/brackets.js", "test/stars.js", "test/wildmat.js", "test/parens.js"],
        "mode": "esm_runner",
    },
    {
        "name": "colord",
        "repo": "https://github.com/omgovich/colord.git",
        "entry_globs": ["tests/colord.test.ts"],
        "mode": "esm_runner",
    },
]

TEST_SHIM_JS = r"""
import { installWebShim } from "__SHIM_PATH__";
installWebShim();
if (globalThis.process && !globalThis.process.stdout) {
  globalThis.process.stdout = { write() {} };
}

function deepEq(a, b) {
  if (Object.is(a, b)) return true;
  if (a == null || b == null || typeof a !== "object" || typeof b !== "object") return false;
  if (a instanceof Date && b instanceof Date) return a.getTime() === b.getTime();
  if (a instanceof RegExp && b instanceof RegExp) return a.source === b.source && a.flags === b.flags;
  if (ArrayBuffer.isView(a) && ArrayBuffer.isView(b)) {
    if (a.byteLength !== b.byteLength) return false;
    const ua = new Uint8Array(a.buffer, a.byteOffset, a.byteLength);
    const ub = new Uint8Array(b.buffer, b.byteOffset, b.byteLength);
    for (let i = 0; i < ua.length; i++) if (ua[i] !== ub[i]) return false;
    return true;
  }
  if (Array.isArray(a) !== Array.isArray(b)) return false;
  if (Array.isArray(a)) {
    if (a.length !== b.length) return false;
    for (let i = 0; i < a.length; i++) if (!deepEq(a[i], b[i])) return false;
    return true;
  }
  if (a instanceof Map && b instanceof Map) {
    if (a.size !== b.size) return false;
    for (const [k, v] of a) if (!b.has(k) || !deepEq(v, b.get(k))) return false;
    return true;
  }
  if (a instanceof Set && b instanceof Set) {
    if (a.size !== b.size) return false;
    for (const v of a) if (!b.has(v)) return false;
    return true;
  }
  const ka = Object.keys(a);
  const kb = Object.keys(b);
  if (ka.length !== kb.length) return false;
  for (const k of ka) {
    if (!Object.prototype.hasOwnProperty.call(b, k) || !deepEq(a[k], b[k])) return false;
  }
  return true;
}

export const assert = Object.assign(
  (cond, msg) => {
    if (!cond) throw new Error(msg || "Assertion failed");
  },
  {
    ok(cond, msg) { if (!cond) throw new Error(msg || "Assertion failed"); },
    equal(a, b, msg) { if (a != b) throw new Error(msg || `${a} != ${b}`); },
    notEqual(a, b, msg) { if (a == b) throw new Error(msg || `${a} == ${b}`); },
    strictEqual(a, b, msg) { if (!Object.is(a, b)) throw new Error(msg || `${a} !== ${b}`); },
    notStrictEqual(a, b, msg) { if (Object.is(a, b)) throw new Error(msg || `${a} === ${b}`); },
    deepEqual(a, b, msg) { if (!deepEq(a, b)) throw new Error(msg || "deepEqual failed"); },
    deepStrictEqual(a, b, msg) { if (!deepEq(a, b)) throw new Error(msg || "deepStrictEqual failed"); },
    notDeepEqual(a, b, msg) { if (deepEq(a, b)) throw new Error(msg || "notDeepEqual failed"); },
    throws(fn, errMatch, msg) {
      let threw = false;
      try { fn(); } catch (e) {
        threw = true;
        if (errMatch instanceof RegExp && !errMatch.test(String(e.message || e))) {
          throw new Error(msg || `Error ${e} did not match ${errMatch}`);
        }
      }
      if (!threw) throw new Error(msg || "Expected function to throw");
    },
    doesNotThrow(fn, msg) {
      try { fn(); } catch (e) { throw new Error(msg || `Unexpected throw: ${e}`); }
    },
  },
);

export const __tests = [];
let __suiteStack = [];
let __beforeEach = [];

const makeDescribe = () => {
  const d = (name, fn) => {
    __suiteStack.push(String(name));
    const prevBe = __beforeEach.slice();
    fn();
    __beforeEach = prevBe;
    __suiteStack.pop();
  };
  d.skip = () => {};
  d.only = d;
  d.skipIf = (cond) => (cond ? d.skip : d);
  d.runIf = (cond) => (cond ? d : d.skip);
  d.each = (cases) => (name, fn) => {
    for (const c of cases) d(name, () => (Array.isArray(c) ? fn(...c) : fn(c)));
  };
  return d;
};

const makeIt = () => {
  const fnIt = (name, fn) => {
    if (typeof fn !== "function") return;
    const full = [...__suiteStack, String(name)].join(" > ");
    const hooks = __beforeEach.slice();
    __tests.push({ name: full, fn, hooks });
  };
  fnIt.skip = () => {};
  fnIt.only = fnIt;
  fnIt.todo = () => {};
  fnIt.skipIf = (cond) => (cond ? fnIt.skip : fnIt);
  fnIt.runIf = (cond) => (cond ? fnIt : fnIt.skip);
  fnIt.each = (cases) => (name, fn) => {
    for (const c of cases) fnIt(name, () => (Array.isArray(c) ? fn(...c) : fn(c)));
  };
  return fnIt;
};

globalThis.describe = makeDescribe();
globalThis.beforeEach = (fn) => { __beforeEach.push(fn); };
globalThis.afterEach = () => {};
globalThis.beforeAll = (fn) => { if (typeof fn === "function") fn(); };
globalThis.afterAll = () => {};
globalThis.it = makeIt();
globalThis.test = globalThis.it;
globalThis.jest = {
  fn(impl) {
    const mockFn = (...args) => {
      mockFn.mock.calls.push(args);
      return impl ? impl(...args) : undefined;
    };
    mockFn.mock = { calls: [] };
    return mockFn;
  },
};

globalThis.expect = (actual) => {
  const mk = (neg) => ({
    toBe(exp) { const ok = Object.is(actual, exp); if (neg ? ok : !ok) throw new Error(`expect(${actual}).toBe(${exp})`); },
    toEqual(exp) { const ok = deepEq(actual, exp); if (neg ? ok : !ok) throw new Error(`expect.toEqual failed`); },
    toStrictEqual(exp) { const ok = deepEq(actual, exp); if (neg ? ok : !ok) throw new Error(`expect.toStrictEqual failed`); },
    toMatchObject(exp) {
      const ok = exp && typeof exp === "object" && actual && typeof actual === "object" && Object.keys(exp).every((k) => deepEq(actual[k], exp[k]));
      if (neg ? ok : !ok) throw new Error(`expect.toMatchObject failed`);
    },
    toBeCloseTo(exp, prec = 2) {
      const ok = Math.abs(actual - exp) < Math.pow(10, -prec) / 2;
      if (neg ? ok : !ok) throw new Error(`expect(${actual}).toBeCloseTo(${exp})`);
    },
    toBeGreaterThan(exp) { const ok = actual > exp; if (neg ? ok : !ok) throw new Error(`toBeGreaterThan`); },
    toBeLessThan(exp) { const ok = actual < exp; if (neg ? ok : !ok) throw new Error(`toBeLessThan`); },
    toBeTruthy() { const ok = Boolean(actual); if (neg ? ok : !ok) throw new Error(`expect.toBeTruthy failed`); },
    toBeFalsy() { const ok = !actual; if (neg ? ok : !ok) throw new Error(`expect.toBeFalsy failed`); },
    toBeNull() { const ok = actual === null; if (neg ? ok : !ok) throw new Error(`expect.toBeNull failed`); },
    toBeNaN() { const ok = Number.isNaN(actual); if (neg ? ok : !ok) throw new Error(`expect.toBeNaN failed`); },
    toBeUndefined() { const ok = actual === undefined; if (neg ? ok : !ok) throw new Error(`expect.toBeUndefined failed`); },
    toBeDefined() { const ok = actual !== undefined; if (neg ? ok : !ok) throw new Error(`expect.toBeDefined failed`); },
    toBeInstanceOf(cls) { const ok = actual instanceof cls; if (neg ? ok : !ok) throw new Error(`toBeInstanceOf`); },
    toContain(x) { const ok = actual && actual.includes(x); if (neg ? ok : !ok) throw new Error(`expect.toContain(${x}) failed`); },
    toHaveLength(n) { const ok = actual && actual.length === n; if (neg ? ok : !ok) throw new Error(`expect.toHaveLength(${n})`); },
    toMatch(re) { const ok = re instanceof RegExp ? re.test(actual) : String(actual).includes(re); if (neg ? ok : !ok) throw new Error(`expect.toMatch failed`); },
    toHaveBeenCalled() { const ok = Boolean(actual && actual.mock && actual.mock.calls.length > 0); if (neg ? ok : !ok) throw new Error(`toHaveBeenCalled`); },
    toHaveBeenCalledTimes(n) { const ok = Boolean(actual && actual.mock && actual.mock.calls.length === n); if (neg ? ok : !ok) throw new Error(`toHaveBeenCalledTimes(${n})`); },
    toMatchInlineSnapshot() {},
    toMatchSnapshot() {},
    toThrow(match) {
      let threw = false;
      try { actual(); } catch (e) {
        threw = true;
        if (match instanceof RegExp && !match.test(String(e.message || e))) threw = false;
        else if (typeof match === "string" && !String(e.message || e).includes(match)) threw = false;
      }
      if (neg ? threw : !threw) throw new Error(`expect.toThrow failed`);
    },
    get not() { return mk(!neg); },
  });
  return mk(false);
};

export function makeTape() {
  const tape = (name, fn) => {
    __tests.push({
      name: String(name),
      hooks: [],
      fn: async () => {
        const t = {
          ok: assert.ok,
          true: assert.ok,
          false: (v, m) => assert.ok(!v, m),
          equal: assert.equal,
          equals: assert.equal,
          is: assert.strictEqual,
          strictEqual: assert.strictEqual,
          notEqual: assert.notEqual,
          isNot: assert.notStrictEqual,
          same: assert.deepEqual,
          deepEqual: assert.deepEqual,
          deepStrictEqual: assert.deepStrictEqual,
          notSame: assert.notDeepEqual,
          throws: assert.throws,
          doesNotThrow: assert.doesNotThrow,
          plan() {},
          end() {},
          pass() {},
          fail(m) { throw new Error(m || "tape fail"); },
          test(sub, sfn) { return sfn(t); },
        };
        await fn(t);
      },
    });
  };
  tape.test = tape;
  return tape;
}
globalThis.__makeTape = makeTape;
globalThis.__assert = assert;

export async function runAllTests(label) {
  let passed = 0;
  let failed = 0;
  const errors = [];
  const t0 = performance.now();
  for (const tc of __tests) {
    try {
      for (const h of tc.hooks) await h();
      await tc.fn();
      passed++;
    } catch (err) {
      failed++;
      if (errors.length < 5) errors.push(`${tc.name}: ${err && err.message ? err.message : err}`);
    }
  }
  const ms = Number((performance.now() - t0).toFixed(2));
  const out = "UPSTREAM_TEST " + JSON.stringify({ label, passed, failed, ms, errors });
  if (typeof globalThis.print === "function") globalThis.print(out);
  else console.log(out);
  if (failed > 0 || passed === 0) throw new Error(`${label}: passed=${passed} failed=${failed}`);
}
"""


def run_engine(cmd: list[str], timeout_s: float = 45.0) -> dict:
    proc = subprocess.run(
        cmd,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout_s,
    )
    for line in proc.stdout.splitlines():
        if line.startswith("UPSTREAM_TEST "):
            data = json.loads(line[len("UPSTREAM_TEST ") :])
            data["rc"] = proc.returncode
            return data
    return {
        "rc": proc.returncode,
        "passed": 0,
        "failed": 1 if proc.returncode != 0 else 0,
        "ms": 0.0,
        "stdout": proc.stdout[-300:],
        "stderr": proc.stderr[-300:],
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--work-dir", type=Path, default=REPO_ROOT / "build" / "realworld-npm100")
    ap.add_argument("--turbo", required=True)
    ap.add_argument("--node", required=True)
    ap.add_argument("--only", default="")
    ap.add_argument("--out-json", type=Path, default=None)
    args = ap.parse_args()

    work_dir = args.work_dir.resolve()
    up_dir = work_dir / "upstream-tests"
    up_dir.mkdir(parents=True, exist_ok=True)
    shim_file = up_dir / "test_shim.mjs"
    shim_posix = shim_file.as_posix()
    with shim_file.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(TEST_SHIM_JS.replace("__SHIM_PATH__", (HERE / "shim.mjs").resolve().as_posix()))

    alias_dir = up_dir / "_aliases"
    alias_dir.mkdir(exist_ok=True)
    (alias_dir / "assert.cjs").write_text(
        f"require({json.dumps(shim_posix)});\nmodule.exports = globalThis.__assert;\n",
        encoding="utf-8",
    )
    (alias_dir / "tape.cjs").write_text(
        f"require({json.dumps(shim_posix)});\nmodule.exports = globalThis.__makeTape();\n",
        encoding="utf-8",
    )
    (alias_dir / "vitest.mjs").write_text(
        f"import {json.dumps(shim_posix)};\n"
        "export const describe = globalThis.describe;\n"
        "export const it = globalThis.it;\n"
        "export const test = globalThis.test;\n"
        "export const expect = globalThis.expect;\n"
        "export const beforeEach = globalThis.beforeEach;\n"
        "export const afterEach = globalThis.afterEach;\n"
        "export const beforeAll = globalThis.beforeAll;\n"
        "export const afterAll = globalThis.afterAll;\n"
        "export default globalThis.test;\n",
        encoding="utf-8",
    )
    (alias_dir / "util.mjs").write_text(
        "export const inspect = (x) => { try { return JSON.stringify(x); } catch { return String(x); } };\n"
        "export default { inspect };\n",
        encoding="utf-8",
    )
    (alias_dir / "uvu.mjs").write_text(
        f"import {json.dumps(shim_posix)};\n"
        "const test = Object.assign((name, fn) => globalThis.test(name, fn), {\n"
        "  run() {},\n"
        "  skip() {},\n"
        "  only(name, fn) { globalThis.test(name, fn); },\n"
        "  before: { each(fn) { globalThis.beforeEach(fn); } },\n"
        "  after: { each() {} },\n"
        "});\n"
        "export { test };\n"
        "export const suite = (title) => {\n"
        "  const s = Object.assign((name, fn) => globalThis.test(`${title} > ${name}`, fn), {\n"
        "    run() {}, skip() {}, only(name, fn) { globalThis.test(`${title} > ${name}`, fn); },\n"
        "    before: { each() {} }, after: { each() {} },\n"
        "  });\n"
        "  return s;\n"
        "};\n"
        "export default test;\n",
        encoding="utf-8",
    )
    (alias_dir / "uvu_assert.mjs").write_text(
        f"import {json.dumps(shim_posix)};\n"
        "const a = globalThis.__assert;\n"
        "export const is = (x, y, m) => a.strictEqual(x, y, m);\n"
        "export const not = (x, y, m) => a.notStrictEqual(x, y, m);\n"
        "export const equal = (x, y, m) => a.deepEqual(x, y, m);\n"
        "export const ok = (x, m) => a.ok(x, m);\n"
        "export const type = (x, t, m) => a.strictEqual(typeof x, t, m);\n"
        "export const instance = (x, c, m) => a.ok(x instanceof c, m);\n"
        "export const throws = (fn, re, m) => a.throws(fn, re, m);\n"
        "export const match = (x, y, m) => a.ok(y instanceof RegExp ? y.test(x) : String(x).includes(y), m);\n"
        "export const unreachable = (m) => { throw new Error(m || 'unreachable'); };\n"
        "export default { is, not, equal, ok, type, instance, throws, match, unreachable };\n",
        encoding="utf-8",
    )

    esbuild_bin = work_dir / "node_modules" / ".bin" / "esbuild"
    if not esbuild_bin.exists():
        print(
            f"ERROR: missing esbuild at {esbuild_bin}; run build_bundles.mjs first", file=sys.stderr
        )
        return 2

    only_set = {s.strip() for s in args.only.split(",") if s.strip()} if args.only else None
    targets = [t for t in TIER1_UPSTREAM if not only_set or t["name"] in only_set]
    results = []

    for spec in targets:
        name = spec["name"]
        repo_dir = up_dir / name
        if not repo_dir.exists():
            subprocess.run(
                ["git", "clone", "--depth=1", "-q", spec["repo"], str(repo_dir)],
                check=True,
            )

        existing = [repo_dir / rel for rel in spec["entry_globs"] if (repo_dir / rel).exists()]
        if not existing:
            results.append({"name": name, "status": "SKIP", "reason": "no matching test files"})
            continue

        if spec["mode"] == "mikemcl_iife":
            bundle_out = up_dir / f"{name}.bundle.js"
            entry = up_dir / f"{name}.entry.js"
            gvar = spec["global_var"]
            reqs = "\n".join(
                f"require({json.dumps(p.as_posix())}); totalPassed += globalThis.{gvar}.result[0]; totalRan += globalThis.{gvar}.result[1];"
                for p in existing
            )
            with entry.open("w", encoding="utf-8", newline="\n") as fh:
                fh.write(
                    f"const {{ installWebShim }} = require({json.dumps((HERE / 'shim.mjs').resolve().as_posix())});\n"
                    f"installWebShim();\n"
                    f"globalThis.T = undefined; globalThis.Decimal = undefined; globalThis.t = undefined;\n"
                    f"globalThis.Test = undefined; globalThis.BigNumber = undefined;\n"
                    f"globalThis.test = undefined; globalThis.Big = undefined; globalThis.n = undefined;\n"
                    f"if (!globalThis.process) globalThis.process = {{}};\n"
                    f"if (!globalThis.process.stdout) globalThis.process.stdout = {{ write() {{}} }};\n"
                    f"var totalPassed = 0, totalRan = 0;\n"
                    f"const __t0 = performance.now();\n"
                    f"{reqs}\n"
                    f"const __ms = Number((performance.now() - __t0).toFixed(2));\n"
                    f"const __failed = totalRan - totalPassed;\n"
                    f'const __out = "UPSTREAM_TEST " + JSON.stringify({{ label: {json.dumps(name)}, passed: totalPassed, failed: __failed, ms: __ms, errors: [] }});\n'
                    f'if (typeof globalThis.print === "function") globalThis.print(__out); else console.log(__out);\n'
                    f'if (__failed > 0 || totalPassed === 0) throw new Error("{name} failed: " + __failed);\n'
                )
            esb_args = [
                str(esbuild_bin),
                str(entry),
                "--bundle",
                "--format=iife",
                "--platform=browser",
                f"--outfile={bundle_out}",
            ]
            run_as_module = False
        else:
            bundle_out = up_dir / f"{name}.bundle.mjs"
            entry = up_dir / f"{name}.entry.mjs"
            reqs = "\n".join(f"require({json.dumps(p.as_posix())});" for p in existing)
            with entry.open("w", encoding="utf-8", newline="\n") as fh:
                fh.write(
                    f"import {{ runAllTests }} from {json.dumps(shim_posix)};\n"
                    f"{reqs}\n"
                    f"await runAllTests({json.dumps(name)});\n"
                )
            esb_args = [
                str(esbuild_bin),
                str(entry),
                "--bundle",
                "--format=esm",
                "--platform=browser",
                f"--alias:assert={alias_dir / 'assert.cjs'}",
                f"--alias:node:assert={alias_dir / 'assert.cjs'}",
                f"--alias:node:assert/strict={alias_dir / 'assert.cjs'}",
                f"--alias:tape={alias_dir / 'tape.cjs'}",
                f"--alias:tap={alias_dir / 'tape.cjs'}",
                f"--alias:vitest={alias_dir / 'vitest.mjs'}",
                f"--alias:@jest/globals={alias_dir / 'vitest.mjs'}",
                f"--alias:node:test={alias_dir / 'vitest.mjs'}",
                f"--alias:node:util={alias_dir / 'util.mjs'}",
                f"--alias:uvu/assert={alias_dir / 'uvu_assert.mjs'}",
                f"--alias:uvu={alias_dir / 'uvu.mjs'}",
                f"--outfile={bundle_out}",
            ]
            run_as_module = True

        bproc = subprocess.run(esb_args, capture_output=True, text=True)
        if bproc.returncode != 0:
            results.append({"name": name, "status": "BUNDLE_FAIL", "err": bproc.stderr[:300]})
            print(
                f"  BUNDLE_FAIL {name}: {bproc.stderr.splitlines()[0] if bproc.stderr else ''}",
                flush=True,
            )
            continue

        r_node = run_engine([args.node, str(bundle_out)])
        r_turbo = run_engine([args.turbo, *(["-m"] if run_as_module else []), str(bundle_out)])
        ok = (
            r_node["rc"] == 0
            and r_turbo["rc"] == 0
            and r_turbo["passed"] > 0
            and r_turbo["passed"] == r_node["passed"]
        )
        rec = {
            "name": name,
            "status": "PASS" if ok else "FAIL",
            "node": r_node,
            "turbo": r_turbo,
        }
        results.append(rec)
        print(
            f"  {rec['status']:4s} {name:16s} tests={r_turbo['passed']}/{r_node['passed']} "
            f"turbo={r_turbo.get('ms', 0):.1f}ms node={r_node.get('ms', 0):.1f}ms",
            flush=True,
        )

    if args.out_json:
        args.out_json.parent.mkdir(parents=True, exist_ok=True)
        args.out_json.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")

    passed_libs = sum(1 for r in results if r["status"] == "PASS")
    total_cases = sum(r["turbo"]["passed"] for r in results if r["status"] == "PASS")
    print(
        f"UPSTREAM_SUITES_DONE: {passed_libs}/{len(results)} Tier-1 upstream test suites passed ({total_cases:,} assertions/cases)"
    )
    return 0 if passed_libs == len(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
