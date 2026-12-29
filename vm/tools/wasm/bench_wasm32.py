"""Unified WebAssembly (WASM32_TURBO) performance, binary size, and memory benchmark runner.

Runs all three measurement suites from a single reproducible CLI:
  1. ``perf``   — V8-v7, micro56 (tests/microbench.js total ns), and JetStream-11
                  across Wasmtime and Node.js ``node:wasi`` (zero CLI flags).
  2. ``size``   — Identical pipeline (``llvm-strip`` -> ``wasm-opt --all-features -Oz``
                  -> GNU ``gzip -n -9``) with per-stage byte counts, SHA-256 hashes,
                  section breakdown, initial linear pages, and ``qjs_wasm_hot_loop``
                  WAT audit (lines, ``$__stack_pointer`` refs, direct/indirect calls).
  3. ``memory`` — Exact Wasm linear memory peak (64 KiB pages & MiB via Node.js WASI)
                  and Wasmtime Peak RSS (``/usr/bin/time -v``) across 8 workloads.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys
import tempfile

REPO_ROOT = Path(__file__).resolve().parents[3]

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

JETSTREAM11_WORKLOADS = (
    "Air",
    "Babylon",
    "cdjs",
    "FlightPlanner",
    "pdfjs",
    "typescript-octane",
    "json-parse-inspector",
    "json-stringify-inspector",
    "lazy-collections",
    "js-tokens",
    "bigint-noble-ed25519",
)

DEFAULT_MEMORY_WORKLOADS = (
    "startup",
    "V8-v7",
    "Air",
    "cdjs",
    "pdfjs",
    "typescript-octane",
    "json-parse-inspector",
    "bigint-noble-ed25519",
)

NODE_WASI_RUNNER_MJS = """import fs from "node:fs";
import { WASI } from "node:wasi";

const [, , wasmPath, preopenSpec, ...guestArgs] = process.argv;
const preopens = {};
if (preopenSpec) {
  for (const item of preopenSpec.split(",")) {
    if (!item) continue;
    const eq = item.indexOf("=");
    if (eq > 0) preopens[item.slice(0, eq)] = item.slice(eq + 1);
  }
}
const trackMem = process.env.QJS_WASM_TRACK_MEM === "1";
let peakBytes = 0;
const origGrow = WebAssembly.Memory.prototype.grow;
if (trackMem) {
  WebAssembly.Memory.prototype.grow = function (delta) {
    const prev = origGrow.call(this, delta);
    if (this.buffer.byteLength > peakBytes) peakBytes = this.buffer.byteLength;
    return prev;
  };
}
const wasi = new WASI({
  version: "preview1",
  args: ["qjs", ...guestArgs],
  env: process.env,
  preopens,
});
const mod = await WebAssembly.compile(fs.readFileSync(wasmPath));
const importObj = typeof wasi.getImportObject === "function"
  ? wasi.getImportObject()
  : { wasi_snapshot_preview1: wasi.wasiImport };
const inst = await WebAssembly.instantiate(mod, importObj);
if (process.env.QJS_WASM_JIT !== "0" && process.env.QJS_WASM_JIT_LAYER !== "1" &&
    typeof inst.exports.QJS_WasmJitBindHost === "function" && process.env.QJS_WJIT_HOST_MJS) {
  const { bindQuickJSWasmJit } = await import(process.env.QJS_WJIT_HOST_MJS);
  bindQuickJSWasmJit(inst);
}
const mem = inst.exports.memory;
if (trackMem && mem && mem.buffer.byteLength > peakBytes) {
  peakBytes = mem.buffer.byteLength;
}
try {
  wasi.start(inst);
} finally {
  if (trackMem && mem && mem.buffer.byteLength > peakBytes) {
    peakBytes = mem.buffer.byteLength;
  }
  if (trackMem) {
    const pages = Math.round(peakBytes / 65536);
    process.stderr.write(`QJS_WASM_PEAK_PAGES=${pages}\\n`);
  }
}
"""


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_wasm_sections(data: bytes) -> dict[int, int]:
    off = 8
    sizes: dict[int, int] = {}
    while off < len(data):
        sid = data[off]
        off += 1
        sz = 0
        shift = 0
        while True:
            b = data[off]
            off += 1
            sz |= (b & 0x7F) << shift
            if not (b & 0x80):
                break
            shift += 7
        sizes[sid] = sizes.get(sid, 0) + sz
        off += sz
    return sizes


def build_wasi_cli(wasi_sdk: Path, build_dir: Path, *, portable: bool) -> Path:
    toolchain = wasi_sdk / "share/cmake/wasi-sdk-p1.cmake"
    if not toolchain.is_file():
        raise FileNotFoundError(f"Missing WASI toolchain file: {toolchain}")
    cmd = [
        "cmake",
        "-S",
        str(REPO_ROOT),
        "-B",
        str(build_dir),
        "-G",
        "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        f"-DWASI_SDK_PREFIX={wasi_sdk}",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DQJS_BUILD_CLI=ON",
    ]
    if portable:
        cmd.append("-DQJS_WASM_TAILCALL=OFF")
    subprocess.run(cmd, check=True)
    subprocess.run(
        ["cmake", "--build", str(build_dir), "--target", "qjs_exe", "--parallel"],
        check=True,
    )
    return build_dir / "vm/qjs"


def measure_binary_size(
    wasm_path: Path,
    *,
    wasi_sdk: Path | None,
    binaryen_bin: Path | None,
    inspect_hot_loop: bool,
) -> tuple[dict, dict | None]:
    raw_bytes = wasm_path.read_bytes()
    llvm_strip = (
        str(wasi_sdk / "bin/llvm-strip")
        if wasi_sdk and (wasi_sdk / "bin/llvm-strip").is_file()
        else (shutil.which("llvm-strip") or "llvm-strip")
    )
    wasm_opt = (
        str(binaryen_bin / "wasm-opt")
        if binaryen_bin and (binaryen_bin / "wasm-opt").is_file()
        else (shutil.which("wasm-opt") or "wasm-opt")
    )
    wasm_dis = (
        str(binaryen_bin / "wasm-dis")
        if binaryen_bin and (binaryen_bin / "wasm-dis").is_file()
        else (shutil.which("wasm-dis") or "wasm-dis")
    )

    with tempfile.TemporaryDirectory(prefix="qjs-wasm-size-") as tmp:
        td = Path(tmp)
        stripped = td / "qjs.stripped.wasm"
        oz = td / "qjs.oz.wasm"
        shutil.copy2(wasm_path, stripped)
        subprocess.run([llvm_strip, str(stripped)], check=True)
        stripped_bytes = stripped.read_bytes()
        sec = parse_wasm_sections(stripped_bytes)

        gz_proc = subprocess.run(
            ["gzip", "-n", "-9", "-c", str(stripped)], check=True, capture_output=True
        )
        gz_bytes = gz_proc.stdout

        subprocess.run(
            [wasm_opt, "--all-features", "-Oz", str(stripped), "-o", str(oz)], check=True
        )
        oz_bytes = oz.read_bytes()
        oz_gz_proc = subprocess.run(
            ["gzip", "-n", "-9", "-c", str(oz)], check=True, capture_output=True
        )
        oz_gz_bytes = oz_gz_proc.stdout

        wat_path = td / "qjs.wat"
        subprocess.run([wasm_dis, str(wasm_path), "-o", str(wat_path)], check=True)
        wat = wat_path.read_text(encoding="utf-8")
        mem_m = re.search(r"\(memory\s+\$?\S*\s*(\d+)", wat)
        init_pages = int(mem_m.group(1)) if mem_m else -1

        hot_metrics = None
        if inspect_hot_loop:
            m = re.search(
                r"\(func \$qjs_wasm_hot_loop\b.*?(?=\n \(func |\n \(export |\Z)", wat, re.S
            )
            if m:
                body = m.group(0)
                direct_calls = len(re.findall(r"(?<![\w.])call\s+\$", body))
                indirect_calls = len(re.findall(r"(?<![\w.])call_indirect\b", body))
                hot_metrics = {
                    "release_cli_sha256": sha256_bytes(raw_bytes),
                    "wat_lines": body.count("\n") + 1,
                    "stack_pointer_refs": body.count("$__stack_pointer"),
                    "direct_calls": direct_calls,
                    "indirect_calls": indirect_calls,
                    "call_instructions": direct_calls + indirect_calls,
                }

    size_info = {
        "raw_bytes": len(raw_bytes),
        "raw_kib": round(len(raw_bytes) / 1024.0, 1),
        "raw_sha256": sha256_bytes(raw_bytes),
        "stripped_bytes": len(stripped_bytes),
        "stripped_kib": round(len(stripped_bytes) / 1024.0, 1),
        "stripped_sha256": sha256_bytes(stripped_bytes),
        "code_kib": round(sec.get(10, 0) / 1024.0, 1),
        "data_kib": round(sec.get(11, 0) / 1024.0, 1),
        "gzip9_bytes": len(gz_bytes),
        "gzip9_kib": round(len(gz_bytes) / 1024.0, 1),
        "gzip9_sha256": sha256_bytes(gz_bytes),
        "opt_oz_bytes": len(oz_bytes),
        "opt_oz_kib": round(len(oz_bytes) / 1024.0, 1),
        "opt_oz_sha256": sha256_bytes(oz_bytes),
        "opt_oz_gzip9_bytes": len(oz_gz_bytes),
        "opt_oz_gzip9_kib": round(len(oz_gz_bytes) / 1024.0, 1),
        "opt_oz_gzip9_sha256": sha256_bytes(oz_gz_bytes),
        "init_pages": init_pages,
        "init_kib": init_pages * 64 if init_pages >= 0 else -1,
    }
    return size_info, hot_metrics


def run_guest(
    runtime: str,
    wasm_path: Path,
    guest_args: list[str],
    *,
    cwd: Path,
    preopens: dict[str, Path],
    wasmtime_bin: str,
    node_bin: str,
    node_runner: Path,
    track_mem: bool = False,
    measure_rss: bool = False,
) -> tuple[str, str]:
    env = None
    if runtime == "wasmtime":
        cmd = [wasmtime_bin]
        for guest_dir, host_dir in preopens.items():
            cmd.append(f"--dir={host_dir}::{guest_dir}")
        cmd += [str(wasm_path), *guest_args]
        if measure_rss:
            cmd = ["/usr/bin/time", "-v", *cmd]
    elif runtime == "node":
        import os

        env = dict(os.environ)
        env.setdefault(
            "QJS_WJIT_HOST_MJS", str((REPO_ROOT / "vm/src/wasm/wasi-jit-host.mjs").resolve())
        )
        pre_spec = ",".join(f"{g}={h}" for g, h in preopens.items())
        cmd = [node_bin, str(node_runner), str(wasm_path), pre_spec, *guest_args]
        if track_mem:
            env["QJS_WASM_TRACK_MEM"] = "1"
    else:
        raise ValueError(f"Unsupported runtime: {runtime}")

    proc = subprocess.run(cmd, cwd=str(cwd), env=env, text=True, capture_output=True, check=True)
    return proc.stdout, proc.stderr


def load_jetstream_case(workload: str) -> tuple[str, dict]:
    """Return ('jet10' | 'extra8', case_dict) from the repo's pinned JetStream manifests."""
    bench_dir = REPO_ROOT / "vm/tools/common/bench"
    for kind, fname in (("jet10", "jetstream10.json"), ("extra8", "jetstream-extra8.json")):
        manifest = json.loads((bench_dir / fname).read_text(encoding="utf-8-sig"))
        for case in manifest["cases"]:
            if case["name"] == workload:
                return kind, case
    raise ValueError(f"Unknown JetStream workload: {workload}")


def build_jetstream_host_script(
    workload: str, jetstream_dir: Path, scratch_dir: Path
) -> tuple[list[str], dict[str, Path]]:
    """Build a WASI host driver script for a JetStream-11 workload."""
    kind, case = load_jetstream_case(workload)
    bench_dir = REPO_ROOT / "vm/tools/common/bench"
    prep_dir = (
        jetstream_dir / "prepared-jet"
        if (jetstream_dir / "prepared-jet").is_dir()
        else jetstream_dir
    )

    def guest_path(rel: str) -> str:
        return "/jet/" + rel.removesuffix(".z")

    files = [guest_path(rel) for rel in case["files"]]
    preload = {k: guest_path(v) for k, v in case.get("preload", {}).items()}
    random_script = "/jet/deterministic-random.js" if case.get("deterministic_random") else None
    host_js = scratch_dir / f"host_{workload}.js"
    if kind == "jet10":
        cfg = dict(
            case,
            phase="bench",
            warmups=1,
            iterations=2,
            files=files,
            preload=preload,
            randomScript=random_script,
        )
        host_js.write_bytes(
            (
                "globalThis.self = globalThis;\n"
                "globalThis.performance = { now: () => os.now() / 1000 };\n"
                "const __loadStart = os.now() / 1000;\n"
                f"const __cfg = {json.dumps(cfg, separators=(',', ':'))};\n"
                "globalThis.__jetstream10 = { config: __cfg, now: () => os.now() / 1000, "
                "loadStart: __loadStart, std };\n"
                "globalThis.JetStream = { preload: __cfg.preload, "
                "getString: async p => std.loadFile(p) };\n"
                "if (__cfg.randomScript) std.loadScript(__cfg.randomScript);\n"
                "for (const f of __cfg.files) std.loadScript(f);\n"
                "std.loadScript('/bench/jetstream10-runner.js');\n"
            ).encode("utf-8")
        )
    else:
        cfg = dict(
            case,
            phase="bench",
            iterations=2,
            files=files,
            preload=preload,
            randomScript=random_script,
            binaryPreloads={},
        )
        host_js.write_bytes(
            (
                "let __step = 0;\n"
                f"const __cfg = {json.dumps(cfg, separators=(',', ':'))};\n"
                "globalThis.__jetExtra = { config: __cfg, now: () => os.now() / 1000, "
                "read: p => std.loadFile(p), load: p => std.loadScript(p), "
                "flush: () => std.out.flush(), readline: () => (__step++ === 0 ? 'GO' : 'CHECK'), "
                "exit: n => std.exit(n) };\n"
                "std.loadScript('/bench/jetstream-extra-runner.js');\n"
            ).encode("utf-8")
        )
    preopens = {"/jet": prep_dir, "/bench": bench_dir, "/run": scratch_dir}
    return ["--std", f"/run/{host_js.name}"], preopens


def workload_args(
    workload: str, v8_dir: Path | None, jetstream_dir: Path | None, scratch_dir: Path
) -> tuple[list[str], Path, dict[str, Path]]:
    if workload == "startup":
        return ["-e", "1 + 1"], REPO_ROOT, {}
    if workload == "V8-v7":
        if not v8_dir:
            raise ValueError("--v8-dir is required for V8-v7")
        return (
            [
                "--std",
                "-e",
                "globalThis.load = p => std.loadScript('/v8/' + p); std.loadScript('/v8/run.js');",
            ],
            v8_dir,
            {"/v8": v8_dir},
        )
    if not jetstream_dir:
        raise ValueError(f"--jetstream-dir is required for JetStream workload {workload}")
    args, preopens = build_jetstream_host_script(workload, jetstream_dir, scratch_dir)
    return args, scratch_dir, preopens


def bench_v8(
    runtime: str,
    wasm_path: Path,
    v8_dir: Path,
    runs: int,
    *,
    wasmtime_bin: str,
    node_bin: str,
    node_runner: Path,
    scratch_dir: Path,
) -> dict:
    scores = []
    sub_samples: dict[str, list[float]] = {k: [] for k in V8_SUBTESTS}
    args, cwd, pre = workload_args("V8-v7", v8_dir, None, scratch_dir)
    for _ in range(runs):
        out, _ = run_guest(
            runtime,
            wasm_path,
            args,
            cwd=cwd,
            preopens=pre,
            wasmtime_bin=wasmtime_bin,
            node_bin=node_bin,
            node_runner=node_runner,
        )
        m = re.search(r"Score \(version 7\):\s*([0-9.]+)", out)
        if not m:
            raise RuntimeError(f"Failed to parse V8-v7 score:\n{out}")
        scores.append(float(m.group(1)))
        for name in V8_SUBTESTS:
            sm = re.search(rf"^{name}:\s*([0-9.]+)", out, re.M)
            if sm:
                sub_samples[name].append(float(sm.group(1)))
    return {
        "median_score": round(statistics.median(scores), 1),
        "runs": [round(s, 1) for s in scores],
        "cases": {k: round(statistics.median(v), 1) for k, v in sub_samples.items() if v},
    }


def parse_micro56(out: str) -> tuple[float, float]:
    """Return (geomean_ns_per_op, total_ns) from tests/microbench.js output."""
    cases: list[float] = []
    total_ns: float | None = None
    for line in out.splitlines():
        tm = re.match(r"^\s*total\s+([0-9.]+)\s*$", line)
        if tm:
            total_ns = float(tm.group(1))
            continue
        cm = re.match(r"^\s*([a-zA-Z0-9_]+)\s+[0-9.]+\s+([0-9.]+)\s*$", line)
        if cm and cm.group(1) not in {"TEST", "total"}:
            val = float(cm.group(2))
            if val > 0:
                cases.append(val)
    if total_ns is None or not cases:
        raise RuntimeError(f"Failed to parse microbench output:\n{out}")
    gm = math.exp(sum(math.log(v) for v in cases) / len(cases))
    return gm, total_ns


def bench_micro56(
    runtime: str,
    wasm_path: Path,
    runs: int,
    *,
    wasmtime_bin: str,
    node_bin: str,
    node_runner: Path,
    scratch_dir: Path,
) -> dict:
    tests_dir = REPO_ROOT / "tests"
    src_lines = (tests_dir / "microbench.js").read_text(encoding="utf-8").splitlines()
    shared_script = scratch_dir / "microbench_shared.js"
    header = (
        'if (typeof scriptArgs === "undefined") globalThis.scriptArgs = ["microbench.js"];\n'
        'if (typeof std !== "undefined" && !std.open) '
        'std.open = (_, m) => (m === "w" ? { puts() {}, close() {} } : null);\n'
    )
    body = "\n".join(line for line in src_lines if not line.startswith("import * as "))
    shared_script.write_bytes(f"{header}{body}\n".encode("utf-8"))
    geomeans = []
    totals = []
    for _ in range(runs):
        out, _ = run_guest(
            runtime,
            wasm_path,
            ["--std", "/run/microbench_shared.js"],
            cwd=scratch_dir,
            preopens={"/run": scratch_dir, ".": scratch_dir},
            wasmtime_bin=wasmtime_bin,
            node_bin=node_bin,
            node_runner=node_runner,
        )
        gm, total = parse_micro56(out)
        geomeans.append(gm)
        totals.append(total)
    return {
        "median_geomean_ns": round(statistics.median(geomeans), 2),
        "median_total_ns": round(statistics.median(totals), 1),
        "runs": [round(t, 1) for t in totals],
    }


def parse_jetstream_ms(out: str, workload: str) -> float:
    m10 = re.search(r"JETSTREAM10_RESULT\s+(\{.*\})", out)
    if m10:
        data = json.loads(m10.group(1))
        samples = data.get("samples_ms") or [data["cold_ms"]]
        return float(statistics.median(samples))
    mx = re.search(r"DONE\s+(\{.*\})", out)
    if mx:
        data = json.loads(mx.group(1))
        samples = [s["body_ms"] for s in data.get("samples", [])] or [data["cold"]["body_ms"]]
        return float(statistics.median(samples))
    m = re.search(r"([0-9.]+)\s*ms", out)
    if m:
        return float(m.group(1))
    raise RuntimeError(f"Failed to parse JetStream {workload} ms:\n{out}")


def bench_jetstream11(
    runtime: str,
    wasm_path: Path,
    jetstream_dir: Path,
    runs: int,
    *,
    wasmtime_bin: str,
    node_bin: str,
    node_runner: Path,
    scratch_dir: Path,
) -> dict:
    cases: dict[str, float] = {}
    for wl in JETSTREAM11_WORKLOADS:
        args, cwd, pre = workload_args(wl, None, jetstream_dir, scratch_dir)
        samples = []
        for _ in range(runs):
            out, _ = run_guest(
                runtime,
                wasm_path,
                args,
                cwd=cwd,
                preopens=pre,
                wasmtime_bin=wasmtime_bin,
                node_bin=node_bin,
                node_runner=node_runner,
            )
            samples.append(parse_jetstream_ms(out, wl))
        cases[wl] = round(statistics.median(samples), 2)
    gm = math.exp(sum(math.log(v) for v in cases.values()) / len(cases))
    return {"geomean_ms": round(gm, 2), "cases": cases}


def measure_memory(
    engines: dict[str, Path],
    workloads: list[str],
    *,
    v8_dir: Path | None,
    jetstream_dir: Path | None,
    wasmtime_bin: str | None,
    node_bin: str | None,
    node_runner: Path,
    scratch_dir: Path,
) -> dict:
    linear_pages: dict[str, dict[str, int]] = {}
    linear_mib: dict[str, dict[str, float]] = {}
    wt_rss_mib: dict[str, dict[str, float]] = {}

    for wl in workloads:
        args, cwd, pre = workload_args(wl, v8_dir, jetstream_dir, scratch_dir)
        linear_pages[wl] = {}
        linear_mib[wl] = {}
        wt_rss_mib[wl] = {}
        for eng, path in engines.items():
            if node_bin:
                _, err = run_guest(
                    "node",
                    path,
                    args,
                    cwd=cwd,
                    preopens=pre,
                    wasmtime_bin=wasmtime_bin or "",
                    node_bin=node_bin,
                    node_runner=node_runner,
                    track_mem=True,
                )
                pm = re.search(r"QJS_WASM_PEAK_PAGES=(\d+)", err)
                if not pm:
                    raise RuntimeError(f"Missing QJS_WASM_PEAK_PAGES for {eng}/{wl}:\n{err}")
                pages = int(pm.group(1))
                linear_pages[wl][eng] = pages
                linear_mib[wl][eng] = round(pages / 16.0, 2)
            if wasmtime_bin and Path("/usr/bin/time").is_file():
                _, err = run_guest(
                    "wasmtime",
                    path,
                    args,
                    cwd=cwd,
                    preopens=pre,
                    wasmtime_bin=wasmtime_bin,
                    node_bin=node_bin or "",
                    node_runner=node_runner,
                    measure_rss=True,
                )
                rm = re.search(r"Maximum resident set size \(kbytes\):\s*(\d+)", err)
                if rm:
                    wt_rss_mib[wl][eng] = round(int(rm.group(1)) / 1024.0, 2)
    return {
        "wasm_linear_peak_pages": linear_pages,
        "wasm_linear_peak_mib": linear_mib,
        "wasmtime_peak_rss_mib": wt_rss_mib,
    }


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Unified WASM32_TURBO perf, binary size, and memory benchmark runner"
    )
    ap.add_argument(
        "--wasi-sdk", type=Path, help="Path to wasi-sdk root (for building & llvm-strip)"
    )
    ap.add_argument("--binaryen", type=Path, help="Path to binaryen bin/ (wasm-opt & wasm-dis)")
    ap.add_argument("--wasmtime", default=shutil.which("wasmtime"), help="Path to wasmtime binary")
    ap.add_argument(
        "--node", default=shutil.which("node"), help="Path to Node.js binary (node:wasi)"
    )
    ap.add_argument("--build-dir", type=Path, help="Build root when compiling turbo/portable")
    ap.add_argument(
        "--turbo-tjit",
        "--turbo",
        dest="turbo_tjit",
        type=Path,
        help="Prebuilt WASM32_TURBO (TVM+WJIT) qjs.wasm",
    )
    ap.add_argument("--portable", type=Path, help="Prebuilt PORTABLE+WJIT qjs.wasm")
    ap.add_argument("--ng", type=Path, help="Optional QuickJS-NG latest qjs.wasm")
    ap.add_argument("--bellard", type=Path, help="Optional Bellard QuickJS latest qjs.wasm")
    ap.add_argument("--v8-dir", type=Path, help="Path to V8-v7 benchmark directory")
    ap.add_argument("--jetstream-dir", type=Path, help="Path to prepared JetStream directory")
    ap.add_argument("--only", default="perf,size,memory", help="Comma subset of: perf,size,memory")
    ap.add_argument(
        "--suites", default="v8,micro56,jetstream11", help="Comma subset of perf suites"
    )
    ap.add_argument("--runtimes", default="wasmtime,node", help="Comma subset of: wasmtime,node")
    ap.add_argument(
        "--memory-workloads",
        default=",".join(DEFAULT_MEMORY_WORKLOADS),
        help="Comma list of workloads for memory measurement",
    )
    ap.add_argument("--runs", type=int, default=3, help="Number of timed runs per suite (median)")
    ap.add_argument("--out", type=Path, help="Optional JSON output path")
    args = ap.parse_args()

    modes = {m.strip() for m in args.only.split(",") if m.strip()}
    suites = {s.strip() for s in args.suites.split(",") if s.strip()}
    runtimes = [r.strip() for r in args.runtimes.split(",") if r.strip()]
    mem_workloads = [w.strip() for w in args.memory_workloads.split(",") if w.strip()]

    engines: dict[str, Path] = {}
    if args.turbo_tjit:
        engines["turbo-tjit"] = args.turbo_tjit.resolve()
    elif args.wasi_sdk and args.build_dir:
        engines["turbo-tjit"] = build_wasi_cli(
            args.wasi_sdk, args.build_dir / "turbo-tjit", portable=False
        )
    if args.portable:
        engines["portable"] = args.portable.resolve()
    elif args.wasi_sdk and args.build_dir:
        engines["portable"] = build_wasi_cli(
            args.wasi_sdk, args.build_dir / "portable", portable=True
        )
    if args.ng:
        engines["ng"] = args.ng.resolve()
    if args.bellard:
        engines["bellard"] = args.bellard.resolve()
    if not engines:
        ap.error("Provide --turbo-tjit/--portable or (--wasi-sdk + --build-dir)")

    result: dict = {"schema": 1, "engines": {k: str(v) for k, v in engines.items()}}

    with tempfile.TemporaryDirectory(prefix="qjs-wasm-bench-") as tmp:
        scratch_dir = Path(tmp)
        node_runner = scratch_dir / "wasi_runner.mjs"
        node_runner.write_bytes(NODE_WASI_RUNNER_MJS.encode("utf-8"))

        if "size" in modes:
            result["binary_size"] = {}
            for eng, path in engines.items():
                sz, hot = measure_binary_size(
                    path,
                    wasi_sdk=args.wasi_sdk,
                    binaryen_bin=args.binaryen,
                    inspect_hot_loop=(eng == "turbo-tjit"),
                )
                result["binary_size"][eng] = sz
                if hot is not None:
                    result["hot_loop_metrics"] = hot

        if "perf" in modes:
            result["runtimes"] = {}
            for rt in runtimes:
                if rt == "wasmtime" and not args.wasmtime:
                    continue
                if rt == "node" and not args.node:
                    continue
                rt_res: dict = {}
                if "v8" in suites and args.v8_dir:
                    rt_res["v8"] = {
                        eng: bench_v8(
                            rt,
                            path,
                            args.v8_dir,
                            args.runs,
                            wasmtime_bin=args.wasmtime or "",
                            node_bin=args.node or "",
                            node_runner=node_runner,
                            scratch_dir=scratch_dir,
                        )
                        for eng, path in engines.items()
                    }
                if "micro56" in suites:
                    rt_res["micro56"] = {
                        eng: bench_micro56(
                            rt,
                            path,
                            args.runs,
                            wasmtime_bin=args.wasmtime or "",
                            node_bin=args.node or "",
                            node_runner=node_runner,
                            scratch_dir=scratch_dir,
                        )
                        for eng, path in engines.items()
                    }
                if "jetstream11" in suites and args.jetstream_dir:
                    rt_res["jetstream11"] = {
                        eng: bench_jetstream11(
                            rt,
                            path,
                            args.jetstream_dir,
                            args.runs,
                            wasmtime_bin=args.wasmtime or "",
                            node_bin=args.node or "",
                            node_runner=node_runner,
                            scratch_dir=scratch_dir,
                        )
                        for eng, path in engines.items()
                    }
                result["runtimes"][rt] = rt_res

        if "memory" in modes:
            result["memory"] = measure_memory(
                engines,
                mem_workloads,
                v8_dir=args.v8_dir,
                jetstream_dir=args.jetstream_dir,
                wasmtime_bin=args.wasmtime,
                node_bin=args.node,
                node_runner=node_runner,
                scratch_dir=scratch_dir,
            )

    text = json.dumps(result, indent=2) + "\n"
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(text.encode("utf-8"))
        print(f"WROTE {args.out}")
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
