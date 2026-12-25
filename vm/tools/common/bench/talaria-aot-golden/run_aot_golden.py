#!/usr/bin/env python3
"""Talaria AOT Golden Benchmark Suite runner, gate verifier, and cross-suite bailout analyzer.

Compiles and benchmarks the 15-workload 5-quadrant Golden Suite across:
  - Module formats: ``cjs`` (``qjsc --aot -b -C -s``) and ``esm`` (``qjsc --aot -b -m -s``)
  - Execution modes: ``tvm_off``, ``tvm_tier_a``, ``tvm_tier_b``, ``tjit_off``, ``tjit_tbc``
  - Lifecycles: ``cold``, ``warm``, ``steady``

Aggregates ``--aot-stats`` JSON histograms across all workloads to surface general compiler
capabilities (bailout buckets affecting >= 3 distinct workloads) while enforcing bit-exact
output digests, zero steady-state ``body_deopts``, and No-Harm regression thresholds.
"""

from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
VM_ROOT = HERE.parents[3]
REPO_ROOT = VM_ROOT.parent
MANIFEST_PATH = HERE / "manifest.json"
BUILD_SCRIPT = HERE / "build_golden.mjs"

RESULT_RE = re.compile(
    r"GOLDEN_RESULT\s+slug=(\S+)\s+iters=(\d+)\s+run_ms=([0-9.]+)\s+total_ms=([0-9.]+)\s+digest=(\S+)"
)
STATS_RE = re.compile(r"\[Talaria v7 Stats \(qbc_tbc\)\]\s+aot_hits=(\d+)\s+deopt_hits=(\d+)")
DEOPT_RE = re.compile(
    r"\[Talaria v7 Deopt Breakdown\]\s+shell_deopts=(\d+)\s+body_deopts=(\d+)\s+prof_unbinds=(\d+)"
)

MODES = (
    ("tvm_off", {"QJS_BASELINE_JIT": "0", "TALARIA_DISABLE_AOT": "1"}),
    ("tvm_tier_a", {"QJS_BASELINE_JIT": "0", "TALARIA_TBC_INTERP_ONLY": "1"}),
    ("tvm_tier_b", {"QJS_BASELINE_JIT": "0"}),
    ("tjit_off", {"QJS_BASELINE_JIT": "1", "TALARIA_DISABLE_AOT": "1"}),
    ("tjit_tbc", {"QJS_BASELINE_JIT": "1"}),
)


def parse_args() -> argparse.Namespace:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--qjs", type=Path, required=True, help="Path to qjs binary")
    ap.add_argument("--qjsc", type=Path, required=True, help="Path to qjsc binary")
    ap.add_argument(
        "--work-dir",
        type=Path,
        default=REPO_ROOT / "build" / "talaria-aot-golden",
        help="Working directory for bundles, .qbc artifacts, and stats",
    )
    ap.add_argument("--npm-cache-dir", type=Path, default=None)
    ap.add_argument("--install", action="store_true", help="Install pinned npm deps if missing")
    ap.add_argument("--hermetic-only", action="store_true", help="Run only zero-dep workloads")
    ap.add_argument("--only", type=str, default="", help="Comma-separated workload slugs")
    ap.add_argument(
        "--formats",
        type=str,
        default="cjs,esm",
        help="Comma-separated module formats to evaluate: cjs,esm",
    )
    ap.add_argument(
        "--lifecycle",
        choices=("cold", "warm", "steady"),
        default="steady",
        help="Iteration profile from manifest.json",
    )
    ap.add_argument("--blocks", type=int, default=4, help="Alternating forward/reverse blocks")
    ap.add_argument("--cpu", type=int, default=1, help="CPU core index for taskset (-1 to disable)")
    ap.add_argument(
        "--skip-compile", action="store_true", help="Reuse precompiled .qbc artifacts in --work-dir"
    )
    ap.add_argument("--verify-only", action="store_true", help="Run 1-iter correctness + stats")
    ap.add_argument("--enforce-gates", action="store_true", help="Exit non-zero on gate violation")
    ap.add_argument("--out-json", type=Path, default=None)
    ap.add_argument("--out-md", type=Path, default=None)
    return ap.parse_args()


def pin_cmd(cmd: list[str], cpu: int) -> list[str]:
    if cpu >= 0 and shutil.which("taskset"):
        return ["taskset", "-c", str(cpu), *cmd]
    return cmd


def ensure_bundles(args: argparse.Namespace, slugs: list[str]) -> None:
    esm_dir = args.work_dir / "dist_esm"
    cjs_dir = args.work_dir / "dist_cjs"
    missing = [
        s
        for s in slugs
        if not (esm_dir / f"{s}.mjs").is_file() or not (cjs_dir / f"{s}.js").is_file()
    ]
    if not missing:
        return
    node = shutil.which("node")
    if not node:
        raise RuntimeError("node is required to bundle Golden Suite workloads")
    cmd = [node, str(BUILD_SCRIPT), "--work-dir", str(args.work_dir)]
    if args.npm_cache_dir:
        cmd.extend(["--npm-cache-dir", str(args.npm_cache_dir)])
    if args.install:
        cmd.append("--install")
    if args.hermetic_only:
        cmd.append("--hermetic-only")
    if args.only:
        cmd.extend(["--only", args.only])
    subprocess.run(cmd, check=True)


def compile_targets(
    qjsc: Path,
    work_dir: Path,
    slug: str,
    fmt: str,
    cpu: int,
    skip_compile: bool = False,
) -> dict:
    src = (
        (work_dir / "dist_cjs" / f"{slug}.js")
        if fmt == "cjs"
        else (work_dir / "dist_esm" / f"{slug}.mjs")
    )
    qbc_dir = work_dir / "qbc"
    stats_dir = work_dir / "aot_stats"
    qbc_dir.mkdir(parents=True, exist_ok=True)
    stats_dir.mkdir(parents=True, exist_ok=True)

    mode_flag = "-C" if fmt == "cjs" else "-m"
    base_qbc = qbc_dir / f"{slug}.{fmt}.base.qbc"
    aot_qbc = qbc_dir / f"{slug}.{fmt}.aot.qbc"
    stats_json = stats_dir / f"{slug}.{fmt}.stats.json"
    meta_json = stats_dir / f"{slug}.{fmt}.compile_meta.json"

    if skip_compile and base_qbc.is_file() and aot_qbc.is_file() and stats_json.is_file():
        base_sz = base_qbc.stat().st_size
        aot_sz = aot_qbc.stat().st_size
        compile_ms = (
            float(json.loads(meta_json.read_text(encoding="utf-8")).get("compile_ms", 0.0))
            if meta_json.is_file()
            else 0.0
        )
        aot_stats = json.loads(stats_json.read_text(encoding="utf-8"))
        return {
            "src_bytes": src.stat().st_size,
            "base_qbc": base_qbc,
            "aot_qbc": aot_qbc,
            "base_qbc_bytes": base_sz,
            "aot_qbc_bytes": aot_sz,
            "qbc_size_ratio": round(aot_sz / max(1, base_sz), 4),
            "compile_ms": round(compile_ms, 2),
            "aot_stats": aot_stats,
        }

    base_env = os.environ.copy()
    base_env["QJS_BASELINE_JIT"] = "0"
    subprocess.run(
        pin_cmd([str(qjsc), "-b", mode_flag, "-s", "-o", str(base_qbc), str(src)], cpu),
        env=base_env,
        check=True,
        capture_output=True,
        text=True,
    )

    aot_env = base_env.copy()
    aot_env["TALARIA_AOT_STATS_JSON"] = str(stats_json)
    t0 = time.perf_counter()
    subprocess.run(
        pin_cmd([str(qjsc), "--aot", "-b", mode_flag, "-s", "-o", str(aot_qbc), str(src)], cpu),
        env=aot_env,
        check=True,
        capture_output=True,
        text=True,
    )
    compile_ms = (time.perf_counter() - t0) * 1000.0
    meta_json.write_text(json.dumps({"compile_ms": round(compile_ms, 2)}), encoding="utf-8")

    base_sz = base_qbc.stat().st_size
    aot_sz = aot_qbc.stat().st_size
    aot_stats = json.loads(stats_json.read_text(encoding="utf-8")) if stats_json.is_file() else {}
    return {
        "src_bytes": src.stat().st_size,
        "base_qbc_bytes": base_sz,
        "aot_qbc_bytes": aot_sz,
        "qbc_size_ratio": round(aot_sz / max(1, base_sz), 4),
        "compile_ms": round(compile_ms, 2),
        "base_qbc": base_qbc,
        "aot_qbc": aot_qbc,
        "aot_stats": aot_stats,
    }


def run_once(qjs: Path, qbc_path: Path, iters: int, mode_env: dict[str, str], cpu: int) -> dict:
    env = os.environ.copy()
    env["TZ"] = "UTC"
    env.pop("TALARIA_DISABLE_AOT", None)
    env.pop("TALARIA_TBC_INTERP_ONLY", None)
    env["TALARIA_PRINT_STATS"] = "2"
    env.update(mode_env)

    t0 = time.perf_counter()
    proc = subprocess.run(
        pin_cmd([str(qjs), str(qbc_path), str(iters)], cpu),
        env=env,
        capture_output=True,
        text=True,
        check=True,
        timeout=30,
    )
    wall_ms = (time.perf_counter() - t0) * 1000.0
    m = RESULT_RE.search(proc.stdout)
    if not m:
        raise RuntimeError(
            f"Missing GOLDEN_RESULT in stdout of {qbc_path}:\n{proc.stdout}\n{proc.stderr}"
        )

    aot_hits = deopt_hits = shell_deopts = body_deopts = prof_unbinds = 0
    sm = STATS_RE.search(proc.stderr)
    if sm:
        aot_hits = int(sm.group(1))
        deopt_hits = int(sm.group(2))
    dm = DEOPT_RE.search(proc.stderr)
    if dm:
        shell_deopts = int(dm.group(1))
        body_deopts = int(dm.group(2))
        prof_unbinds = int(dm.group(3))

    return {
        "wall_ms": wall_ms,
        "run_ms": float(m.group(3)),
        "total_ms": float(m.group(4)),
        "digest": m.group(5),
        "aot_hits": aot_hits,
        "deopt_hits": deopt_hits,
        "shell_deopts": shell_deopts,
        "body_deopts": body_deopts,
        "prof_unbinds": prof_unbinds,
    }


def geomean(ratios: list[float]) -> float:
    valid = [r for r in ratios if r > 0.0]
    if not valid:
        return 1.0
    return math.exp(sum(math.log(r) for r in valid) / len(valid))


def aggregate_bailouts(compiled_records: list[dict], min_general_workloads: int) -> list[dict]:
    agg: dict[str, dict] = {}
    seen_stats_slugs: set[str] = set()
    for rec in compiled_records:
        slug = rec["slug"]
        # Count each workload once (preferring ESM or first format) to avoid 2x CJS+ESM inflation
        if slug in seen_stats_slugs:
            continue
        seen_stats_slugs.add(slug)
        st = rec.get("aot_stats") or {}
        for b in st.get("topBailoutBuckets", []):
            bname = b["bucket"]
            ent = agg.setdefault(
                bname,
                {
                    "bucket": bname,
                    "workloads": [],
                    "fns": 0,
                    "loopFns": 0,
                    "bytes": 0,
                    "weight": 0,
                },
            )
            if slug not in ent["workloads"]:
                ent["workloads"].append(slug)
            ent["fns"] += int(b.get("fns", 0))
            ent["loopFns"] += int(b.get("loopFns", 0))
            ent["bytes"] += int(b.get("bytes", 0))
            ent["weight"] += int(b.get("weight", 0))

    total_w = max(1, sum(v["weight"] for v in agg.values()))
    ranked = sorted(agg.values(), key=lambda x: (-x["weight"], -len(x["workloads"])))
    for r in ranked:
        r["workload_count"] = len(r["workloads"])
        r["share_pct"] = round(r["weight"] * 100.0 / total_w, 2)
        r["is_general_gap"] = r["workload_count"] >= min_general_workloads
    return ranked


def format_markdown_report(report: dict) -> str:
    lines: list[str] = []
    lines.append(
        f"# Talaria AOT Golden Suite Report (`lifecycle={report['lifecycle']}`, `blocks={report['blocks']}`)"
    )
    lines.append("")
    s = report["summary"]
    lines.append(
        f"- **Geomean Wall Speedup**: `TVM Tier-A = {s['geomean_tvm_tier_a']:.3f}x` | "
        f"`TVM Tier-B = {s['geomean_tvm_tier_b']:.3f}x` | "
        f"`TJIT + TBC = {s['geomean_tjit_tbc']:.3f}x`"
    )
    lines.append(
        f"- **Geomean Compute (`run_ms`) Speedup**: `TVM Tier-A = {s['geomean_run_tvm_tier_a']:.3f}x` | "
        f"`TVM Tier-B = {s['geomean_run_tvm_tier_b']:.3f}x` | "
        f"`TJIT + TBC = {s['geomean_run_tjit_tbc']:.3f}x`"
    )
    lines.append(
        f"- **Worst Single-Case Compute Delta**: `TVM Tier-B = {s['worst_tvm_tier_b_pct']:+.2f}%` | "
        f"`TJIT + TBC = {s['worst_tjit_tbc_pct']:+.2f}%` | "
        f"**Total `body_deopts` = `{s['total_body_deopts']}`** | "
        f"**Median `.qbc` Size Ratio = `{s['median_qbc_size_ratio']:.3f}x`**"
    )
    lines.append("")
    lines.append("## Per-Target Matrix (In-VM Compute `run_ms` Median)")
    lines.append("")
    lines.append(
        "| Workload | Fmt | Cov% | TVM OFF | TVM Tier-B | Delta | TJIT OFF | TJIT+TBC | Delta | Hits / BodyDeopt / Unbind |"
    )
    lines.append("| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :--- |")
    for r in report["results"]:
        m = r["modes"]
        lines.append(
            f"| `{r['slug']}` | `{r['format']}` | {r['hot_weighted_coverage_pct']:.1f}% | "
            f"{m['tvm_off']['run_med_ms']:.1f} | {m['tvm_tier_b']['run_med_ms']:.1f} | "
            f"{r['tvm_tier_b_delta_pct']:+.1f}% | "
            f"{m['tjit_off']['run_med_ms']:.1f} | {m['tjit_tbc']['run_med_ms']:.1f} | "
            f"{r['tjit_tbc_delta_pct']:+.1f}% | "
            f"`{m['tvm_tier_b']['aot_hits']}` / `{m['tvm_tier_b']['body_deopts']}` / `{m['tvm_tier_b']['prof_unbinds']}` |"
        )
    lines.append("")
    lines.append("## Cross-Suite Aggregated Bailout Leaderboard")
    lines.append("")
    lines.append("| # | Bailout Bucket | Scope | Workloads | LoopFns | Weighted | Share |")
    lines.append("| ---: | :--- | :--- | ---: | ---: | ---: | ---: |")
    for idx, b in enumerate(report["bailout_leaderboard"][:15], start=1):
        tag = "**GENERAL (>=3)**" if b["is_general_gap"] else "tail (<3)"
        lines.append(
            f"| {idx} | `{b['bucket']}` | {tag} | {b['workload_count']} | "
            f"{b['loopFns']} | {b['weight']} | {b['share_pct']:.1f}% |"
        )
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    args = parse_args()
    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    gates = manifest["gates"]
    only_set = {s.strip() for s in args.only.split(",") if s.strip()}
    fmts = [f.strip() for f in args.formats.split(",") if f.strip() in {"cjs", "esm"}]
    if not fmts:
        raise RuntimeError("No valid --formats selected (choose from cjs,esm)")

    selected = []
    for w in manifest["workloads"]:
        if only_set and w["slug"] not in only_set:
            continue
        if args.hermetic_only and not w.get("hermetic", False):
            continue
        selected.append(w)
    if not selected:
        raise RuntimeError("No workloads matched selection")

    ensure_bundles(args, [w["slug"] for w in selected])

    compiled_targets = []
    for w in selected:
        iters = 1 if args.verify_only else int(w[f"{args.lifecycle}_iters"])
        for fmt in fmts:
            cinfo = compile_targets(
                args.qjsc, args.work_dir, w["slug"], fmt, args.cpu, args.skip_compile
            )
            compiled_targets.append(
                {
                    "slug": w["slug"],
                    "quadrant": w["quadrant"],
                    "format": fmt,
                    "iters": iters,
                    **cinfo,
                }
            )

    blocks = 1 if args.verify_only else max(1, args.blocks)
    results = []
    gate_failures: list[str] = []

    for tgt in compiled_targets:
        if not args.verify_only and blocks >= 2:
            for _, m_env in MODES:
                run_once(args.qjs, tgt["aot_qbc"], tgt["iters"], m_env, args.cpu)
        samples: dict[str, list[dict]] = {m_name: [] for m_name, _ in MODES}
        for blk in range(blocks):
            ordered = MODES if (blk % 2 == 0) else tuple(reversed(MODES))
            for m_name, m_env in ordered:
                qbc_file = tgt["base_qbc"] if m_name in ("tvm_off", "tjit_off") else tgt["aot_qbc"]
                out = run_once(args.qjs, qbc_file, tgt["iters"], m_env, args.cpu)
                samples[m_name].append(out)

        digests = {s["digest"] for m_list in samples.values() for s in m_list}
        if len(digests) != 1:
            msg = f"Digest mismatch on {tgt['slug']} ({tgt['format']}): {digests}"
            gate_failures.append(msg)
            raise RuntimeError(msg)

        mode_summary = {}
        for m_name, _ in MODES:
            mlist = samples[m_name]
            last = mlist[-1]
            mode_summary[m_name] = {
                "wall_med_ms": round(statistics.median(x["wall_ms"] for x in mlist), 2),
                "wall_min_ms": round(min(x["wall_ms"] for x in mlist), 2),
                "run_med_ms": round(
                    statistics.mean(
                        sorted(x["run_ms"] for x in mlist)[1 : max(2, len(mlist) // 2 + 1)]
                    )
                    if len(mlist) >= 4
                    else statistics.median(x["run_ms"] for x in mlist),
                    2,
                ),
                "aot_hits": last["aot_hits"],
                "deopt_hits": last["deopt_hits"],
                "shell_deopts": last["shell_deopts"],
                "body_deopts": last["body_deopts"],
                "prof_unbinds": last["prof_unbinds"],
            }

        tvm_off_w = max(0.01, mode_summary["tvm_off"]["wall_med_ms"])
        tvm_a_w = max(0.01, mode_summary["tvm_tier_a"]["wall_med_ms"])
        tvm_b_w = max(0.01, mode_summary["tvm_tier_b"]["wall_med_ms"])
        tjit_off_w = max(0.01, mode_summary["tjit_off"]["wall_med_ms"])
        tjit_tbc_w = max(0.01, mode_summary["tjit_tbc"]["wall_med_ms"])

        tvm_off_r = max(0.01, mode_summary["tvm_off"]["run_med_ms"])
        tvm_a_r = max(0.01, mode_summary["tvm_tier_a"]["run_med_ms"])
        tvm_b_r = max(0.01, mode_summary["tvm_tier_b"]["run_med_ms"])
        tjit_off_r = max(0.01, mode_summary["tjit_off"]["run_med_ms"])
        tjit_tbc_r = max(0.01, mode_summary["tjit_tbc"]["run_med_ms"])

        tvm_b_delta = (tvm_off_r - tvm_b_r) * 100.0 / tvm_off_r
        tjit_delta = (tjit_off_r - tjit_tbc_r) * 100.0 / tjit_off_r
        cov = float(tgt["aot_stats"].get("hotWeightedCoveragePct", 0.0))

        body_d = mode_summary["tvm_tier_b"]["body_deopts"] + mode_summary["tjit_tbc"]["body_deopts"]
        if args.lifecycle == "steady" and body_d > gates["steady_max_body_deopts"]:
            gate_failures.append(
                f"{tgt['slug']} ({tgt['format']}) steady body_deopts={body_d} > {gates['steady_max_body_deopts']}"
            )
        if not args.verify_only:
            noise_ms = float(gates.get("noise_floor_ms", 1.25))
            if (
                tvm_b_delta < gates["max_single_regression_pct"]
                and (tvm_b_r - tvm_off_r) > noise_ms
            ):
                gate_failures.append(
                    f"{tgt['slug']} ({tgt['format']}) TVM Tier-B run delta {tvm_b_delta:+.2f}% ({tvm_off_r:.1f}->{tvm_b_r:.1f}ms) < {gates['max_single_regression_pct']}%"
                )
            if (
                tjit_delta < gates["max_single_regression_pct"]
                and (tjit_tbc_r - tjit_off_r) > noise_ms
            ):
                gate_failures.append(
                    f"{tgt['slug']} ({tgt['format']}) TJIT+TBC run delta {tjit_delta:+.2f}% ({tjit_off_r:.1f}->{tjit_tbc_r:.1f}ms) < {gates['max_single_regression_pct']}%"
                )

        rec = {
            "slug": tgt["slug"],
            "quadrant": tgt["quadrant"],
            "format": tgt["format"],
            "iters": tgt["iters"],
            "digest": next(iter(digests)),
            "src_bytes": tgt["src_bytes"],
            "base_qbc_bytes": tgt["base_qbc_bytes"],
            "aot_qbc_bytes": tgt["aot_qbc_bytes"],
            "qbc_size_ratio": tgt["qbc_size_ratio"],
            "compile_ms": tgt["compile_ms"],
            "hot_weighted_coverage_pct": cov,
            "tvm_tier_a_speedup": round(tvm_off_w / tvm_a_w, 4),
            "tvm_tier_b_speedup": round(tvm_off_w / tvm_b_w, 4),
            "tjit_tbc_speedup": round(tjit_off_w / tjit_tbc_w, 4),
            "run_tvm_tier_a_speedup": round(tvm_off_r / tvm_a_r, 4),
            "run_tvm_tier_b_speedup": round(tvm_off_r / tvm_b_r, 4),
            "run_tjit_tbc_speedup": round(tjit_off_r / tjit_tbc_r, 4),
            "tvm_tier_b_delta_pct": round(tvm_b_delta, 2),
            "tjit_tbc_delta_pct": round(tjit_delta, 2),
            "modes": mode_summary,
        }
        results.append(rec)
        print(
            f"[Golden] {rec['slug']:18s} ({rec['format']}) cov={cov:5.1f}% | "
            f"TVM: {tvm_off_r:6.1f} -> {tvm_b_r:6.1f} ms ({tvm_b_delta:+5.1f}%) | "
            f"TJIT: {tjit_off_r:6.1f} -> {tjit_tbc_r:6.1f} ms ({tjit_delta:+5.1f}%) | "
            f"hits={mode_summary['tvm_tier_b']['aot_hits']} body_deopt={body_d}"
        )

    leaderboard = aggregate_bailouts(compiled_targets, int(gates["min_general_gap_workloads"]))
    summary = {
        "targets_evaluated": len(results),
        "geomean_tvm_tier_a": round(geomean([r["tvm_tier_a_speedup"] for r in results]), 4),
        "geomean_tvm_tier_b": round(geomean([r["tvm_tier_b_speedup"] for r in results]), 4),
        "geomean_tjit_tbc": round(geomean([r["tjit_tbc_speedup"] for r in results]), 4),
        "geomean_run_tvm_tier_a": round(geomean([r["run_tvm_tier_a_speedup"] for r in results]), 4),
        "geomean_run_tvm_tier_b": round(geomean([r["run_tvm_tier_b_speedup"] for r in results]), 4),
        "geomean_run_tjit_tbc": round(geomean([r["run_tjit_tbc_speedup"] for r in results]), 4),
        "worst_tvm_tier_b_pct": min(r["tvm_tier_b_delta_pct"] for r in results),
        "worst_tjit_tbc_pct": min(r["tjit_tbc_delta_pct"] for r in results),
        "total_body_deopts": sum(
            r["modes"]["tvm_tier_b"]["body_deopts"] + r["modes"]["tjit_tbc"]["body_deopts"]
            for r in results
        ),
        "median_qbc_size_ratio": round(statistics.median(r["qbc_size_ratio"] for r in results), 4),
        "gate_failures": gate_failures,
    }

    report = {
        "suite": manifest["suite"],
        "lifecycle": "verify" if args.verify_only else args.lifecycle,
        "blocks": blocks,
        "summary": summary,
        "results": results,
        "bailout_leaderboard": leaderboard,
    }

    md_text = format_markdown_report(report)
    print("\n" + md_text)

    if args.out_json:
        args.out_json.parent.mkdir(parents=True, exist_ok=True)
        args.out_json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if args.out_md:
        args.out_md.parent.mkdir(parents=True, exist_ok=True)
        args.out_md.write_text(md_text, encoding="utf-8")

    if args.enforce_gates and gate_failures:
        print("GOLDEN_GATE_FAILED:\n  - " + "\n  - ".join(gate_failures), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
