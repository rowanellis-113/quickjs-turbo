"""Unified cross-platform benchmark, size, and memory runner for QuickJS-Turbo.

Provides a single CLI entrypoint across all supported targets:
  - ``linux`` / ``android``: delegates to ``linux-build-peers.py`` / ``linux-peers.py``
    and optional ``linux-compiler-memory.py`` (or runs directly in ``--direct`` mode).
  - ``wasm``: delegates to ``vm/tools/wasm/bench_wasm32.py`` (Wasmtime + Node WASI
    perf, identical-pipeline binary size + WAT audit, exact linear memory pages & RSS).
  - ``windows``: runs V8-v7, micro56 (per-case geomean & total), JetStream, and
    compile-memory with Win32 ``GetProcessMemoryInfo`` Peak Working Set & CPU affinity.
  - ``macos``: runs V8-v7, micro56, JetStream, and compile-memory with native
    ``/usr/bin/time -l`` Peak RSS (bytes -> MiB).
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import math
from pathlib import Path
import platform
import re
import shlex
import shutil
import statistics
import subprocess
import sys
import tempfile

BENCH_DIR = Path(__file__).resolve().parent
VM_ROOT = BENCH_DIR.parents[2]
REPO_ROOT = VM_ROOT.parent
WASM_BENCH = VM_ROOT / "tools/wasm/bench_wasm32.py"
REALWORLD_BENCH = BENCH_DIR / "realworld-npm100/run_realworld_bench.py"

V8_SUBTESTS = (
    "Richards",
    "DeltaBlue",
    "Crypto",
    "RayTrace",
    "EarleyBoyer",
    "RegExp",
    "Splay",
    "NavierStokes",
)

JETSTREAM17_CASES = (
    "Air",
    "Babylon",
    "cdjs",
    "DeltaBlue",
    "FlightPlanner",
    "pdfjs",
    "Richards",
    "crypto-rsa",
    "typescript-octane",
    "json-parse-inspector",
    "json-stringify-inspector",
    "acorn-wtb",
    "prettier-wtb",
    "async-fs",
    "lazy-collections",
    "js-tokens",
    "bigint-noble-ed25519",
)

COMPILE_MEMORY_BUNDLES = (
    ("acorn.bundle.js", "web-tooling-benchmark/third_party/acorn/acorn.bundle.js"),
    ("prettier.bundle.js", "web-tooling-benchmark/third_party/prettier/prettier.bundle.js"),
    ("typescript-compiler.js", "Octane/typescript-compiler.js"),
)

NSH_JSCALL_CASES: tuple[tuple[str, str], ...] = (
    ("0a.", "leaf_floor"),
    ("0b.", "closure_leaf"),
    ("0c.", "js_loop_closure_leaf"),
    ("1.", "reactive_thunk"),
    ("2.", "prop_getter_thunk"),
    ("3.", "mount_component"),
)
NSH_JSCALL_REACTIVE_CASES = ("reactive_thunk", "prop_getter_thunk", "mount_component")


def detect_target(args: argparse.Namespace, host_platform: str | None = None) -> str:
    """Resolve effective benchmark target from CLI flags and host OS."""
    if args.target != "auto":
        return args.target
    if args.wasi_sdk or args.wasmtime or args.binaryen:
        return "wasm"
    for spec in args.engine or []:
        rhs = spec.split("=", 1)[1] if "=" in spec else spec
        if rhs.strip().lower().endswith(".wasm"):
            return "wasm"
    if args.android_cohort or args.android_ndk:
        return "android"
    plat = host_platform or sys.platform
    if plat.startswith("win"):
        return "windows"
    if plat == "darwin":
        return "macos"
    return "linux"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_v8_output(out: str) -> tuple[float, dict[str, float]]:
    m = re.search(r"Score \(version 7\):\s*([0-9.]+)", out)
    if not m:
        raise RuntimeError(f"Failed to parse V8-v7 score:\n{out}")
    cases: dict[str, float] = {}
    for name in V8_SUBTESTS:
        sm = re.search(rf"^{name}:\s*([0-9.]+)", out, re.M)
        if sm:
            cases[name] = float(sm.group(1))
    return float(m.group(1)), cases


def parse_micro56_output(out: str) -> dict[str, object]:
    """Parse tests/microbench.js output into per-case geomean (ns/op) and total (ns)."""
    cases: dict[str, float] = {}
    total_ns: float | None = None
    for line in out.splitlines():
        tm = re.match(r"^\s*total\s+([0-9.]+)\s*$", line)
        if tm:
            total_ns = float(tm.group(1))
            continue
        cm = re.match(r"^\s*([a-zA-Z0-9_]+)\s+[0-9.]+\s+([0-9.]+)\s*$", line)
        if cm:
            name, val = cm.group(1), float(cm.group(2))
            if name not in {"TEST", "total"} and val > 0:
                cases[name] = val
    if not cases:
        raise RuntimeError(f"Failed to parse micro56 cases:\n{out}")
    geomean = math.exp(sum(math.log(v) for v in cases.values()) / len(cases))
    return {
        "case_count": len(cases),
        "geomean_ns_per_op": round(geomean, 2),
        "total_ns": round(total_ns, 1) if total_ns is not None else round(sum(cases.values()), 1),
        "cases": {k: round(v, 2) for k, v in cases.items()},
    }


def parse_nsh_jscall_output(out: str) -> dict[str, object]:
    """Parse nsh_root_jscall_microbench output into per-case ns and geomeans."""
    prefix_map = dict(NSH_JSCALL_CASES)
    cases: dict[str, float] = {}
    for line in out.splitlines():
        m = re.match(r"^\s*([0-9]+[a-z]?\.)\s+.*?:\s+([0-9.]+)\s+ns/(?:call|iter)\b", line)
        if not m:
            continue
        key = prefix_map.get(m.group(1))
        val = float(m.group(2))
        if key and val > 0:
            cases[key] = val
    missing = [name for _, name in NSH_JSCALL_CASES if name not in cases]
    if missing:
        raise RuntimeError(f"Failed to parse nsh_jscall cases (missing {missing}):\n{out}")
    geomean = math.exp(sum(math.log(v) for v in cases.values()) / len(cases))
    reactive_vals = [cases[k] for k in NSH_JSCALL_REACTIVE_CASES]
    reactive_gm = math.exp(sum(math.log(v) for v in reactive_vals) / len(reactive_vals))
    return {
        "case_count": len(cases),
        "geomean_ns": round(geomean, 2),
        "reactive_geomean_ns": round(reactive_gm, 2),
        "cases": {k: round(cases[k], 1) for _, k in NSH_JSCALL_CASES},
    }


def parse_peak_rss_mib(stderr_text: str, host_platform: str) -> float | None:
    """Parse OS-native peak memory from /usr/bin/time stderr."""
    if host_platform == "darwin":
        m = re.search(r"(\d+)\s+maximum resident set size", stderr_text)
        return round(int(m.group(1)) / (1024.0 * 1024.0), 2) if m else None
    m = re.search(r"QJS_MAXRSS_KB=(\d+)", stderr_text)
    if m:
        return round(int(m.group(1)) / 1024.0, 2)
    m = re.search(r"Maximum resident set size \(kbytes\):\s*(\d+)", stderr_text)
    return round(int(m.group(1)) / 1024.0, 2) if m else None


def _run_win32_with_memory(
    cmd: list[str], cwd: Path, cpu: int | None
) -> tuple[str, str, float | None]:
    """Run subprocess on Windows and capture exact kernel PeakWorkingSetSize before closing handle."""

    class ProcessMemoryCountersEx(ctypes.Structure):
        _fields_ = [
            ("cb", ctypes.c_uint32),
            ("PageFaultCount", ctypes.c_uint32),
            ("PeakWorkingSetSize", ctypes.c_size_t),
            ("WorkingSetSize", ctypes.c_size_t),
            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
            ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
            ("PagefileUsage", ctypes.c_size_t),
            ("PeakPagefileUsage", ctypes.c_size_t),
            ("PrivateUsage", ctypes.c_size_t),
        ]

    proc = subprocess.Popen(
        cmd,
        cwd=str(cwd),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    handle = int(proc._handle)  # type: ignore[attr-defined]
    if cpu is not None:
        ctypes.windll.kernel32.SetProcessAffinityMask(  # type: ignore[attr-defined]
            ctypes.c_void_p(handle), ctypes.c_size_t(1 << cpu)
        )
    out, err = proc.communicate()
    if proc.returncode != 0:
        raise subprocess.CalledProcessError(proc.returncode, cmd, output=out, stderr=err)

    peak_mib: float | None = None
    counters = ProcessMemoryCountersEx()
    counters.cb = ctypes.sizeof(counters)
    ok = ctypes.windll.psapi.GetProcessMemoryInfo(  # type: ignore[attr-defined]
        ctypes.c_void_p(handle), ctypes.byref(counters), counters.cb
    )
    if ok:
        peak_mib = round(counters.PeakWorkingSetSize / (1024.0 * 1024.0), 2)
    return out, err, peak_mib


def effective_cpu_pin(cpu: int | None, host_platform: str = sys.platform) -> int | None:
    """Return the effective CPU core pin applied by run_measured(), or None if unpinned."""
    if cpu is None:
        return None
    if host_platform.startswith("win"):
        return cpu
    if host_platform.startswith("linux") and shutil.which("taskset"):
        return cpu
    return None


def run_measured(cmd: list[str], cwd: Path, cpu: int | None) -> tuple[str, str, float | None]:
    """Execute a benchmark child process and return (stdout, stderr, peak_rss_mib)."""
    if sys.platform.startswith("win"):
        return _run_win32_with_memory(cmd, cwd, cpu)
    wrapped = list(cmd)
    if sys.platform == "darwin" and Path("/usr/bin/time").is_file():
        wrapped = ["/usr/bin/time", "-l", *wrapped]
    elif sys.platform.startswith("linux"):
        if cpu is not None and shutil.which("taskset"):
            wrapped = ["taskset", "-c", str(cpu), *wrapped]
        if Path("/usr/bin/time").is_file():
            wrapped = ["/usr/bin/time", "-f", "QJS_MAXRSS_KB=%M", *wrapped]
    proc = subprocess.run(wrapped, cwd=str(cwd), text=True, capture_output=True, check=True)
    return proc.stdout, proc.stderr, parse_peak_rss_mib(proc.stderr, sys.platform)


def parse_engines(specs: list[str]) -> dict[str, list[str]]:
    engines: dict[str, list[str]] = {}
    for spec in specs:
        if "=" not in spec:
            raise ValueError(f"Expected --engine name=command, got: {spec}")
        name, cmd_str = spec.split("=", 1)
        cmd = shlex.split(cmd_str, posix=(not sys.platform.startswith("win")))
        if not cmd:
            raise ValueError(f"Empty command for engine {name}")
        engines[name.strip()] = cmd
    return engines


def run_native_suites(args: argparse.Namespace, target: str) -> dict:
    engines = parse_engines(args.engine or [])
    if not engines:
        raise SystemExit(
            f"--target {target} requires at least one --engine name=/path/to/qjs argument"
        )
    suites = {s.strip() for s in args.suites.split(",") if s.strip()}
    engine_meta = {}
    for name, cmd in engines.items():
        p = Path(cmd[0])
        host_sha = sha256_file(p) if p.is_file() else None
        wasm_mod = next(
            (Path(tok) for tok in cmd[1:] if tok.endswith(".wasm") and Path(tok).is_file()),
            None,
        )
        if wasm_mod is not None:
            engine_meta[name] = {
                "command": cmd,
                "sha256": sha256_file(wasm_mod),
                "guest_module": str(wasm_mod),
                "host_runtime_sha256": host_sha,
            }
        else:
            engine_meta[name] = {
                "command": cmd,
                "sha256": host_sha,
            }

    cpu_pin_eff = effective_cpu_pin(args.cpu)
    result: dict = {
        "schema": 1,
        "target": target,
        "host": {
            "platform": sys.platform,
            "machine": platform.machine(),
            "cpu_pin": cpu_pin_eff,
            "cpu_pin_requested": args.cpu,
            "cpu_pin_effective": cpu_pin_eff is not None,
        },
        "engines": engine_meta,
        "suites": {},
    }

    if "v8" in suites:
        if not args.v8_dir:
            raise SystemExit("--v8-dir is required when 'v8' is included in --suites")
        v8_root = args.v8_dir.resolve().as_posix() + "/"
        v8_res: dict = {}
        for name, cmd in engines.items():
            scores = []
            rss_vals = []
            sub_samples: dict[str, list[float]] = {k: [] for k in V8_SUBTESTS}
            is_node = Path(cmd[0]).stem.lower() == "node"
            if is_node:
                script = (
                    f"const root={json.dumps(v8_root)},fs=require('fs'),vm=require('vm');"
                    "globalThis.load=f=>vm.runInThisContext(fs.readFileSync(root+f,'utf8'),{filename:f});"
                    "globalThis.print=console.log; load('run.js');"
                )
                run_cmd = [*cmd, "-e", script]
            else:
                run_cmd = [
                    *cmd,
                    "--std",
                    "-e",
                    f"const root={json.dumps(v8_root)}; globalThis.load=p=>std.loadScript(root+p); load('run.js');",
                ]
            for _ in range(args.runs):
                out, _, rss = run_measured(run_cmd, args.v8_dir, args.cpu)
                sc, cases = parse_v8_output(out)
                scores.append(sc)
                if rss is not None:
                    rss_vals.append(rss)
                for k, v in cases.items():
                    sub_samples[k].append(v)
            v8_res[name] = {
                "median_score": round(statistics.median(scores), 1),
                "runs": [round(s, 1) for s in scores],
                "peak_rss_mib": round(statistics.median(rss_vals), 1) if rss_vals else None,
                "cases": {k: round(statistics.median(v), 1) for k, v in sub_samples.items() if v},
            }
        result["suites"]["v8"] = v8_res

    if "micro56" in suites:
        micro_src = REPO_ROOT / "tests/microbench.js"
        micro_res: dict = {}
        with tempfile.TemporaryDirectory(prefix="qjs-micro56-") as tmp:
            scratch = Path(tmp)
            node_micro = scratch / "microbench_node.cjs"
            for name, cmd in engines.items():
                geomeans = []
                totals = []
                rss_vals = []
                last_cases = {}
                is_node = Path(cmd[0]).stem.lower() == "node"
                if is_node:
                    if not node_micro.is_file():
                        body = "\n".join(
                            line
                            for line in micro_src.read_text(encoding="utf-8").splitlines()
                            if not line.startswith("import * as ")
                        )
                        with node_micro.open("w", encoding="utf-8", newline="\n") as fh:
                            fh.write(
                                "const fs = require('node:fs'), vm = require('node:vm');\n"
                                "const { performance } = require('node:perf_hooks');\n"
                                "globalThis.os = { now: () => Math.round(performance.now() * 1000) };\n"
                                "globalThis.print = console.log;\n"
                                "globalThis.scriptArgs = ['microbench.js'];\n"
                                f"vm.runInThisContext({json.dumps(body)}, {{ filename: 'microbench.js' }});\n"
                            )
                    run_cmd = [*cmd, str(node_micro)]
                else:
                    run_cmd = [*cmd, str(micro_src)]
                for _ in range(args.runs):
                    out, _, rss = run_measured(run_cmd, scratch, args.cpu)
                    parsed = parse_micro56_output(out)
                    geomeans.append(float(parsed["geomean_ns_per_op"]))
                    totals.append(float(parsed["total_ns"]))
                    last_cases = parsed["cases"]
                    if rss is not None:
                        rss_vals.append(rss)
                micro_res[name] = {
                    "median_geomean_ns": round(statistics.median(geomeans), 2),
                    "median_total_ns": round(statistics.median(totals), 1),
                    "peak_rss_mib": round(statistics.median(rss_vals), 1) if rss_vals else None,
                    "cases": last_cases,
                }
        result["suites"]["micro56"] = micro_res

    if "nsh_jscall" in suites:
        per_engine_runs: dict[str, list[dict[str, object]]] = {name: [] for name in engines}
        per_engine_rss: dict[str, list[float]] = {name: [] for name in engines}
        for _ in range(args.runs):
            for name, cmd in engines.items():
                out, _, rss = run_measured(cmd, REPO_ROOT, args.cpu)
                per_engine_runs[name].append(parse_nsh_jscall_output(out))
                if rss is not None:
                    per_engine_rss[name].append(rss)
        nsh_res: dict = {}
        for name in engines:
            runs = per_engine_runs[name]
            med_cases = {
                k: round(statistics.median(float(r["cases"][k]) for r in runs), 1)
                for _, k in NSH_JSCALL_CASES
            }
            med_gm = round(statistics.median(float(r["geomean_ns"]) for r in runs), 2)
            med_rgm = round(statistics.median(float(r["reactive_geomean_ns"]) for r in runs), 2)
            rss_vals = per_engine_rss[name]
            nsh_res[name] = {
                "median_geomean_ns": med_gm,
                "median_reactive_geomean_ns": med_rgm,
                "peak_rss_mib": round(statistics.median(rss_vals), 1) if rss_vals else None,
                "cases": med_cases,
            }
        result["suites"]["nsh_jscall"] = nsh_res

    if "compile-memory" in suites:
        if not args.jetstream_dir:
            raise SystemExit(
                "--jetstream-dir is required when 'compile-memory' is included in --suites"
            )
        cm_res: dict = {}
        for label, rel in COMPILE_MEMORY_BUNDLES:
            bundle_path = args.jetstream_dir / rel
            if not bundle_path.is_file():
                continue
            cm_res[label] = {}
            js_code = (
                f"const s=std.loadFile({json.dumps(str(bundle_path))});"
                "const fn=new Function(s); std.gc(); print('OK', s.length);"
            )
            for name, cmd in engines.items():
                if Path(cmd[0]).stem.lower() == "node":
                    continue
                out, err, rss = run_measured(
                    [*cmd, "-d", "--std", "-e", js_code], REPO_ROOT, args.cpu
                )
                combined = out + "\n" + err
                mm = re.search(r"memory_used_size\s*=\s*(\d+)", combined) or re.search(
                    r"(\d+)\s+bytes allocated", combined
                )
                cm_res[label][name] = {
                    "heap_bytes": int(mm.group(1)) if mm else None,
                    "peak_rss_mib": rss,
                }
        result["suites"]["compile_memory"] = cm_res

    return result


def delegate_wasm(args: argparse.Namespace) -> int:
    cmd = [sys.executable, "-B", str(WASM_BENCH)]
    for flag, val in (
        ("--wasi-sdk", args.wasi_sdk),
        ("--binaryen", args.binaryen),
        ("--wasmtime", args.wasmtime),
        ("--node", args.node),
        ("--build-dir", args.build_dir),
        ("--v8-dir", args.v8_dir),
        ("--jetstream-dir", args.jetstream_dir),
        ("--only", args.only),
        ("--suites", args.suites),
        ("--runtimes", args.runtimes),
        ("--memory-workloads", args.memory_workloads),
        ("--runs", args.runs),
        ("--out", args.out),
    ):
        if val is not None:
            cmd += [flag, str(val)]
    for spec in args.engine or []:
        if "=" in spec:
            name, path = spec.split("=", 1)
            if name in {"turbo", "portable", "ng", "bellard"}:
                cmd += [f"--{name}", path]
    return subprocess.run(cmd, check=False).returncode


def delegate_realworld(args: argparse.Namespace) -> int:
    cmd = [sys.executable, "-B", str(REALWORLD_BENCH)]
    for flag, val in (
        ("--work-dir", args.work_dir),
        ("--node", args.node),
        ("--wasmtime", args.wasmtime),
        ("--wasm-runtimes", args.runtimes),
        ("--cpu", args.cpu),
        ("--blocks", args.blocks),
        ("--only", args.only),
        ("--out-json", args.out),
        ("--out-md", args.out_md),
    ):
        if val is not None:
            cmd += [flag, str(val)]
    if args.verify_only:
        cmd.append("--verify-only")
    if args.no_node_jitless:
        cmd.append("--no-node-jitless")
    for spec in args.engine or []:
        if "=" in spec:
            name, path = spec.split("=", 1)
            if name in {
                "turbo",
                "portable",
                "bellard",
                "ng",
                "wasm-turbo",
                "wasm-portable",
                "wasm-bellard",
                "wasm-ng",
            }:
                cmd += [f"--{name}", path]
    return subprocess.run(cmd, check=False).returncode


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Unified QuickJS-Turbo benchmark & memory runner across Linux, Android, Windows, macOS, and WebAssembly"
    )
    ap.add_argument(
        "--target",
        choices=("auto", "linux", "android", "windows", "macos", "wasm", "realworld-npm100"),
        default="auto",
        help="Target platform or suite (default: auto-detect from host OS & flags)",
    )
    ap.add_argument(
        "--engine",
        action="append",
        help="Engine spec 'name=/path/to/qjs [flags]' (repeatable; for wasm/realworld-npm100 use turbo=..., portable=..., bellard=..., ng=..., wasm-turbo=..., etc.)",
    )
    ap.add_argument("--v8-dir", type=Path, help="Path to V8-v7 benchmark directory")
    ap.add_argument("--jetstream-dir", type=Path, help="Path to JetStream / prepared-jet directory")
    ap.add_argument(
        "--suites",
        default="v8,micro56",
        help="Comma list of suites (native: v8,micro56,nsh_jscall,compile-memory; wasm: v8,micro56,jetstream11; or realworld-npm100)",
    )
    ap.add_argument("--runs", type=int, default=3, help="Timed runs per suite (median)")
    ap.add_argument("--cpu", type=int, help="Optional single-CPU core pin")
    ap.add_argument("--out", type=Path, help="Optional JSON output path")
    ap.add_argument("--out-md", type=Path, help="Optional Markdown report path (realworld-npm100)")
    ap.add_argument("--work-dir", type=Path, help="Bundle directory for --target realworld-npm100")
    ap.add_argument("--blocks", type=int, help="Alternating block count for realworld-npm100")
    ap.add_argument(
        "--verify-only",
        action="store_true",
        help="Only run differential correctness check (realworld-npm100)",
    )
    ap.add_argument(
        "--no-node-jitless",
        action="store_true",
        help="Omit Node --jitless from timed runs in realworld-npm100",
    )
    # Linux / Android peer cohort passthrough flags
    ap.add_argument(
        "--android-cohort", action="store_true", help="Route to Android static Bionic cohort"
    )
    ap.add_argument("--android-ndk", type=Path, help="Android NDK root for --android-cohort")
    # WebAssembly passthrough flags
    ap.add_argument("--wasi-sdk", type=Path, help="WASI SDK root (triggers --target wasm)")
    ap.add_argument(
        "--binaryen", type=Path, help="Binaryen bin/ directory (triggers --target wasm)"
    )
    ap.add_argument("--wasmtime", help="Wasmtime executable path (triggers --target wasm)")
    ap.add_argument("--node", help="Node.js executable path for WASI / realworld-npm100 oracle")
    ap.add_argument("--build-dir", type=Path, help="Build root for wasm turbo/portable builds")
    ap.add_argument("--only", help="WASM modes subset or realworld-npm100 comma slug filter")
    ap.add_argument("--runtimes", help="WASM runtimes subset: wasmtime,node")
    ap.add_argument("--memory-workloads", help="WASM memory workload subset")
    args = ap.parse_args()

    if args.target == "realworld-npm100" or args.suites.strip() == "realworld-npm100":
        return delegate_realworld(args)

    target = detect_target(args)
    if target == "wasm":
        return delegate_wasm(args)

    res = run_native_suites(args, target)
    text = json.dumps(res, indent=2) + "\n"
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        with args.out.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
        print(f"WROTE {args.out}")
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
