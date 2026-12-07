#!/usr/bin/env python3
"""Differential correctness & 4-engine same-host benchmark for 100 real-world npm libraries.

Compares QuickJS-Turbo against unmodified QuickJS-NG 0.17.0, Bellard QuickJS, and
Node --jitless on 100 curated Pure JS/TS libraries bundled via build_bundles.mjs.
"""

from __future__ import annotations

import argparse
from collections import defaultdict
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


def run_bundle(cmd: list[str], cpu: int | None, timeout_s: float) -> dict:
    full_cmd = (
        ["taskset", "-c", str(cpu)] if (cpu is not None and shutil.which("taskset")) else []
    ) + cmd
    t0 = time.monotonic()
    # Use subprocess + /usr/bin/time if available? Even better: os.wait4 via Popen on Linux!
    proc = subprocess.Popen(
        full_cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    rss_kib = None
    try:
        if hasattr(os, "wait4"):
            deadline = t0 + timeout_s
            while True:
                pid, status, rusage = os.wait4(proc.pid, os.WNOHANG)
                if pid != 0:
                    rc = os.waitstatus_to_exitcode(status)
                    rss_kib = float(rusage.ru_maxrss)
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


def engine_cmd(engine_id: str, binary: str, bundle: Path) -> list[str]:
    if engine_id == "node":
        return [binary, "--jitless", str(bundle)]
    if engine_id == "node_oracle":
        return [binary, str(bundle)]
    return [binary, "-m", str(bundle)]


def geomean(vals: list[float]) -> float:
    pos = [v for v in vals if v > 0 and math.isfinite(v)]
    if not pos:
        return 0.0
    return math.exp(sum(math.log(v) for v in pos) / len(pos))


def write_markdown(summary: dict, out_path: Path) -> None:
    engines = summary["engine_order"]
    lines = [
        "# Real-World npm 100-Library Correctness & Performance Report",
        "",
        f"- **Date**: `{summary['date']}`",
        f"- **Packages verified (exact digest match vs Node.js oracle)**: **{summary['verified_count']}/{summary['total_packages']}**",
        f"- **Blocks**: `{summary['blocks']}` alternating forward/reverse · **CPU pin**: `{summary['cpu']}`",
        "",
        "## Overall 100-Package Geometric Mean",
        "",
        "| Metric | QuickJS-Turbo | QuickJS-NG 0.17.0 | Bellard QuickJS | Node --jitless |",
        "| --- | ---: | ---: | ---: | ---: |",
    ]
    ov = summary["overall"]

    def fmt_ms(eid: str) -> str:
        v = ov["body_ms_geomean"].get(eid)
        return f"{v:.2f} ms" if v else "—"

    def fmt_rss(eid: str) -> str:
        v = ov["rss_mib_median"].get(eid)
        return f"{v:.1f} MiB" if v else "—"

    lines.append(
        f"| **Body Time Geomean ↓** | **{fmt_ms('turbo')}** | {fmt_ms('ng')} | {fmt_ms('bellard')} | {fmt_ms('node')} |"
    )
    lines.append(
        f"| **Median Peak RSS ↓** | **{fmt_rss('turbo')}** | {fmt_rss('ng')} | {fmt_rss('bellard')} | {fmt_rss('node')} |"
    )
    ratios = ov["turbo_speedup_geomean"]
    lines.append(
        f"| **Turbo Speedup Geomean ↑** | **1.00×** | **{ratios.get('ng', 0):.2f}× NG** | **{ratios.get('bellard', 0):.2f}× Bellard** | **{ratios.get('node', 0):.2f}× Node** |"
    )

    lines += [
        "",
        "## 12-Category Geometric Mean Summary",
        "",
        "| Category | N | Turbo ms ↓ | NG ms ↓ | Bellard ms ↓ | Node --jitless ms ↓ | Turbo vs NG ↑ | Turbo vs Bel ↑ | Turbo vs Node ↑ |",
        "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for cat, c in summary["categories"].items():
        gm = c["body_ms_geomean"]
        sp = c["turbo_speedup_geomean"]
        lines.append(
            f"| {cat} | {c['count']} | **{gm.get('turbo', 0):.2f}** | {gm.get('ng', 0):.2f} | "
            f"{gm.get('bellard', 0):.2f} | {gm.get('node', 0):.2f} | "
            f"**{sp.get('ng', 0):.2f}×** | **{sp.get('bellard', 0):.2f}×** | **{sp.get('node', 0):.2f}×** |"
        )

    lines += [
        "",
        "## Per-Package Results (All 100 Libraries)",
        "",
        "| # | Package | Category | Match | Turbo ms ↓ | NG ms ↓ | Bellard ms ↓ | Node ms ↓ | vs NG ↑ | vs Bel ↑ | vs Node ↑ |",
        "| ---: | --- | --- | :---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for row in summary["packages"]:
        m = row["medians"]
        t = m.get("turbo", {}).get("body_ms", 0)
        n = m.get("ng", {}).get("body_ms", 0)
        b = m.get("bellard", {}).get("body_ms", 0)
        v8 = m.get("node", {}).get("body_ms", 0)
        r_ng = f"{n / t:.2f}×" if t > 0 and n > 0 else "—"
        r_bel = f"{b / t:.2f}×" if t > 0 and b > 0 else "—"
        r_v8 = f"{v8 / t:.2f}×" if t > 0 and v8 > 0 else "—"
        mark = "PASS" if row["digest_match"] else "FAIL"
        lines.append(
            f"| {row['id']} | `{row['name']}` | {row['category']} | {mark} | "
            f"**{t:.2f}** | {n:.2f} | {b:.2f} | {v8:.2f} | {r_ng} | {r_bel} | {r_v8} |"
        )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--work-dir", type=Path, default=REPO_ROOT / "build" / "realworld-npm100")
    ap.add_argument("--turbo", required=True, help="Path to QuickJS-Turbo qjs binary")
    ap.add_argument("--ng", default="", help="Path to Stock QuickJS-NG 0.17.0 qjs binary")
    ap.add_argument("--bellard", default="", help="Path to Bellard QuickJS qjs binary")
    ap.add_argument("--node", required=True, help="Path to Node.js binary")
    ap.add_argument("--cpu", type=int, default=2, help="CPU core for taskset pinning")
    ap.add_argument("--blocks", type=int, default=2, help="Number of alternating blocks")
    ap.add_argument("--timeout", type=float, default=30.0, help="Per-run timeout in seconds")
    ap.add_argument(
        "--verify-only", action="store_true", help="Only run differential correctness check"
    )
    ap.add_argument("--only", default="", help="Comma-separated slug filter")
    ap.add_argument("--out-json", type=Path, default=None)
    ap.add_argument("--out-md", type=Path, default=None)
    args = ap.parse_args()

    dist_dir = args.work_dir / "dist"
    only_set = {s.strip() for s in args.only.split(",") if s.strip()} if args.only else None
    packages = [p for p in MANIFEST["packages"] if not only_set or p["slug"] in only_set]

    engines: dict[str, str] = {"turbo": args.turbo}
    if not args.verify_only:
        if args.ng:
            engines["ng"] = args.ng
        if args.bellard:
            engines["bellard"] = args.bellard
        engines["node"] = args.node
    else:
        engines["node"] = args.node

    # Step 1: Differential correctness check (Node oracle vs all configured engines)
    oracle_digests: dict[str, str] = {}
    failures: list[tuple[str, str, str]] = []

    print(f"=== Step 1: Differential Correctness ({len(packages)} packages) ===", flush=True)
    for pkg in packages:
        bundle = dist_dir / f"{pkg['slug']}.mjs"
        if not bundle.exists():
            failures.append((pkg["name"], "bundle", f"missing {bundle}"))
            continue
        res_node = run_bundle(engine_cmd("node_oracle", args.node, bundle), args.cpu, args.timeout)
        if not res_node["ok"]:
            failures.append((pkg["name"], "node_oracle", res_node["err"]))
            print(f"  FAIL [node]  {pkg['name']}: {res_node['err']}", flush=True)
            continue
        oracle_digests[pkg["slug"]] = res_node["digest"]

        res_turbo = run_bundle(engine_cmd("turbo", args.turbo, bundle), args.cpu, args.timeout)
        if not res_turbo["ok"]:
            failures.append((pkg["name"], "turbo", res_turbo["err"]))
            print(f"  FAIL [turbo] {pkg['name']}: {res_turbo['err']}", flush=True)
        elif res_turbo["digest"] != res_node["digest"]:
            msg = f"digest mismatch: turbo={res_turbo['digest']!r} != node={res_node['digest']!r}"
            failures.append((pkg["name"], "turbo", msg))
            print(f"  DIFF [turbo] {pkg['name']}: {msg}", flush=True)

    passed = len(packages) - len({f[0] for f in failures})
    print(f"CORRECTNESS: {passed}/{len(packages)} exact digest match (turbo == node)", flush=True)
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
        f"=== Step 2: {len(engine_order)}-Engine Benchmark ({len(packages)} pkgs x {args.blocks} blocks, CPU {args.cpu}) ===",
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
                res = run_bundle(engine_cmd(eid, engines[eid], bundle), args.cpu, args.timeout)
                if not res["ok"]:
                    print(f"    WARN [{eid}] {pkg['name']} blk {blk + 1}: {res['err']}", flush=True)
                    continue
                if res["digest"] != oracle_digests[slug]:
                    print(
                        f"    DIFF [{eid}] {pkg['name']}: {res['digest']} != {oracle_digests[slug]}",
                        flush=True,
                    )
                    continue
                samples[slug][eid].append(res)

    # Aggregate medians & geometric means
    pkg_rows = []
    by_cat: dict[str, list[dict]] = defaultdict(list)
    for pkg in packages:
        slug = pkg["slug"]
        medians = {}
        all_match = slug in oracle_digests
        for eid in engine_order:
            runs = samples[slug][eid]
            if not runs:
                all_match = False
                continue
            medians[eid] = {
                "body_ms": round(statistics.median(r["body_ms"] for r in runs), 3),
                "load_ms": round(statistics.median(r["load_ms"] for r in runs), 3),
                "wall_ms": round(statistics.median(r["wall_ms"] for r in runs), 3),
                "rss_mib": round(statistics.median(r.get("rss_kib", 0) for r in runs) / 1024.0, 2),
            }
        row = {
            "id": pkg["id"],
            "slug": slug,
            "name": pkg["name"],
            "version": pkg["version"],
            "category": pkg["category"],
            "shim": pkg["shim"],
            "digest": oracle_digests.get(slug, ""),
            "digest_match": all_match,
            "medians": medians,
        }
        pkg_rows.append(row)
        by_cat[pkg["category"]].append(row)

    def agg_group(rows: list[dict]) -> dict:
        body_gm = {}
        rss_med = {}
        speedup_gm = {}
        for eid in engine_order:
            vals = [r["medians"][eid]["body_ms"] for r in rows if eid in r["medians"]]
            body_gm[eid] = round(geomean(vals), 3)
            rss_vals = [
                r["medians"][eid]["rss_mib"]
                for r in rows
                if eid in r["medians"] and r["medians"][eid]["rss_mib"] > 0
            ]
            rss_med[eid] = round(statistics.median(rss_vals), 2) if rss_vals else 0.0
        for peer in engine_order:
            if peer == "turbo":
                continue
            ratios = [
                r["medians"][peer]["body_ms"] / r["medians"]["turbo"]["body_ms"]
                for r in rows
                if "turbo" in r["medians"]
                and peer in r["medians"]
                and r["medians"]["turbo"]["body_ms"] > 0
            ]
            speedup_gm[peer] = round(geomean(ratios), 3)
        return {
            "count": len(rows),
            "body_ms_geomean": body_gm,
            "rss_mib_median": rss_med,
            "turbo_speedup_geomean": speedup_gm,
        }

    summary = {
        "schema": 1,
        "date": time.strftime("%Y-%m-%d"),
        "cpu": args.cpu,
        "blocks": args.blocks,
        "engine_order": engine_order,
        "total_packages": len(packages),
        "verified_count": sum(1 for r in pkg_rows if r["digest_match"]),
        "overall": agg_group(pkg_rows),
        "categories": {cat: agg_group(rows) for cat, rows in by_cat.items()},
        "packages": pkg_rows,
    }

    if args.out_json:
        args.out_json.parent.mkdir(parents=True, exist_ok=True)
        args.out_json.write_text(
            json.dumps(summary, indent=2, ensure_ascii=False) + "\n",
            encoding="utf-8",
            newline="\n",
        )
    if args.out_md:
        write_markdown(summary, args.out_md)

    ov = summary["overall"]
    print(
        f"DONE {summary['verified_count']}/{summary['total_packages']} verified | "
        f"Turbo geomean={ov['body_ms_geomean'].get('turbo', 0):.2f}ms | "
        f"vs NG={ov['turbo_speedup_geomean'].get('ng', 0):.2f}x | "
        f"vs Bellard={ov['turbo_speedup_geomean'].get('bellard', 0):.2f}x | "
        f"vs Node--jitless={ov['turbo_speedup_geomean'].get('node', 0):.2f}x",
        flush=True,
    )
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
