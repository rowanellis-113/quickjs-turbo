"""Whole-bundle compiler-memory benchmark on Linux 64-bit.

Compares QuickJS-Turbo against Bellard QuickJS and upstream QuickJS-NG compiling
three real-world JetStream corpus bundles (acorn.bundle.js, prettier.bundle.js,
typescript-compiler.js) via ``new Function(src)`` followed by ``std.gc()`` in
alternating reversed blocks pinned to a single logical CPU.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys

DEFAULT_BUNDLES = (
    ("acorn.bundle.js", "web-tooling-benchmark/dist/acorn.bundle.js"),
    ("prettier.bundle.js", "web-tooling-benchmark/dist/prettier.bundle.js"),
    ("typescript-compiler.js", "Octane/typescript-compiler.js"),
)


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def parse_dump(text: str, now_to_ms: float) -> dict:
    out: dict = {}
    for line in text.splitlines():
        m = re.match(r"^STAT\s+(\S+)\s+(\d+)\s+(\d+)\s+(\d+)\s+([\d.]+)$", line)
        if m:
            out["vm_hwm_kib"] = int(m.group(2))
            out["vm_rss_kib"] = int(m.group(3))
            out["rss_anon_kib"] = int(m.group(4))
            compile_ms = float(m.group(5)) * now_to_ms
            out["compile_us"] = round(compile_ms * 1000.0, 1)
            out["compile_ms"] = round(compile_ms, 3)
            continue
        for key, pat in (
            ("memory_allocated", r"^memory allocated\s+\d+\s+(\d+)"),
            ("memory_used", r"^memory used\s+\d+\s+(\d+)"),
            ("atoms_size", r"^atoms\s+\d+\s+(\d+)"),
            ("strings_size", r"^strings\s+\d+\s+(\d+)"),
            ("bytecode_functions_count", r"^bytecode functions\s+(\d+)\s+\d+"),
            ("bytecode_functions_size", r"^bytecode functions\s+\d+\s+(\d+)"),
            ("bytecode_size", r"^\s+bytecode\s+\d+\s+(\d+)"),
            ("pc2line_size", r"^\s+pc2line\s+\d+\s+(\d+)"),
        ):
            mm = re.match(pat, line)
            if mm:
                out[key] = int(mm.group(1))
    required = {
        "vm_hwm_kib",
        "vm_rss_kib",
        "rss_anon_kib",
        "compile_ms",
        "memory_allocated",
        "memory_used",
        "bytecode_functions_count",
        "bytecode_functions_size",
        "bytecode_size",
    }
    missing = required - set(out)
    if missing:
        raise RuntimeError(f"Missing fields {sorted(missing)} in qjs -d output:\n{text[-800:]}")
    if out["rss_anon_kib"] <= 0 or out["vm_hwm_kib"] <= 0:
        raise RuntimeError(f"Failed to read /proc/self/status RSS fields: {out}")
    return out


def run_one(exe: Path, bundle_name: str, bundle_path: Path, now_to_ms: float) -> dict:
    # Read /proc/self/status via std.open().readAsString() so both Bellard QuickJS
    # (whose std.loadFile() relies on fseek/ftell) and QuickJS-NG read procfs cleanly.
    js = (
        f"const p = {json.dumps(bundle_path.as_posix())};"
        "const t0 = os.now();"
        "globalThis.compiled = (() => { const s = std.loadFile(p); return new Function(s); })();"
        "const dt = os.now() - t0;"
        "std.gc();"
        "const f = std.open('/proc/self/status', 'r');"
        "const st = f.readAsString();"
        "f.close();"
        "const get = k => parseInt((st.match(new RegExp('^' + k + ':\\\\s*(\\\\d+)', 'm')) || [0,0])[1], 10);"
        f"print('STAT', {json.dumps(bundle_name)}, get('VmHWM'), get('VmRSS'), get('RssAnon'), dt.toFixed(6));"
    )
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("QJS_", "BENCH_"))}
    env["LC_ALL"] = "C"
    proc = subprocess.run(
        [str(exe), "--std", "-d", "-e", js],
        env=env,
        capture_output=True,
        text=True,
        check=True,
    )
    return parse_dump(proc.stdout + "\n" + proc.stderr, now_to_ms)


def pct_delta(val: float, base: float) -> float:
    return round(100.0 * (val - base) / base, 2)


def main(argv: list[str] | None = None) -> int:
    if sys.platform != "linux":
        raise SystemExit(f"linux-compiler-memory.py only supports Linux hosts (got {sys.platform})")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--turbo", type=Path, required=True, help="QuickJS-Turbo qjs binary")
    parser.add_argument("--turbo-version", required=True, help="Release tag (e.g. v0.17.0-turbo.9)")
    parser.add_argument("--bellard", type=Path, required=True, help="Bellard QuickJS qjs binary")
    parser.add_argument("--bellard-version", default="2026-06-04", help="Bellard QuickJS version")
    parser.add_argument("--ng", type=Path, required=True, help="Stock QuickJS-NG qjs binary")
    parser.add_argument("--ng-version", default="0.17.0", help="Stock QuickJS-NG version")
    parser.add_argument(
        "--corpus",
        type=Path,
        required=True,
        help="Prepared JetStream directory containing web-tooling-benchmark/ and Octane/",
    )
    parser.add_argument("--output", type=Path, required=True, help="Output JSON receipt path")
    parser.add_argument(
        "--cpu", type=int, default=2, help="Logical CPU to pin via sched_setaffinity"
    )
    parser.add_argument("--blocks", type=int, default=4, help="Number of alternating blocks")
    args = parser.parse_args(argv)

    os.sched_setaffinity(0, {args.cpu})
    if os.sched_getaffinity(0) != {args.cpu}:
        raise RuntimeError(f"Failed to pin affinity to CPU {args.cpu}")

    # QuickJS-NG / Turbo os.now() returns microseconds; Bellard QuickJS returns milliseconds.
    engines = [
        ("turbo", args.turbo_version, args.turbo.resolve(), 0.001),
        ("bellard", args.bellard_version, args.bellard.resolve(), 1.0),
        ("ng", args.ng_version, args.ng.resolve(), 0.001),
    ]
    for _, _, exe, _ in engines:
        if not exe.is_file():
            raise FileNotFoundError(f"Missing engine binary: {exe}")

    bundles = [(name, (args.corpus / rel).resolve()) for name, rel in DEFAULT_BUNDLES]
    for _, bpath in bundles:
        if not bpath.is_file():
            raise FileNotFoundError(f"Missing corpus bundle: {bpath}")

    runs: list[dict] = []
    for block in range(1, args.blocks + 1):
        order = engines if block % 2 else list(reversed(engines))
        for bname, bpath in bundles:
            for role, ver, exe, now_to_ms in order:
                row = run_one(exe, bname, bpath, now_to_ms)
                row.update(block=block, bundle=bname, engine=role, version=ver)
                runs.append(row)
                print(
                    f"b{block} {bname:24s} {role:8s} alloc={row['memory_allocated']:9d} "
                    f"rss_anon={row['rss_anon_kib']:6d}KiB hwm={row['vm_hwm_kib']:6d}KiB "
                    f"compile={row['compile_ms']:6.2f}ms",
                    flush=True,
                )

    summary: dict = {}
    for bname, bpath in bundles:
        bsum: dict = {
            "source_bytes": bpath.stat().st_size,
            "source_sha256": sha256(bpath),
            "engines": {},
        }
        for role, ver, _, _ in engines:
            sub = [r for r in runs if r["bundle"] == bname and r["engine"] == role]
            med_us = round(statistics.median(r["compile_us"] for r in sub), 1)
            bsum["engines"][role] = {
                "version": ver,
                "memory_allocated": int(statistics.median(r["memory_allocated"] for r in sub)),
                "memory_used": int(statistics.median(r["memory_used"] for r in sub)),
                "bytecode_functions_count": int(
                    statistics.median(r["bytecode_functions_count"] for r in sub)
                ),
                "bytecode_functions_size": int(
                    statistics.median(r["bytecode_functions_size"] for r in sub)
                ),
                "bytecode_size": int(statistics.median(r["bytecode_size"] for r in sub)),
                "rss_anon_kib": int(statistics.median(r["rss_anon_kib"] for r in sub)),
                "vm_hwm_kib": int(statistics.median(r["vm_hwm_kib"] for r in sub)),
                "vm_rss_kib": int(statistics.median(r["vm_rss_kib"] for r in sub)),
                "compile_us": med_us,
                "compile_ms": round(med_us / 1000.0, 3),
            }
        turbo = bsum["engines"]["turbo"]
        bell = bsum["engines"]["bellard"]
        ng = bsum["engines"]["ng"]
        bsum["delta_vs_bellard"] = {
            "memory_allocated_pct": pct_delta(turbo["memory_allocated"], bell["memory_allocated"]),
            "rss_anon_pct": pct_delta(turbo["rss_anon_kib"], bell["rss_anon_kib"]),
            "vm_hwm_pct": pct_delta(turbo["vm_hwm_kib"], bell["vm_hwm_kib"]),
            "compile_ms_pct": pct_delta(turbo["compile_ms"], bell["compile_ms"]),
        }
        bsum["delta_vs_ng"] = {
            "memory_allocated_pct": pct_delta(turbo["memory_allocated"], ng["memory_allocated"]),
            "rss_anon_pct": pct_delta(turbo["rss_anon_kib"], ng["rss_anon_kib"]),
            "vm_hwm_pct": pct_delta(turbo["vm_hwm_kib"], ng["vm_hwm_kib"]),
            "compile_ms_pct": pct_delta(turbo["compile_ms"], ng["compile_ms"]),
        }
        summary[bname] = bsum

    out = {
        "platform": f"linux-{os.uname().machine}",
        "affinity_cpu": args.cpu,
        "blocks": args.blocks,
        "date_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "engines": {role: {"version": ver, "sha256": sha256(exe)} for role, ver, exe, _ in engines},
        "bundles": summary,
        "runs": runs,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        json.dumps(out, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n"
    )
    print(f"Wrote compiler-memory receipt: {args.output}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
