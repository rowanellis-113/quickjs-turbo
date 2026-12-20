#!/usr/bin/env python3
"""Parallel sharded Test262 & upstream tests.conf verifier for WASI WASM-JIT (Layer 1 & Layer 2).

Executes `wasi-run-test262` with forced compilation (`QJS_WASM_JIT_HOT=1`, `QJS_WASM_JIT_ALL=1`)
and optional runtime GC stress (`QJS_JIT_GC_STRESS=1`) across:
  - `--layer 1`: Wasmtime CLI (auto-precompiled `.cwasm` across parallel shards)
  - `--layer 2`: Node.js WASI + `bindQuickJSWasmJit(inst)` (`run_wasi_jit_cli.mjs`)
Enforces zero new or changed failures against `test262_errors.txt` (or 0 errors on `tests.conf`)
and verifies positive runtime WASM-JIT compilation & execution counts across active layers.
"""

from __future__ import annotations

import argparse
from concurrent.futures import ProcessPoolExecutor, as_completed
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

COUNTS_RE = re.compile(r"Result:\s+(\d+)/(\d+)\s+errors?(.*)")
LABEL_RE = re.compile(r",\s*(\d+)\s+(new|changed|fixed|excluded|skipped)")
IDENTITY_RE = re.compile(r"(test262[/\\]test[/\\][^:]+):\d+: (.*)")
STATS_RE = re.compile(
    r"WJIT_STATS:\s+layer=(\d+)\s+l1_comp=(\d+)\s+l2_comp=(\d+)\s+declined=(\d+)\s+"
    r"l1_ent=(\d+)\s+l2_ent=(\d+)\s+osr=(\d+)\s+deopts=(\d+)"
)


def _is_diff_line(line: str) -> bool:
    if not IDENTITY_RE.match(line):
        return False
    return (
        "unexpected error:" in line
        or "unexpected error type:" in line
        or "previous error:" in line
        or line.endswith(": expected error")
        or ": strict mode: expected error" in line
    )


def _run_shard(task: dict) -> dict:
    cmd = task["cmd"]
    env = task["env"]
    cwd = task["cwd"]
    timeout = task["timeout"]
    t0 = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=cwd,
        env=env,
        capture_output=True,
        text=True,
        errors="replace",
        timeout=timeout,
    )
    elapsed = round(time.monotonic() - t0, 3)
    combined = proc.stdout + "\n" + proc.stderr
    m = COUNTS_RE.search(proc.stderr)
    failed = int(m.group(1)) if m else -1
    tested = int(m.group(2)) if m else 0
    counts = {lbl: int(v) for v, lbl in LABEL_RE.findall(m.group(3))} if m else {}
    sm = STATS_RE.search(proc.stderr)
    jit_stats = (
        {
            "layer": int(sm.group(1)),
            "l1_comp": int(sm.group(2)),
            "l2_comp": int(sm.group(3)),
            "declined": int(sm.group(4)),
            "l1_ent": int(sm.group(5)),
            "l2_ent": int(sm.group(6)),
            "osr": int(sm.group(7)),
            "deopts": int(sm.group(8)),
        }
        if sm
        else {}
    )
    diff_lines = [ln for ln in combined.splitlines() if _is_diff_line(ln)]
    unexpected_upstream = []
    if task["suite"] == "upstream" and (failed != 0 or proc.returncode != 0):
        unexpected_upstream = combined.splitlines()[-30:]
    return {
        "shard": task["shard"],
        "rc": proc.returncode,
        "elapsed_s": elapsed,
        "tested": tested,
        "failed": failed,
        "counts": counts,
        "jit_stats": jit_stats,
        "diff_lines": diff_lines,
        "upstream_err": unexpected_upstream,
        "stderr_tail": proc.stderr.splitlines()[-10:],
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--repo-root",
        type=Path,
        default=Path(__file__).resolve().parents[3],
    )
    ap.add_argument("--runner-wasm", type=Path, required=True, help="Path to wasi-run-test262")
    ap.add_argument("--layer", type=int, choices=(0, 1, 2), required=True)
    ap.add_argument("--suite", choices=("upstream", "test262"), required=True)
    ap.add_argument("--wasmtime", default="wasmtime")
    ap.add_argument("--node", default="node")
    ap.add_argument("--jobs", type=int, default=max(1, min(16, os.cpu_count() or 4)))
    ap.add_argument("--shards", type=int, default=0, help="Number of shards (0 = auto)")
    ap.add_argument("--start-index", type=int, default=0)
    ap.add_argument("--stop-index", type=int, default=-1)
    ap.add_argument("--fast", action="store_true", help="Include test262-fast.conf exclusions")
    ap.add_argument("--subdir", help="Optional testdir override (e.g. test262/test/language)")
    ap.add_argument("--gc-stress", action="store_true", help="Enable QJS_JIT_GC_STRESS=1")
    ap.add_argument("--hot", type=int, default=1)
    ap.add_argument("--force-all", type=int, default=1)
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--output", type=Path)
    args = ap.parse_args(argv)

    repo = args.repo_root.resolve()
    runner_wasm = args.runner_wasm.resolve()
    node_cli = (repo / "vm/tests/wasm/run_wasi_jit_cli.mjs").resolve()
    wasi_up_excl = (repo / "vm/tests/wasm/wasi-tests-exclude.txt").resolve()
    wasi_t262_excl = (repo / "vm/tests/wasm/wasi-test262-exclude.txt").resolve()

    base_env = {k: v for k, v in os.environ.items() if not k.startswith(("QJS_", "JSC_"))}
    base_env["TZ"] = "America/Los_Angeles"
    base_env["QJS_WASI_PRINT_JIT_STATS"] = "1"
    if args.layer == 0:
        base_env["QJS_WASM_JIT"] = "0"
    else:
        base_env["QJS_WASM_JIT"] = "1"
        base_env["QJS_WASM_JIT_LAYER"] = str(args.layer)
        base_env["QJS_WASM_JIT_HOT"] = str(args.hot)
        base_env["QJS_WASM_JIT_ALL"] = str(args.force_all)
    if args.gc_stress:
        base_env["QJS_JIT_GC_STRESS"] = "1"

    with tempfile.TemporaryDirectory(prefix="wasi_t262_") as tmpdir:
        tmp = Path(tmpdir)
        cwasm_path: Path | None = None
        if args.layer in (0, 1) and args.wasmtime:
            cand_cwasm = tmp / "wasi-run-test262.cwasm"
            cproc = subprocess.run(
                [args.wasmtime, "compile", str(runner_wasm), "-o", str(cand_cwasm)],
                capture_output=True,
                text=True,
            )
            if cproc.returncode == 0 and cand_cwasm.is_file():
                cwasm_path = cand_cwasm

        guest_base_args: list[str]
        total_items = 0

        if args.suite == "upstream":
            base_env["QJS_WASI_EXTRA_EXCLUDE"] = str(wasi_up_excl)
            guest_base_args = [
                "-t",
                "1",
                "-c",
                "tests.conf",
            ]
            total_items = 130
        else:
            excl_merged = tmp / "wasi-exclude-merged.txt"
            excl_lines: list[str] = []
            for ln in wasi_t262_excl.read_text(encoding="utf-8").splitlines():
                s = ln.strip()
                if s and not s.startswith(("#", "[", ";")):
                    excl_lines.append(s)
            if args.fast:
                for ln in (repo / "test262-fast.conf").read_text(encoding="utf-8").splitlines():
                    s = ln.strip()
                    if s and not s.startswith(("#", "[", ";")):
                        excl_lines.append(s)
            excl_merged.write_text("\n".join(excl_lines) + "\n", encoding="utf-8")
            base_env["QJS_WASI_EXTRA_EXCLUDE"] = str(excl_merged)
            if args.subdir:
                guest_base_args = [
                    "-m",
                    "-t",
                    "1",
                    "-c",
                    "test262.conf",
                    "-d",
                    args.subdir,
                    "-a",
                ]
            else:
                guest_base_args = [
                    "-m",
                    "-t",
                    "1",
                    "-c",
                    "test262.conf",
                    "-a",
                ]
            target_dir = repo / (args.subdir or "test262/test")
            total_items = sum(1 for _ in target_dir.rglob("*.js"))

        lo = max(0, args.start_index)
        hi = args.stop_index if args.stop_index >= 0 else max(0, total_items - 1)
        span = max(1, hi - lo + 1)
        nshards = (
            args.shards
            if args.shards > 0
            else (1 if args.suite == "upstream" else max(1, args.jobs * 2))
        )
        nshards = min(nshards, span)
        step = (span + nshards - 1) // nshards

        tasks = []
        for idx in range(nshards):
            s_lo = lo + idx * step
            s_hi = min(hi, s_lo + step - 1)
            if s_lo > hi:
                break
            shard_args = list(guest_base_args)
            if nshards > 1 or args.start_index > 0 or args.stop_index >= 0:
                shard_args.extend([str(s_lo), str(s_hi)])

            if args.layer == 2:
                cmd = [
                    args.node,
                    "--no-warnings",
                    str(node_cli),
                    "--require-l2",
                    f"--dir={repo}",
                    f"--dir={tmp}",
                    "--",
                    str(runner_wasm),
                    *shard_args,
                ]
            else:
                wt_env_args = []
                for ek, ev in base_env.items():
                    if ek.startswith("QJS_") or ek == "TZ":
                        wt_env_args.extend(["--env", f"{ek}={ev}"])
                wt_dirs = ["--dir=.", f"--dir={repo}", f"--dir={tmp}"]
                if cwasm_path is not None:
                    cmd = [
                        args.wasmtime,
                        "run",
                        "--allow-precompiled",
                        *wt_dirs,
                        *wt_env_args,
                        str(cwasm_path),
                        *shard_args,
                    ]
                else:
                    cmd = [
                        args.wasmtime,
                        "run",
                        *wt_dirs,
                        *wt_env_args,
                        str(runner_wasm),
                        *shard_args,
                    ]
            tasks.append(
                {
                    "shard": f"{s_lo}..{s_hi}",
                    "cmd": cmd,
                    "env": base_env,
                    "cwd": str(repo),
                    "timeout": args.timeout,
                    "suite": args.suite,
                }
            )

        t_start = time.monotonic()
        shard_results = []
        with ProcessPoolExecutor(max_workers=min(args.jobs, len(tasks))) as pool:
            futs = [pool.submit(_run_shard, t) for t in tasks]
            for fut in as_completed(futs):
                shard_results.append(fut.result())

        wall_s = round(time.monotonic() - t_start, 3)
        tot_tested = sum(r["tested"] for r in shard_results if r["tested"] > 0)
        tot_failed = sum(r["failed"] for r in shard_results if r["failed"] >= 0)
        tot_excluded = sum(r["counts"].get("excluded", 0) for r in shard_results)
        tot_new = sum(r["counts"].get("new", 0) for r in shard_results)
        tot_changed = sum(r["counts"].get("changed", 0) for r in shard_results)
        tot_fixed = sum(r["counts"].get("fixed", 0) for r in shard_results)
        tot_l1_comp = sum(r["jit_stats"].get("l1_comp", 0) for r in shard_results)
        tot_l2_comp = sum(r["jit_stats"].get("l2_comp", 0) for r in shard_results)
        tot_l1_ent = sum(r["jit_stats"].get("l1_ent", 0) for r in shard_results)
        tot_l2_ent = sum(r["jit_stats"].get("l2_ent", 0) for r in shard_results)
        tot_osr = sum(r["jit_stats"].get("osr", 0) for r in shard_results)
        tot_deopts = sum(r["jit_stats"].get("deopts", 0) for r in shard_results)

        all_diffs = [ln for r in shard_results for ln in r["diff_lines"]]
        bad_shards = [
            r
            for r in shard_results
            if r["failed"] < 0
            or r["rc"] not in ((0,) if args.suite == "upstream" else (0, 1))
            or (args.suite == "upstream" and r["failed"] != 0)
        ]

        jit_verified = True
        if args.layer == 1 and (tot_l1_comp <= 0 or (tot_l1_ent + tot_osr) <= 0):
            jit_verified = False
        elif args.layer == 2 and (tot_l2_comp <= 0 or (tot_l2_ent + tot_osr) <= 0):
            jit_verified = False

        passed = (
            tot_tested > 0
            and jit_verified
            and not bad_shards
            and tot_new == 0
            and tot_changed == 0
            and not all_diffs
        )
        summary = {
            "passed": passed,
            "suite": args.suite,
            "layer": args.layer,
            "gc_stress": args.gc_stress,
            "hot": args.hot,
            "force_all": args.force_all,
            "shards": len(tasks),
            "tested": tot_tested,
            "failed": tot_failed,
            "excluded": tot_excluded,
            "new": tot_new,
            "changed": tot_changed,
            "fixed": tot_fixed,
            "jit_stats": {
                "l1_comp": tot_l1_comp,
                "l2_comp": tot_l2_comp,
                "l1_ent": tot_l1_ent,
                "l2_ent": tot_l2_ent,
                "osr": tot_osr,
                "deopts": tot_deopts,
            },
            "wall_seconds": wall_s,
            "diff_lines": all_diffs[:50],
            "bad_shards": bad_shards[:5],
        }
        if args.output:
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")

        if not passed:
            print(
                f"WASI_SUITE_FAIL suite={args.suite} layer={args.layer} tested={tot_tested} "
                f"failed={tot_failed} new={tot_new} changed={tot_changed} "
                f"jit_verified={jit_verified} l1_comp={tot_l1_comp} l2_comp={tot_l2_comp} "
                f"bad_shards={len(bad_shards)}",
                file=sys.stderr,
            )
            for ln in all_diffs[:20]:
                print(f"  DIFF: {ln}", file=sys.stderr)
            for bs in bad_shards[:3]:
                print(
                    f"  BAD_SHARD {bs['shard']} rc={bs['rc']}: {bs['stderr_tail']}", file=sys.stderr
                )
                for uln in bs["upstream_err"]:
                    print(f"    {uln}", file=sys.stderr)
            return 1

        print(
            f"WASI_SUITE_OK suite={args.suite} layer={args.layer} gc_stress={int(args.gc_stress)} "
            f"tested={tot_tested} known_failed={tot_failed} new=0 changed=0 "
            f"l1_comp={tot_l1_comp} l2_comp={tot_l2_comp} l1_ent={tot_l1_ent} l2_ent={tot_l2_ent} "
            f"osr={tot_osr} deopts={tot_deopts} wall_s={wall_s}"
        )
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
