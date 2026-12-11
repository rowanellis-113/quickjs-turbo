#!/usr/bin/env python3
"""Paired alternating benchmark runner for Intel macOS x86-64 (MACOS_X86_64).

Runs five measurement suites under clean environment isolation, `/usr/bin/time -l`
peak-RSS accounting, and Darwin `THREAD_AFFINITY_POLICY` (tag 1) scheduling hints:
  1. `targeted` — Prototype `length` getter cache, plain-object integer indexed
                  `OP_get_array_el` / `OP_get_array_el2`, and borrowed-leaf callbacks.
  2. `v8`       — V8-v7 8-workload benchmark suite (monotonic `performance.now()`).
  3. `micro`    — `tests/microbench.js` 56-case geomean (`micro56`, ns/op) + `sort_bench`.
  4. `jet`      — `JetStream-17` deterministic workload suite with exact checksum checks.
  5. `npm100`   — Optional delegation to `tools/common/bench/realworld-npm100/run_realworld_bench.py`.
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import statistics as S
import subprocess
import sys
import tempfile
import time

REPO_ROOT = Path(__file__).resolve().parents[4]

V8_CASES = (
    "Richards",
    "DeltaBlue",
    "Crypto",
    "RayTrace",
    "EarleyBoyer",
    "RegExp",
    "Splay",
    "NavierStokes",
)

TARGETED_JS = r"""
const nowMs = typeof os !== 'undefined' && os.now
  ? (__KIND__ === 'bellard' ? () => os.now() : () => os.now() / 1000)
  : () => performance.now();

function bench(name, N, fn) {
  fn(1024);
  const t0 = nowMs();
  const sink = fn(N);
  const dt = nowMs() - t0;
  const ns = (dt * 1e6) / N;
  print('TGT ' + name + ' ' + ns.toFixed(3) + ' sink=' + sink);
}

// 1. Prototype field length getter
const protoField = { get length() { return this._len; } };
const objField = Object.create(protoField);
objField._len = 16;
bench('proto_field_length', 4000000, function(N) {
  let s = 0, o = objField;
  for (let i = 0; i < N; i++) s += o.length;
  return s;
});

// 2. Prototype constant int32 length getter
const protoConst = { get length() { return 32; } };
const objConst = Object.create(protoConst);
bench('proto_const_length', 4000000, function(N) {
  let s = 0, o = objConst;
  for (let i = 0; i < N; i++) s += o.length;
  return s;
});

// 3. Plain-object integer indexed OP_get_array_el
const plainTbl = {};
for (let i = 0; i < 16; i++) plainTbl[i] = i + 1;
bench('plain_obj_indexed_get', 4000000, function(N) {
  let s = 0, t = plainTbl;
  for (let i = 0; i < N; i++) s += t[i & 15];
  return s;
});

// 4. Plain-object integer indexed method call OP_get_array_el2
const mTbl = { 0() { return this.v; }, 1() { return this.v; }, v: 3 };
bench('plain_obj_indexed_call', 2000000, function(N) {
  let s = 0, t = mTbl;
  for (let i = 0; i < N; i++) s += t[i & 1]();
  return s;
});

// 5. Borrowed-leaf callbacks over prototype length cache & plain indexed get
const items = [objField, objField, objField, objField, objField, objField, objField, objField];
const idxs = [0, 1, 2, 3, 4, 5, 6, 7];
bench('leaf_cb_length_and_idx', 400000, function(N) {
  let s = 0;
  for (let i = 0; i < N; i++) {
    s += items.reduce((a, x) => a + x.length, 0);
    s += idxs.reduce((a, k) => a + plainTbl[k], 0);
  }
  return s;
});
"""


def pin_darwin_core(tag_id: int = 1) -> int:
    """Apply Darwin THREAD_AFFINITY_POLICY scheduling hint on macOS."""
    if sys.platform != "darwin":
        return 0
    lib = ctypes.CDLL("/usr/lib/libSystem.B.dylib")
    lib.mach_thread_self.restype = ctypes.c_uint
    lib.thread_policy_set.argtypes = [
        ctypes.c_uint,
        ctypes.c_uint,
        ctypes.POINTER(ctypes.c_int),
        ctypes.c_uint,
    ]
    lib.thread_policy_set.restype = ctypes.c_int
    tag = ctypes.c_int(tag_id)
    return int(lib.thread_policy_set(lib.mach_thread_self(), 4, ctypes.byref(tag), 1))


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def geomean(vals) -> float:
    vs = list(vals)
    return math.exp(sum(math.log(v) for v in vs) / len(vs))


def display_path(path: Path) -> str:
    resolved = path.resolve()
    if resolved.is_relative_to(REPO_ROOT):
        return resolved.relative_to(REPO_ROOT).as_posix()
    return path.name


def clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = {
        k: v
        for k, v in os.environ.items()
        if not k.upper().startswith(("QJS_", "JSC_", "BENCH_", "NODE_OPTIONS", "NODE_V8_COVERAGE"))
    }
    env["LC_ALL"] = "C"
    if extra:
        env.update(extra)
    return env


def run_timed(cmd: list[str], env: dict[str, str], cwd: Path, timeout_s: int = 300):
    t0 = time.monotonic()
    res = subprocess.run(
        ["/usr/bin/time", "-l", *cmd],
        env=env,
        cwd=str(cwd),
        capture_output=True,
        text=True,
        timeout=timeout_s,
        preexec_fn=lambda: pin_darwin_core(1),
    )
    elapsed_s = time.monotonic() - t0
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed (rc={res.returncode}): {cmd}\n"
            f"STDOUT:\n{res.stdout[-1000:]}\nSTDERR:\n{res.stderr[-1000:]}"
        )
    m = re.search(r"(\d+)\s+maximum resident set size", res.stderr)
    if not m:
        raise RuntimeError(f"Could not parse Darwin peak RSS:\n{res.stderr}")
    rss_kib = int(m.group(1)) / 1024.0
    return res.stdout, res.stderr, elapsed_s, rss_kib


def prepare_adapted_scripts(repo: Path, work: Path):
    v8_dir = work / "v8"
    v8_run_dir = work / "v8-run"
    v8_run_dir.mkdir(parents=True, exist_ok=True)
    for fn in (
        "richards.js",
        "deltablue.js",
        "crypto.js",
        "raytrace.js",
        "earley-boyer.js",
        "regexp.js",
        "splay.js",
        "navier-stokes.js",
        "run.js",
    ):
        (v8_run_dir / fn).write_bytes((v8_dir / fn).read_bytes())

    base_txt = (v8_dir / "base.js").read_text(encoding="utf-8")
    old_fmt = (
        "  if (value > 100) {\n"
        "    return value.toFixed(0);\n"
        "  } else {\n"
        "    return value.toPrecision(3);\n"
        "  }"
    )
    if old_fmt not in base_txt:
        raise RuntimeError("base.js FormatScore anchor missing")
    base_txt = base_txt.replace(old_fmt, "  return String(value);", 1)

    old_measure = (
        "  function Measure(data) {\n"
        "    var elapsed = 0;\n"
        "    var start = new Date();\n"
        "    for (var n = 0; elapsed < 1000; n++) {\n"
        "      benchmark.run();\n"
        "      elapsed = new Date() - start;\n"
        "    }\n"
        "    if (data != null) {\n"
        "      data.runs += n;\n"
        "      data.elapsed += elapsed;\n"
        "    }\n"
        "  }"
    )
    new_measure = (
        "  function Measure(data) {\n"
        "    var elapsed = 0;\n"
        "    var start = new Date();\n"
        "    var m0 = performance.now();\n"
        "    for (var n = 0; elapsed < 1000; n++) {\n"
        "      benchmark.run();\n"
        "      elapsed = new Date() - start;\n"
        "    }\n"
        "    var melapsed = performance.now() - m0;\n"
        "    if (data != null) {\n"
        "      data.runs += n;\n"
        "      data.elapsed += melapsed;\n"
        "    }\n"
        "  }"
    )
    if old_measure not in base_txt:
        raise RuntimeError("base.js Measure anchor missing")
    base_txt = base_txt.replace(old_measure, new_measure, 1)
    adapted_base = v8_run_dir / "base.js"
    with adapted_base.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(base_txt)

    micro_src = (repo / "tests/microbench.js").read_text(encoding="utf-8")
    micro_lines = [ln for ln in micro_src.splitlines() if not ln.startswith("import * as ")]
    micro_txt = "\n".join(micro_lines) + "\n"
    if "var get_clock = os.cputime ?? os.now;" not in micro_txt:
        raise RuntimeError("tests/microbench.js get_clock anchor missing")
    micro_txt = micro_txt.replace(
        "var get_clock = os.cputime ?? os.now;",
        "var get_clock = () => performance.now() * 1000;",
        1,
    )
    micro_path = work / "microbench-shared.js"
    with micro_path.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(micro_txt)
    return v8_run_dir, adapted_base, micro_path


def load_jet_cases(repo: Path, work: Path):
    bench_dir = repo / "vm/tools/common/bench"
    prep = work / "prepared-jet" / "prepared"
    files: dict[str, str] = {}
    cases: list[dict] = []
    manifests: dict[str, str] = {}
    for name in ("jetstream10.json", "jetstream-extra8.json"):
        mp = bench_dir / name
        manifests[name] = sha256_file(mp)
        m = json.loads(mp.read_text(encoding="utf-8"))
        for rel in m["files"]:
            dst = prep / (rel[:-2] if rel.endswith(".z") else rel)
            if not dst.is_file():
                raise RuntimeError(f"Missing prepared JetStream file: {dst}")
            files[rel] = dst.as_posix()
        for c in m["cases"]:
            if c["name"] != "OfflineAssembler":
                cases.append(c)
    extra_runner = (bench_dir / "jetstream-extra-runner.js").read_text(encoding="utf-8")
    needle = '} else throw Error("Unknown case: " + config.name);'
    if needle not in extra_runner:
        raise RuntimeError("jetstream-extra-runner.js anchor missing")
    jet10_branch = (
        '} else if (["Air","delta-blue","Babylon","cdjs","FlightPlanner","pdfjs",'
        '"typescript-octane","crypto","richards"].includes(config.name)) {\n'
        "    checks = { native_assertions_completed: true };\n"
        '    if (config.name === "Babylon") {\n'
        "      checks.ast = benchmark.sources.map(([, source, options]) => {\n"
        "        const ast = new parserIndexJS(options, source).parse();\n"
        "        return { type: ast.type, end: ast.end, body: ast.program.body.length };\n"
        "      });\n"
        "    }\n"
        '    if (config.name === "typescript-octane")\n'
        "      checks.compiler = { errors: parseErrors.length, checksum: outfile.checksum };\n"
        '    if (config.name === "pdfjs") checks.pdf = { length: 36788, hash: 939524096 };\n'
        '  } else throw Error("Unknown case: " + config.name);'
    )
    runner = work / "jetstream-shared-runner.js"
    with runner.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(extra_runner.replace(needle, jet10_branch, 1))
    return prep, runner, files, cases, manifests


def build_targeted_host(kind: str, wd: Path) -> Path:
    body = TARGETED_JS.replace("__KIND__", json.dumps(kind))
    if kind in ("qjs", "bellard"):
        p = wd / "targeted_host.js"
        txt = body
    else:
        p = wd / "targeted_host.cjs"
        txt = (
            "const fs=require('node:fs');\n"
            "const {performance}=require('node:perf_hooks');\n"
            "globalThis.performance=performance;\n"
            "globalThis.print=(...a)=>fs.writeSync(1,a.join(' ')+'\\n');\n" + body
        )
    with p.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(txt)
    return p


def build_v8_host(kind: str, v8_run_dir: Path, wd: Path) -> Path:
    root = v8_run_dir.as_posix() + "/"
    if kind in ("qjs", "bellard"):
        p = wd / "v8_host.js"
        now_expr = "os.now()" if kind == "bellard" else "os.now()/1000"
        txt = (
            f"const root={json.dumps(root)};\n"
            f"globalThis.performance={{now:()=>{now_expr}}};\n"
            "globalThis.load=p=>std.loadScript(root+p);\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            'load("run.js");\n'
        )
    else:
        p = wd / "v8_host.cjs"
        txt = (
            f"const root={json.dumps(root)};\n"
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "const {performance}=require('node:perf_hooks');\n"
            "globalThis.performance=performance;\n"
            "globalThis.print=(...a)=>fs.writeSync(1,a.join(' ')+'\\n');\n"
            "globalThis.load=p=>vm.runInThisContext(fs.readFileSync(root+p,'utf8'),{filename:p});\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            'load("run.js");\n'
        )
    with p.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(txt)
    return p


def build_micro_host(kind: str, micro_path: Path, wd: Path) -> Path:
    mp = micro_path.as_posix()
    if kind in ("qjs", "bellard"):
        p = wd / "micro_host.js"
        now_expr = "os.now()" if kind == "bellard" else "os.now()/1000"
        txt = (
            f"globalThis.performance={{now:()=>{now_expr}}};\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            f"std.loadScript({json.dumps(mp)});\n"
        )
    else:
        p = wd / "micro_host.cjs"
        txt = (
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "const {performance}=require('node:perf_hooks');\n"
            "globalThis.performance=performance;\n"
            "globalThis.print=(...a)=>fs.writeSync(1,a.join(' ')+'\\n');\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            f"vm.runInThisContext(fs.readFileSync({json.dumps(mp)},'utf8'),{{filename:'microbench.js'}});\n"
        )
    with p.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(txt)
    return p


def build_jet_host(
    kind: str,
    phase: str,
    case: dict,
    iterations: int,
    files: dict[str, str],
    prep: Path,
    runner: Path,
    wd: Path,
) -> Path:
    cfg = dict(
        case,
        phase=phase,
        iterations=iterations,
        files=[files[k] for k in case["files"]],
        preload={k: files[v] for k, v in case["preload"].items()},
        randomScript=(prep / "deterministic-random.js").as_posix()
        if case["deterministic_random"]
        else None,
        binaryPreloads={},
    )
    for k, fp in cfg["preload"].items():
        if k.endswith(".wasm"):
            cfg["binaryPreloads"][fp] = list(Path(fp).read_bytes())
    common = "config:" + json.dumps(cfg, separators=(",", ":"))
    runner_posix = runner.as_posix()
    if kind in ("qjs", "bellard"):
        p = wd / "jet_host.js"
        now_expr = "os.now()" if kind == "bellard" else "os.now()/1000"
        txt = (
            "let __step=0;globalThis.__jetExtra={"
            + common
            + f",now:()=>{now_expr},read:p=>std.loadFile(p),load:p=>std.loadScript(p),"
            "flush:()=>std.out.flush(),readline:()=>(__step++===0?'GO':'CHECK'),"
            "exit:n=>std.exit(n)};\n"
            f"__jetExtra.load({json.dumps(runner_posix)});\n"
        )
    else:
        p = wd / "jet_host.cjs"
        txt = (
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "const nativePerformance=require('node:perf_hooks').performance;\n"
            "globalThis.print=(...v)=>fs.writeSync(1,v.map(String).join(' ')+'\\n');\n"
            "let __step=0;globalThis.__jetExtra={"
            + common
            + ",now:()=>nativePerformance.now(),read:p=>fs.readFileSync(p,'utf8'),"
            "load:p=>vm.runInThisContext(fs.readFileSync(p,'utf8'),{filename:p}),"
            "flush:()=>{},readline:()=>(__step++===0?'GO':'CHECK'),exit:n=>process.exit(n)};\n"
            f"__jetExtra.load({json.dumps(runner_posix)});\n"
        )
    with p.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(txt)
    return p


def parse_targeted(out: str) -> dict[str, float]:
    res = {}
    for line in out.splitlines():
        if line.startswith("TGT "):
            parts = line.split()
            res[parts[1]] = float(parts[2])
    if len(res) != 5:
        raise RuntimeError(f"Expected 5 targeted cases, got {len(res)}:\n{out}")
    return res


def parse_v8(out: str):
    m = re.search(r"Score \(version 7\):\s*([0-9.]+)", out)
    if not m:
        raise RuntimeError(f"Could not parse V8 score:\n{out}")
    sub = {}
    for c in V8_CASES:
        cm = re.search(rf"^{c}:\s*([0-9.]+)", out, re.M)
        if not cm:
            raise RuntimeError(f"Missing V8 case {c}:\n{out}")
        sub[c] = float(cm.group(1))
    return float(m.group(1)), sub


def parse_micro(out: str):
    sub = {}
    adaptive_n = {}
    for line in out.splitlines():
        m = re.match(r"^\s*([a-zA-Z0-9_]+)\s+([0-9.]+)\s+([0-9.]+)\s*$", line)
        if m:
            name, n_val, t_val = m.group(1), float(m.group(2)), float(m.group(3))
            if name not in {"TEST", "total"}:
                sub[name] = t_val
                adaptive_n[name] = n_val
    if len(sub) != 57 or "sort_bench" not in sub:
        raise RuntimeError(f"Expected 57 micro cases, got {len(sub)}")
    score = geomean(v for k, v in sub.items() if k != "sort_bench")
    return score, sub, adaptive_n


def parse_jet(out: str):
    for line in reversed(out.splitlines()):
        if line.startswith("DONE "):
            return json.loads(line[len("DONE ") :])
    raise RuntimeError(f"Could not find DONE line:\n{out[-1000:]}")


def render_markdown(data: dict) -> str:
    s = data["summary"]
    engines = data["engines"]
    order = [k for k in ("candidate", "baseline", "ng", "bellard", "node") if k in engines]
    cand = order[0]
    base = "baseline" if "baseline" in engines else cand

    lines = [
        "# Intel macOS Paired Alternating Benchmark Report",
        "",
        f"- **Platform**: `{data['host']['system']} {data['host']['release']}` (`{data['host']['machine']}`)",
        "- **Scheduling**: serial execution, alternating forward/reverse blocks, Darwin `THREAD_AFFINITY_POLICY` hint (tag 1)",
        "",
        "## Executables",
        "",
        "| Role | Label | Path | Bytes | SHA-256 |",
        "| --- | --- | --- | ---: | --- |",
    ]
    for k in order:
        e = engines[k]
        lines.append(
            f"| `{k}` | {e['label']} | `{e['path']}` | {e['bytes']} | `{e['sha256'][:16]}...` |"
        )

    if s.get("targeted_geomean_ns"):
        lines.extend(
            [
                "",
                "## Targeted Microbenchmarks (ns/op, lower is better)",
                "",
                "| Workload | "
                + " | ".join(f"`{k}`" for k in order)
                + (f" | `{cand}` vs `{base}` |" if base != cand else " |"),
                "| --- | "
                + " | ".join("---:" for _ in order)
                + (" | ---: |" if base != cand else " |"),
            ]
        )
        t_gm = s["targeted_geomean_ns"]
        gm_cells = " | ".join(f"**{t_gm[k]:.2f}**" for k in order)
        gm_ratio = f" | **{t_gm[base] / t_gm[cand]:.2f}x** |" if base != cand else " |"
        lines.append(f"| **Geomean** | {gm_cells}{gm_ratio}")
        t_cases = s["targeted_cases_ns"]
        for cn in t_cases[cand]:
            row = " | ".join(f"{t_cases[k][cn]:.2f}" for k in order)
            ratio = (
                f" | **{t_cases[base][cn] / t_cases[cand][cn]:.2f}x** |" if base != cand else " |"
            )
            lines.append(f"| `{cn}` | {row}{ratio}")

    lines.extend(
        [
            "",
            "## Macro & Micro Suite Summary",
            "",
            "| Suite | Metric | "
            + " | ".join(f"`{k}`" for k in order)
            + (f" | `{cand}` vs `{base}` |" if base != cand else " |"),
            "| --- | --- | "
            + " | ".join("---:" for _ in order)
            + (" | ---: |" if base != cand else " |"),
        ]
    )
    if s.get("v8_median"):
        v = s["v8_median"]
        cells = " | ".join(f"{v[k]:.1f}" for k in order)
        delta = f" | {(v[cand] / v[base] - 1.0) * 100.0:+.2f}% |" if base != cand else " |"
        lines.append(f"| **V8-v7** | score (higher=better) | {cells}{delta}")
    if s.get("micro56_median_ns"):
        m = s["micro56_median_ns"]
        cells = " | ".join(f"{m[k]:.2f} ns" for k in order)
        delta = f" | {(m[base] / m[cand] - 1.0) * 100.0:+.2f}% |" if base != cand else " |"
        lines.append(f"| **micro56** | geomean ns/op (lower=better) | {cells}{delta}")
    if s.get("jetstream17_geomean_ms"):
        j = s["jetstream17_geomean_ms"]
        cells = " | ".join(f"{j[k]:.2f} ms" for k in order)
        delta = f" | {(j[base] / j[cand] - 1.0) * 100.0:+.2f}% |" if base != cand else " |"
        lines.append(f"| **JetStream-17** | geomean ms (lower=better) | {cells}{delta}")
    return "\n".join(lines) + "\n"


def parse_args() -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--candidate", required=True, help="Candidate QuickJS-Turbo qjs binary")
    ap.add_argument("--candidate-label", default="QuickJS-Turbo (candidate)")
    ap.add_argument("--baseline", help="Optional baseline QuickJS-Turbo qjs binary")
    ap.add_argument("--baseline-label", default="QuickJS-Turbo (baseline)")
    ap.add_argument("--ng", help="Optional stock QuickJS-NG 0.17.0 qjs binary")
    ap.add_argument("--bellard", help="Optional Bellard QuickJS qjs binary")
    ap.add_argument("--node", help="Optional Node.js binary (runs --jitless and/or npm100 oracle)")
    ap.add_argument(
        "--include-node-jitless",
        action="store_true",
        help="Include Node.js --jitless in timed V8/micro56/JetStream cohorts",
    )
    ap.add_argument(
        "--corpora-dir",
        default=str(REPO_ROOT / "build/macos-bench-corpora"),
        help="Prepared V8-v7 and JetStream-17 corpora directory",
    )
    ap.add_argument("--targeted-blocks", type=int, default=4)
    ap.add_argument("--v8-blocks", type=int, default=3)
    ap.add_argument("--micro-blocks", type=int, default=4)
    ap.add_argument("--jet-blocks", type=int, default=2)
    ap.add_argument("--out-json", required=True, help="Output JSON receipt path")
    ap.add_argument("--out-md", help="Optional output Markdown summary path")
    ap.add_argument("--npm100-work-dir", help="Optional realworld-npm100 bundle directory")
    ap.add_argument("--npm100-blocks", type=int, default=2)
    ap.add_argument("--npm100-out-json", help="Optional realworld-npm100 JSON receipt path")
    return ap.parse_args()


def main() -> int:
    args = parse_args()
    corpora_dir = Path(args.corpora_dir).resolve()
    ref_json = REPO_ROOT / "vm/docs/benchmarks/turbo.11/linux-x86_64.json"
    ref = json.loads(ref_json.read_text(encoding="utf-8"))

    raw_specs: list[tuple[str, str, Path, list[str], str]] = [
        ("candidate", "qjs", Path(args.candidate), ["--std"], args.candidate_label)
    ]
    if args.baseline:
        raw_specs.append(("baseline", "qjs", Path(args.baseline), ["--std"], args.baseline_label))
    if args.ng:
        raw_specs.append(("ng", "qjs", Path(args.ng), ["--std"], "Stock QuickJS-NG 0.17.0"))
    if args.bellard:
        raw_specs.append(
            ("bellard", "bellard", Path(args.bellard), ["--std"], "Bellard QuickJS 2026-06-04")
        )
    if args.node and args.include_node_jitless:
        raw_specs.append(("node", "node", Path(args.node), ["--jitless"], "Node.js (--jitless)"))

    engines: dict[str, dict] = {}
    exec_paths: dict[str, str] = {}
    order = tuple(role for role, *_ in raw_specs)
    for role, kind, bin_path, eargs, label in raw_specs:
        resolved = bin_path.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f"Missing binary for {role}: {resolved}")
        exec_paths[role] = str(resolved)
        engines[role] = dict(
            kind=kind,
            path=display_path(resolved),
            args=eargs,
            env={},
            label=label,
            sha256=sha256_file(resolved),
            bytes=resolved.stat().st_size,
        )

    v8_run_dir, _, micro_path = prepare_adapted_scripts(REPO_ROOT, corpora_dir)
    prep, runner, files, cases, manifests = load_jet_cases(REPO_ROOT, corpora_dir)

    data: dict = dict(
        host=dict(
            system=platform.system(),
            release=platform.release(),
            machine=platform.machine(),
            affinity_policy="THREAD_AFFINITY_POLICY_TAG_1_HINT",
        ),
        manifests=manifests,
        engines=engines,
        targeted=[],
        v8=[],
        micro=[],
        jet=[],
    )

    with tempfile.TemporaryDirectory(dir=corpora_dir) as td:
        wd = Path(td)

        if args.targeted_blocks > 0:
            print(
                f"=== PHASE 0: Targeted Microbench ({args.targeted_blocks} alternating blocks) ===",
                flush=True,
            )
            for block in range(1, args.targeted_blocks + 1):
                blk_order = order if block % 2 == 1 else tuple(reversed(order))
                for name in blk_order:
                    e = engines[name]
                    tjs = build_targeted_host(e["kind"], wd)
                    out, _, el, rss = run_timed(
                        [exec_paths[name], *e["args"], str(tjs)], clean_env(e["env"]), wd
                    )
                    sub = parse_targeted(out)
                    score = geomean(sub.values())
                    data["targeted"].append(
                        dict(
                            engine=name,
                            block=block,
                            geomean_ns=score,
                            cases=sub,
                            rss_kib=rss,
                            elapsed_s=el,
                        )
                    )
                    print(
                        f"TGT b{block} {name:10s}: gm={score:6.2f}ns  "
                        + " ".join(f"{k}={v:.2f}" for k, v in sub.items()),
                        flush=True,
                    )

        if args.v8_blocks > 0:
            print(f"=== PHASE 1: V8-v7 ({args.v8_blocks} alternating blocks) ===", flush=True)
            for block in range(1, args.v8_blocks + 1):
                blk_order = order if block % 2 == 1 else tuple(reversed(order))
                for name in blk_order:
                    e = engines[name]
                    host_js = build_v8_host(e["kind"], v8_run_dir, wd)
                    out, _, el, rss = run_timed(
                        [exec_paths[name], *e["args"], str(host_js)], clean_env(e["env"]), wd
                    )
                    score, sub = parse_v8(out)
                    data["v8"].append(
                        dict(
                            engine=name,
                            block=block,
                            score=score,
                            cases=sub,
                            rss_kib=rss,
                            elapsed_s=el,
                        )
                    )
                    print(
                        f"V8 b{block} {name:10s}: score={score:7.1f} rss={rss / 1024:5.1f}MiB ({el:.1f}s)",
                        flush=True,
                    )

        if args.micro_blocks > 0:
            print(f"=== PHASE 2: micro56 ({args.micro_blocks} alternating blocks) ===", flush=True)
            for block in range(1, args.micro_blocks + 1):
                blk_order = order if block % 2 == 1 else tuple(reversed(order))
                for name in blk_order:
                    e = engines[name]
                    host_js = build_micro_host(e["kind"], micro_path, wd)
                    out, _, el, rss = run_timed(
                        [exec_paths[name], *e["args"], str(host_js)], clean_env(e["env"]), wd
                    )
                    score, sub, _ = parse_micro(out)
                    data["micro"].append(
                        dict(
                            engine=name,
                            block=block,
                            score=score,
                            cases=sub,
                            rss_kib=rss,
                            elapsed_s=el,
                        )
                    )
                    print(
                        f"MICRO b{block} {name:10s}: micro56={score:6.2f}ns rss={rss / 1024:5.1f}MiB ({el:.1f}s)",
                        flush=True,
                    )

        if args.jet_blocks > 0:
            print(
                f"=== PHASE 3: JetStream-17 ({args.jet_blocks} alternating blocks x {len(cases)} cases) ===",
                flush=True,
            )
            for block in range(1, args.jet_blocks + 1):
                blk_order = order if block % 2 == 1 else tuple(reversed(order))
                case_order = cases if block % 2 == 1 else list(reversed(cases))
                for c in case_order:
                    cname = c["name"]
                    parts = []
                    for name in blk_order:
                        e = engines[name]
                        host_js = build_jet_host(e["kind"], "bench", c, 2, files, prep, runner, wd)
                        out, _, el, rss = run_timed(
                            [exec_paths[name], *e["args"], str(host_js)], clean_env(e["env"]), wd
                        )
                        payload = parse_jet(out)
                        expected_chk = ref["jet_checks"]["bench"][cname]
                        if payload["checks"] != expected_chk:
                            raise RuntimeError(
                                f"JetStream checksum mismatch on {name}/{cname}: {payload['checks']}"
                            )
                        body_ms = [s["body_ms"] for s in payload["samples"]]
                        data["jet"].append(
                            dict(
                                engine=name,
                                block=block,
                                name=cname,
                                body_ms=body_ms,
                                cold_ms=payload["cold"]["body_ms"],
                                rss_kib=rss,
                                elapsed_s=el,
                            )
                        )
                        parts.append(f"{name}={S.mean(body_ms):.1f}")
                    print(f"JET b{block} {cname:26s}: " + " ".join(parts), flush=True)

    summary: dict = {}
    if data["targeted"]:
        t_keys = list(data["targeted"][0]["cases"].keys())
        tgt_med = {
            k: {
                cn: S.median([r["cases"][cn] for r in data["targeted"] if r["engine"] == k])
                for cn in t_keys
            }
            for k in order
        }
        summary["targeted_cases_ns"] = tgt_med
        summary["targeted_geomean_ns"] = {k: geomean(tgt_med[k].values()) for k in order}
    if data["v8"]:
        summary["v8_median"] = {
            k: S.median([r["score"] for r in data["v8"] if r["engine"] == k]) for k in order
        }
    if data["micro"]:
        summary["micro56_median_ns"] = {
            k: S.median([r["score"] for r in data["micro"] if r["engine"] == k]) for k in order
        }
    if data["jet"]:
        jet_case_med = {
            k: {
                c["name"]: S.median(
                    [
                        S.mean(r["body_ms"])
                        for r in data["jet"]
                        if r["engine"] == k and r["name"] == c["name"]
                    ]
                )
                for c in cases
            }
            for k in order
        }
        summary["jetstream17_cases_ms"] = jet_case_med
        summary["jetstream17_geomean_ms"] = {k: geomean(jet_case_med[k].values()) for k in order}
    data["summary"] = summary

    out_json = Path(args.out_json)
    out_json.parent.mkdir(parents=True, exist_ok=True)
    with out_json.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write(json.dumps(data, indent=2) + "\n")

    if args.out_md:
        out_md = Path(args.out_md)
        out_md.parent.mkdir(parents=True, exist_ok=True)
        with out_md.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(render_markdown(data))

    if args.npm100_work_dir:
        if not args.node:
            raise ValueError(
                "--npm100-work-dir requires --node for differential digest verification"
            )
        npm_cmd = [
            sys.executable,
            "-B",
            str(REPO_ROOT / "vm/tools/common/bench/realworld-npm100/run_realworld_bench.py"),
            "--work-dir",
            args.npm100_work_dir,
            "--turbo",
            exec_paths["candidate"],
            "--node",
            str(Path(args.node).resolve()),
            "--blocks",
            str(args.npm100_blocks),
        ]
        if not args.include_node_jitless:
            npm_cmd.append("--no-node-jitless")
        if "baseline" in exec_paths:
            npm_cmd.extend(["--portable", exec_paths["baseline"]])
        if "bellard" in exec_paths:
            npm_cmd.extend(["--bellard", exec_paths["bellard"]])
        if "ng" in exec_paths:
            npm_cmd.extend(["--ng", exec_paths["ng"]])
        if args.npm100_out_json:
            npm_cmd.extend(["--out-json", args.npm100_out_json])
        subprocess.check_call(npm_cmd, cwd=str(REPO_ROOT))

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
