#!/usr/bin/env python3
"""Differential correctness & multi-engine same-host benchmark for 100 real-world npm libraries.

Supports both Native 5-way engines (QuickJS-Turbo TJIT, QuickJS-Turbo TVM, QuickJS-Turbo PORTABLE,
Bellard QuickJS latest, QuickJS-NG latest) and WebAssembly WASI 4-way engines (WASM32_TURBO
TVM+WJIT, WASM PORTABLE+WJIT, WASI Bellard QuickJS, WASI QuickJS-NG) executed via Wasmtime
and/or Node.js node:wasi. Node.js is used solely as the differential correctness oracle and
optional WASI host (Node --jitless is excluded from timed runs).
"""

from __future__ import annotations

import argparse
from collections import defaultdict
import ctypes
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[4]
MANIFEST = json.loads((HERE / "manifest.json").read_text(encoding="utf-8"))
WASI_NODE_RUNNER = HERE / "run_wasi_node.mjs"

ENGINE_LABELS = {
    "turbo_tjit": "Turbo TJIT",
    "turbo_tvm": "Turbo TVM",
    "portable": "Turbo PORTABLE",
    "bellard": "Bellard QuickJS",
    "ng": "QuickJS-NG",
    "wasm_wt_turbo_tjit": "WASM Turbo TVM+WJIT (WT)",
    "wasm_wt_portable": "WASM PORTABLE+WJIT (WT)",
    "wasm_wt_bellard": "WASI Bellard (WT)",
    "wasm_wt_ng": "WASI QuickJS-NG (WT)",
    "wasm_nv_turbo_tjit": "WASM Turbo TVM+WJIT (Node)",
    "wasm_nv_portable": "WASM PORTABLE+WJIT (Node)",
    "wasm_nv_bellard": "WASI Bellard (Node)",
    "wasm_nv_ng": "WASI QuickJS-NG (Node)",
}


def _win32_query_peak_rss_kib(handle: int) -> float | None:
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

    counters = ProcessMemoryCountersEx()
    counters.cb = ctypes.sizeof(counters)
    ok = ctypes.windll.psapi.GetProcessMemoryInfo(  # type: ignore[attr-defined]
        ctypes.c_void_p(handle), ctypes.byref(counters), counters.cb
    )
    if not ok:
        return None
    return counters.PeakWorkingSetSize / 1024.0


def run_bundle(
    cmd: list[str],
    cpu: int | None,
    timeout_s: float,
    env: dict[str, str] | None = None,
) -> dict:
    is_win = sys.platform.startswith("win")
    full_cmd = (
        ["taskset", "-c", str(cpu)]
        if (not is_win and cpu is not None and shutil.which("taskset"))
        else []
    ) + cmd
    t0 = time.monotonic()
    proc = subprocess.Popen(
        full_cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=env,
    )
    rss_kib = None
    try:
        if is_win:
            handle = int(proc._handle)  # type: ignore[attr-defined]
            if cpu is not None:
                ctypes.windll.kernel32.SetProcessAffinityMask(  # type: ignore[attr-defined]
                    ctypes.c_void_p(handle), ctypes.c_size_t(1 << cpu)
                )
            stdout, stderr = proc.communicate(timeout=timeout_s)
            rc = proc.returncode
            rss_kib = _win32_query_peak_rss_kib(handle)
        elif hasattr(os, "wait4"):
            deadline = t0 + timeout_s
            while True:
                pid, status, rusage = os.wait4(proc.pid, os.WNOHANG)
                if pid != 0:
                    rc = os.waitstatus_to_exitcode(status)
                    rss_kib = (
                        float(rusage.ru_maxrss) / 1024.0
                        if sys.platform == "darwin"
                        else float(rusage.ru_maxrss)
                    )
                    stdout = proc.stdout.read() if proc.stdout else ""
                    stderr = proc.stderr.read() if proc.stderr else ""
                    proc.returncode = rc
                    break
                if time.monotonic() > deadline:
                    proc.kill()
                    os.wait4(proc.pid, 0)
                    return {"ok": False, "err": f"timeout>{timeout_s}s"}
                time.sleep(0.002)
        else:
            stdout, stderr = proc.communicate(timeout=timeout_s)
            rc = proc.returncode
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.communicate()
        return {"ok": False, "err": f"timeout>{timeout_s}s"}

    wall_ms = (time.monotonic() - t0) * 1000.0
    if rc != 0:
        err_line = (stderr.strip() or stdout.strip()).splitlines()[-3:]
        return {"ok": False, "rc": rc, "err": " | ".join(err_line)[:400]}

    payload = None
    for line in stdout.splitlines():
        if line.startswith("RW_RESULT "):
            payload = json.loads(line[len("RW_RESULT ") :])
            break
    if payload is None:
        return {"ok": False, "err": f"missing RW_RESULT marker: {stdout[:200]}"}

    payload["ok"] = True
    payload["wall_ms"] = round(wall_ms, 3)
    if rss_kib is not None:
        payload["rss_kib"] = rss_kib
    return payload


def engine_cmd(
    engine_id: str,
    spec: dict[str, str],
    bundle: Path,
    dist_dir: Path,
) -> list[str]:
    kind = spec["kind"]
    if kind == "node_oracle":
        return [spec["bin"], str(bundle)]
    if kind == "native_qjs":
        return [spec["bin"], "-m", str(bundle)]
    if kind == "wasm_wasmtime":
        env_flags = [
            f"--env={k}={os.environ[k]}"
            for k in (
                "QJS_WASM_JIT",
                "QJS_WASM_JIT_LAYER",
                "QJS_WASM_JIT_HOT",
                "QJS_WASM_JIT_ALL",
            )
            if k in os.environ
        ]
        return [
            spec["runtime"],
            *env_flags,
            f"--dir={dist_dir}::/dist",
            spec["wasm"],
            "-m",
            f"/dist/{bundle.name}",
        ]
    if kind == "wasm_node":
        return [spec["runtime"], str(WASI_NODE_RUNNER), spec["wasm"], str(dist_dir), bundle.name]
    raise ValueError(f"Unsupported engine spec kind {kind!r} for {engine_id}")


def geomean(vals: list[float]) -> float:
    pos = [v for v in vals if v > 0 and math.isfinite(v)]
    if not pos:
        return 0.0
    return math.exp(sum(math.log(v) for v in pos) / len(pos))


def _ratio_geomean(rows: list[dict], base_eid: str, peer_eid: str) -> float:
    ratios = [
        r["medians"][peer_eid]["body_ms"] / r["medians"][base_eid]["body_ms"]
        for r in rows
        if base_eid in r["medians"]
        and peer_eid in r["medians"]
        and r["medians"][base_eid]["body_ms"] > 0
    ]
    return round(geomean(ratios), 3) if ratios else 0.0


def _win_counts(rows: list[dict], base_eid: str, peer_eid: str) -> tuple[int, int]:
    wins = 0
    total = 0
    for r in rows:
        if base_eid in r["medians"] and peer_eid in r["medians"]:
            total += 1
            if r["medians"][base_eid]["body_ms"] < r["medians"][peer_eid]["body_ms"]:
                wins += 1
    return wins, total


def write_markdown(summary: dict, out_path: Path) -> None:
    engines = summary["engine_order"]
    ov = summary["overall"]
    lines = [
        "# Real-World npm 100-Library Correctness & Performance Report",
        "",
        f"- **Date**: `{summary['date']}`",
        f"- **Packages verified (exact digest match vs Node.js oracle)**: **{summary['verified_count']}/{summary['total_packages']}**",
        f"- **Blocks**: `{summary['blocks']}` alternating forward/reverse · **CPU pin**: `{summary['cpu']}` · **TZ**: `{summary.get('tz', 'host')}`",
        "",
        "## Overall 100-Package Geometric Mean",
        "",
        "| Metric | " + " | ".join(ENGINE_LABELS.get(e, e) for e in engines) + " |",
        "| --- | " + " | ".join("---:" for _ in engines) + " |",
    ]

    def fmt_ms(eid: str) -> str:
        v = ov["body_ms_geomean"].get(eid)
        return f"{v:.2f} ms" if v else "—"

    def fmt_rss(eid: str) -> str:
        v = ov["rss_mib_median"].get(eid)
        return f"{v:.1f} MiB" if v else "—"

    lines.append(
        "| **Body Time Geomean ↓** | " + " | ".join(f"**{fmt_ms(e)}**" for e in engines) + " |"
    )
    lines.append("| **Median Peak RSS ↓** | " + " | ".join(fmt_rss(e) for e in engines) + " |")

    if "turbo_tjit" in engines:
        ratios = ov["turbo_speedup_geomean"]
        cells = [
            "**1.00×**"
            if e == "turbo_tjit"
            else (f"**{ratios[e]:.2f}×**" if ratios.get(e) else "—")
            for e in engines
        ]
        lines.append("| **Native Turbo TJIT Speedup ↑** | " + " | ".join(cells) + " |")
    if "wasm_wt_turbo_tjit" in engines:
        ratios = ov.get("wasm_wt_speedup_geomean", {})
        cells = [
            "**1.00×**"
            if e == "wasm_wt_turbo_tjit"
            else (f"**{ratios[e]:.2f}×**" if ratios.get(e) else "—")
            for e in engines
        ]
        lines.append("| **WASM Turbo WJIT (WT) Speedup ↑** | " + " | ".join(cells) + " |")
    if "wasm_nv_turbo_tjit" in engines:
        ratios = ov.get("wasm_nv_speedup_geomean", {})
        cells = [
            "**1.00×**"
            if e == "wasm_nv_turbo_tjit"
            else (f"**{ratios[e]:.2f}×**" if ratios.get(e) else "—")
            for e in engines
        ]
        lines.append("| **WASM Turbo WJIT (Node) Speedup ↑** | " + " | ".join(cells) + " |")

    lines += [
        "",
        "## 12-Category Geometric Mean Summary (body_ms ↓)",
        "",
        "| Category | N | " + " | ".join(ENGINE_LABELS.get(e, e) for e in engines) + " |",
        "| --- | ---: | " + " | ".join("---:" for _ in engines) + " |",
    ]
    for cat, c in summary["categories"].items():
        gm = c["body_ms_geomean"]
        cells = [f"{gm[e]:.2f}" if gm.get(e) else "—" for e in engines]
        lines.append(f"| {cat} | {c['count']} | " + " | ".join(cells) + " |")

    lines += [
        "",
        "## Per-Package Results (All Packages)",
        "",
        "| # | Package | Category | Match | "
        + " | ".join(ENGINE_LABELS.get(e, e) for e in engines)
        + " |",
        "| ---: | --- | --- | :---: | " + " | ".join("---:" for _ in engines) + " |",
    ]
    for row in summary["packages"]:
        m = row["medians"]
        cells = [f"{m[e]['body_ms']:.2f}" if e in m else "—" for e in engines]
        mark = "PASS" if row["digest_match"] else "FAIL"
        lines.append(
            f"| {row['id']} | `{row['name']}` | {row['category']} | {mark} | "
            + " | ".join(cells)
            + " |"
        )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--work-dir", type=Path, default=REPO_ROOT / "build" / "realworld-npm100")
    ap.add_argument(
        "--turbo-tjit",
        "--turbo",
        dest="turbo_tjit",
        default="",
        help="Path to Native QuickJS-Turbo TJIT qjs binary",
    )
    ap.add_argument(
        "--turbo-tvm", default="", help="Path to Native QuickJS-Turbo TVM (no JIT) qjs binary"
    )
    ap.add_argument("--portable", default="", help="Path to Native Turbo PORTABLE qjs binary")
    ap.add_argument(
        "--bellard", default="", help="Path to Native Bellard QuickJS latest qjs binary"
    )
    ap.add_argument("--ng", default="", help="Path to Native QuickJS-NG latest qjs binary")
    ap.add_argument(
        "--node",
        required=True,
        help="Path to Node.js binary (differential oracle / WASI host only)",
    )
    ap.add_argument(
        "--wasm-turbo-tjit",
        "--wasm-turbo",
        dest="wasm_turbo_tjit",
        default="",
        help="Path to WASM32_TURBO (TVM+WJIT) qjs.wasm",
    )
    ap.add_argument("--wasm-portable", default="", help="Path to WASM PORTABLE+WJIT qjs.wasm")
    ap.add_argument(
        "--wasm-bellard", default="", help="Path to WASI Bellard QuickJS latest qjs.wasm"
    )
    ap.add_argument("--wasm-ng", default="", help="Path to WASI QuickJS-NG latest qjs.wasm")
    ap.add_argument("--wasmtime", default="", help="Path to Wasmtime CLI binary")
    ap.add_argument(
        "--wasm-node",
        default="",
        help="Path to Node.js binary for WASI execution (defaults to --node)",
    )
    ap.add_argument(
        "--wasm-runtimes",
        default="wasmtime,node",
        help="Comma list of WASI runtimes to run: wasmtime,node (default: wasmtime,node)",
    )
    ap.add_argument(
        "--tz",
        default="auto",
        help="TZ env override (default: auto -> UTC when WASI engines are enabled, else host TZ)",
    )
    ap.add_argument("--cpu", type=int, default=2, help="CPU core for taskset pinning")
    ap.add_argument("--blocks", type=int, default=2, help="Number of alternating blocks")
    ap.add_argument("--timeout", type=float, default=30.0, help="Per-run timeout in seconds")
    ap.add_argument(
        "--verify-only", action="store_true", help="Only run differential correctness check"
    )
    ap.add_argument("--only", default="", help="Comma-separated slug filter")
    ap.add_argument("--out-json", type=Path, default=None)
    ap.add_argument("--out-md", type=Path, default=None)
    args = ap.parse_args(argv)
    if args.blocks < 1:
        ap.error("--blocks must be >= 1")

    dist_dir = args.work_dir / "dist"
    only_set = {s.strip() for s in args.only.split(",") if s.strip()} if args.only else None
    packages = [p for p in MANIFEST["packages"] if not only_set or p["slug"] in only_set]

    wasm_map = [
        ("turbo_tjit", args.wasm_turbo_tjit),
        ("portable", args.wasm_portable),
        ("bellard", args.wasm_bellard),
        ("ng", args.wasm_ng),
    ]
    wasm_enabled = any(bool(p) for _, p in wasm_map)
    wasm_runtimes = [r.strip() for r in args.wasm_runtimes.split(",") if r.strip()]

    engines: dict[str, dict[str, str]] = {}
    if args.turbo_tjit:
        engines["turbo_tjit"] = {"kind": "native_qjs", "bin": args.turbo_tjit}
    if args.turbo_tvm:
        engines["turbo_tvm"] = {"kind": "native_qjs", "bin": args.turbo_tvm}
    if args.portable:
        engines["portable"] = {"kind": "native_qjs", "bin": args.portable}
    if args.bellard:
        engines["bellard"] = {"kind": "native_qjs", "bin": args.bellard}
    if args.ng:
        engines["ng"] = {"kind": "native_qjs", "bin": args.ng}

    if wasm_enabled:
        if "wasmtime" in wasm_runtimes and args.wasmtime:
            for suffix, wasm_path in wasm_map:
                if wasm_path:
                    engines[f"wasm_wt_{suffix}"] = {
                        "kind": "wasm_wasmtime",
                        "runtime": args.wasmtime,
                        "wasm": wasm_path,
                    }
        if "node" in wasm_runtimes:
            wasm_node = args.wasm_node or args.node
            for suffix, wasm_path in wasm_map:
                if wasm_path:
                    engines[f"wasm_nv_{suffix}"] = {
                        "kind": "wasm_node",
                        "runtime": wasm_node,
                        "wasm": wasm_path,
                    }

    if not engines:
        ap.error("Provide at least one engine (--turbo / --wasm-turbo / etc.)")

    run_env = os.environ.copy()
    tz_effective = args.tz
    if tz_effective == "auto":
        tz_effective = "UTC" if wasm_enabled else "host"
    if tz_effective != "host":
        run_env["TZ"] = tz_effective

    oracle_spec = {"kind": "node_oracle", "bin": args.node}
    primary_eids = [
        e
        for e in (
            "turbo_tjit",
            "turbo_tvm",
            "wasm_wt_turbo_tjit",
            "wasm_nv_turbo_tjit",
        )
        if e in engines
    ]
    if not primary_eids:
        primary_eids = list(engines.keys())
    verify_eids = primary_eids if not args.verify_only else list(engines.keys())

    # Step 1: Differential correctness check (Node oracle vs configured Turbo / requested engines)
    oracle_digests: dict[str, str] = {}
    precheck_failed_slugs: set[str] = set()
    failures: list[tuple[str, str, str]] = []
    primary_failures: list[tuple[str, str, str]] = []
    peer_failures: list[tuple[str, str, str]] = []

    print(
        f"=== Step 1: Differential Correctness ({len(packages)} packages, TZ={tz_effective}) ===",
        flush=True,
    )
    for pkg in packages:
        bundle = dist_dir / f"{pkg['slug']}.mjs"
        if not bundle.exists():
            failures.append((pkg["name"], "bundle", f"missing {bundle}"))
            primary_failures.append((pkg["name"], "bundle", f"missing {bundle}"))
            continue
        res_node = run_bundle(
            engine_cmd("node_oracle", oracle_spec, bundle, dist_dir),
            args.cpu,
            args.timeout,
            env=run_env,
        )
        if not res_node["ok"]:
            failures.append((pkg["name"], "node_oracle", res_node["err"]))
            primary_failures.append((pkg["name"], "node_oracle", res_node["err"]))
            print(f"  FAIL [node]  {pkg['name']}: {res_node['err']}", flush=True)
            continue
        oracle_digests[pkg["slug"]] = res_node["digest"]

        for eid in verify_eids:
            res = run_bundle(
                engine_cmd(eid, engines[eid], bundle, dist_dir),
                args.cpu,
                args.timeout,
                env=run_env,
            )
            if not res["ok"]:
                failures.append((pkg["name"], eid, res["err"]))
                if eid in primary_eids:
                    precheck_failed_slugs.add(pkg["slug"])
                    primary_failures.append((pkg["name"], eid, res["err"]))
                print(f"  FAIL [{eid}] {pkg['name']}: {res['err']}", flush=True)
            elif res["digest"] != res_node["digest"]:
                msg = f"digest mismatch: {eid}={res['digest']!r} != node={res_node['digest']!r}"
                failures.append((pkg["name"], eid, msg))
                if eid in primary_eids:
                    precheck_failed_slugs.add(pkg["slug"])
                    primary_failures.append((pkg["name"], eid, msg))
                print(f"  DIFF [{eid}] {pkg['name']}: {msg}", flush=True)

    passed = len(packages) - len({f[0] for f in primary_failures})
    print(
        f"CORRECTNESS: {passed}/{len(packages)} exact digest match ({', '.join(primary_eids) or 'engines'} == node)",
        flush=True,
    )
    if failures:
        for pkg_name, eng, err in failures:
            print(f"  FAIL_SUMMARY {pkg_name} [{eng}]: {err}", file=sys.stderr)
        if args.verify_only:
            return 1

    if args.verify_only:
        return 0

    # Step 2: Alternating-block multi-engine benchmark
    engine_order = list(engines.keys())
    samples: dict[str, dict[str, list[dict]]] = {
        p["slug"]: {eid: [] for eid in engine_order} for p in packages
    }
    print(
        f"=== Step 2: {len(engine_order)}-Engine Benchmark ({len(packages)} pkgs x {args.blocks} blocks, CPU {args.cpu}, TZ={tz_effective}) ===",
        flush=True,
    )
    for blk in range(args.blocks):
        order = engine_order if blk % 2 == 0 else list(reversed(engine_order))
        print(f"  Block {blk + 1}/{args.blocks}: order={order}", flush=True)
        for pkg in packages:
            slug = pkg["slug"]
            if slug not in oracle_digests:
                continue
            bundle = dist_dir / f"{slug}.mjs"
            for eid in order:
                res = run_bundle(
                    engine_cmd(eid, engines[eid], bundle, dist_dir),
                    args.cpu,
                    args.timeout,
                    env=run_env,
                )
                if not res["ok"]:
                    msg = f"blk {blk + 1}/{args.blocks}: {res['err']}"
                    if eid in primary_eids:
                        primary_failures.append((pkg["name"], eid, msg))
                        print(f"    FAIL [{eid}] {pkg['name']} {msg}", flush=True)
                    else:
                        peer_failures.append((pkg["name"], eid, msg))
                        print(f"    WARN [{eid}] {pkg['name']} {msg}", flush=True)
                    continue
                if res["digest"] != oracle_digests[slug]:
                    msg = f"blk {blk + 1}/{args.blocks}: digest mismatch {res['digest']!r} != {oracle_digests[slug]!r}"
                    if eid in primary_eids:
                        primary_failures.append((pkg["name"], eid, msg))
                        print(f"    FAIL [{eid}] {pkg['name']} {msg}", flush=True)
                    else:
                        peer_failures.append((pkg["name"], eid, msg))
                        print(f"    DIFF [{eid}] {pkg['name']} {msg}", flush=True)
                    continue
                samples[slug][eid].append(res)

    # Aggregate medians & geometric means
    pkg_rows = []
    by_cat: dict[str, list[dict]] = defaultdict(list)
    for pkg in packages:
        slug = pkg["slug"]
        medians = {}
        primary_match = (slug in oracle_digests) and (slug not in precheck_failed_slugs)
        for eid in engine_order:
            runs = samples[slug][eid]
            if eid in primary_eids and len(runs) != args.blocks:
                primary_match = False
                primary_failures.append(
                    (
                        pkg["name"],
                        eid,
                        f"incomplete timed blocks: {len(runs)}/{args.blocks}",
                    )
                )
            if not runs:
                continue
            medians[eid] = {
                "body_ms": round(statistics.median(r["body_ms"] for r in runs), 3),
                "load_ms": round(statistics.median(r["load_ms"] for r in runs), 3),
                "wall_ms": round(statistics.median(r["wall_ms"] for r in runs), 3),
                "rss_mib": round(statistics.median(r.get("rss_kib", 0) for r in runs) / 1024.0, 2),
                "blocks": len(runs),
            }
        row = {
            "id": pkg["id"],
            "slug": slug,
            "name": pkg["name"],
            "version": pkg["version"],
            "category": pkg["category"],
            "shim": pkg["shim"],
            "digest": oracle_digests.get(slug, ""),
            "digest_match": primary_match,
            "medians": medians,
        }
        pkg_rows.append(row)
        by_cat[pkg["category"]].append(row)

    def agg_group(rows: list[dict]) -> dict:
        body_gm = {}
        rss_med = {}
        completed = {}
        for eid in engine_order:
            vals = [r["medians"][eid]["body_ms"] for r in rows if eid in r["medians"]]
            body_gm[eid] = round(geomean(vals), 3)
            completed[eid] = len(vals)
            rss_vals = [
                r["medians"][eid]["rss_mib"]
                for r in rows
                if eid in r["medians"] and r["medians"][eid]["rss_mib"] > 0
            ]
            rss_med[eid] = round(statistics.median(rss_vals), 2) if rss_vals else 0.0

        speedup_gm = {}
        wins = {}
        if "turbo_tjit" in engine_order:
            for peer in engine_order:
                if peer == "turbo_tjit":
                    continue
                speedup_gm[peer] = _ratio_geomean(rows, "turbo_tjit", peer)
                wins[peer] = list(_win_counts(rows, "turbo_tjit", peer))

        wasm_wt_speedup = {}
        wasm_wt_wins = {}
        if "wasm_wt_turbo_tjit" in engine_order:
            for peer in engine_order:
                if peer == "wasm_wt_turbo_tjit":
                    continue
                wasm_wt_speedup[peer] = _ratio_geomean(rows, "wasm_wt_turbo_tjit", peer)
                wasm_wt_wins[peer] = list(_win_counts(rows, "wasm_wt_turbo_tjit", peer))

        wasm_nv_speedup = {}
        wasm_nv_wins = {}
        if "wasm_nv_turbo_tjit" in engine_order:
            for peer in engine_order:
                if peer == "wasm_nv_turbo_tjit":
                    continue
                wasm_nv_speedup[peer] = _ratio_geomean(rows, "wasm_nv_turbo_tjit", peer)
                wasm_nv_wins[peer] = list(_win_counts(rows, "wasm_nv_turbo_tjit", peer))

        return {
            "count": len(rows),
            "completed": completed,
            "body_ms_geomean": body_gm,
            "rss_mib_median": rss_med,
            "turbo_speedup_geomean": speedup_gm,
            "turbo_wins": wins,
            "wasm_wt_speedup_geomean": wasm_wt_speedup,
            "wasm_wt_wins": wasm_wt_wins,
            "wasm_nv_speedup_geomean": wasm_nv_speedup,
            "wasm_nv_wins": wasm_nv_wins,
        }

    summary = {
        "schema": 2,
        "date": time.strftime("%Y-%m-%d"),
        "tz": tz_effective,
        "cpu": args.cpu,
        "blocks": args.blocks,
        "engine_order": engine_order,
        "primary_engines": primary_eids,
        "total_packages": len(packages),
        "verified_count": sum(1 for r in pkg_rows if r["digest_match"]),
        "primary_failures": [
            {"package": p, "engine": e, "error": err} for p, e, err in primary_failures
        ],
        "peer_failures": [{"package": p, "engine": e, "error": err} for p, e, err in peer_failures],
        "overall": agg_group(pkg_rows),
        "categories": {cat: agg_group(rows) for cat, rows in by_cat.items()},
        "packages": pkg_rows,
    }

    if args.out_json:
        args.out_json.parent.mkdir(parents=True, exist_ok=True)
        with args.out_json.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(json.dumps(summary, indent=2, ensure_ascii=False) + "\n")
    if args.out_md:
        write_markdown(summary, args.out_md)

    if primary_failures:
        for pkg_name, eng, err in primary_failures:
            print(f"  FAIL_SUMMARY {pkg_name} [{eng}]: {err}", file=sys.stderr)

    ov = summary["overall"]
    parts = [f"DONE {summary['verified_count']}/{summary['total_packages']} verified"]
    if "turbo_tjit" in engine_order:
        parts.append(
            f"Native Turbo TJIT={ov['body_ms_geomean'].get('turbo_tjit', 0):.2f}ms "
            f"(vs TVM={ov['turbo_speedup_geomean'].get('turbo_tvm', 0):.2f}x, "
            f"PORT={ov['turbo_speedup_geomean'].get('portable', 0):.2f}x, "
            f"Bel={ov['turbo_speedup_geomean'].get('bellard', 0):.2f}x, "
            f"NG={ov['turbo_speedup_geomean'].get('ng', 0):.2f}x)"
        )
    if "wasm_wt_turbo_tjit" in engine_order:
        sp = ov["wasm_wt_speedup_geomean"]
        parts.append(
            f"WASM WT TVM+WJIT={ov['body_ms_geomean'].get('wasm_wt_turbo_tjit', 0):.2f}ms "
            f"(vs PORT+WJIT={sp.get('wasm_wt_portable', 0):.2f}x, "
            f"Bel={sp.get('wasm_wt_bellard', 0):.2f}x, "
            f"NG={sp.get('wasm_wt_ng', 0):.2f}x)"
        )
    if "wasm_nv_turbo_tjit" in engine_order:
        sp = ov["wasm_nv_speedup_geomean"]
        parts.append(
            f"WASM Node TVM+WJIT={ov['body_ms_geomean'].get('wasm_nv_turbo_tjit', 0):.2f}ms "
            f"(vs PORT+WJIT={sp.get('wasm_nv_portable', 0):.2f}x, "
            f"Bel={sp.get('wasm_nv_bellard', 0):.2f}x, "
            f"NG={sp.get('wasm_nv_ng', 0):.2f}x)"
        )
    print(" | ".join(parts), flush=True)
    return 0 if not primary_failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
