#!/usr/bin/env python3
"""Run a pinned ECMAScript/GC/IC language subset under WASI WASM32_TURBO UBSan-trap.

WASI SDK 34 single-threaded libc omits POSIX <pthread.h> types required by upstream
run-test262, so this verifier executes a fixed, auditable 14-script manifest directly
on the WASM32_TURBO UBSan-trap qjs guest via Wasmtime and records per-script timings.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time

# Pinned manifest: (relative_path, extra_qjs_flags, optional_expected_stdout_substring)
PINNED_WASI_SUBSET: tuple[tuple[str, tuple[str, ...], str], ...] = (
    ("tests/test_language.js", (), ""),
    ("tests/test_queue_microtask.js", (), ""),
    ("tests/test_closure.js", (), ""),
    ("tests/test_loop.js", (), ""),
    ("tests/test_bigint.js", (), ""),
    ("tests/test_array_to_gc.js", ("--std",), ""),
    ("tests/suspended-coroutine-closure-gc.js", (), ""),
    ("tests/suspended-generator-closure-gc.js", (), ""),
    ("tests/fix_set_array_length-uaf.js", (), ""),
    ("tests/typedarray-slice-overlap.js", (), ""),
    ("tests/iterator-filter-leak.js", (), ""),
    ("tests/wasi-stack-limit.js", (), ""),
    ("vm/tests/common/test_property_ic.js", ("-m",), ""),
    ("vm/tests/common/test_hybrid_gc_ab.js", ("--std",), "HYBRID_GC_AB_TORTURE_OK"),
)


def _sha256_file(path: Path) -> tuple[str, int]:
    raw = path.read_bytes()
    return hashlib.sha256(raw).hexdigest(), len(raw)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo-root", type=Path, required=True)
    ap.add_argument("--wasmtime", required=True)
    ap.add_argument("--qjs-wasm", type=Path, required=True)
    ap.add_argument("--timeout", type=float, default=60.0)
    ap.add_argument("--report", type=Path)
    args = ap.parse_args(argv)

    repo = args.repo_root.resolve()
    qjs_wasm = args.qjs_wasm.resolve()
    if not qjs_wasm.is_file():
        print(f"WASI_UBSAN_SUBSET_FAIL missing_wasm={qjs_wasm}", file=sys.stderr)
        return 2
    qjs_wasm_sha256, qjs_wasm_bytes = _sha256_file(qjs_wasm)
    corpus_hasher = hashlib.sha256()
    results: list[dict[str, object]] = []
    t_all = time.monotonic()

    for rel_path, qjs_flags, expected_marker in PINNED_WASI_SUBSET:
        script = repo / rel_path
        if not script.is_file():
            print(f"WASI_UBSAN_SUBSET_FAIL missing={rel_path}", file=sys.stderr)
            return 2
        script_sha256, script_bytes = _sha256_file(script)
        corpus_hasher.update(
            json.dumps([rel_path, list(qjs_flags), expected_marker, script_sha256]).encode("utf-8")
            + b"\n"
        )
        cmd = [
            args.wasmtime,
            "run",
            f"--dir={repo}",
            str(qjs_wasm),
            *qjs_flags,
            str(script),
        ]
        t0 = time.monotonic()
        proc = subprocess.run(
            cmd,
            cwd=str(repo),
            capture_output=True,
            text=True,
            timeout=args.timeout,
            check=False,
        )
        elapsed_ms = round((time.monotonic() - t0) * 1000.0, 1)
        ok = proc.returncode == 0 and (not expected_marker or expected_marker in proc.stdout)
        results.append(
            {
                "script": rel_path,
                "sha256": script_sha256,
                "bytes": script_bytes,
                "flags": list(qjs_flags),
                "returncode": proc.returncode,
                "elapsed_ms": elapsed_ms,
                "ok": ok,
            }
        )
        if not ok:
            print(
                f"WASI_UBSAN_SUBSET_FAIL script={rel_path} rc={proc.returncode} elapsed_ms={elapsed_ms}",
                file=sys.stderr,
            )
            if proc.stdout:
                sys.stderr.write(proc.stdout[-1000:] + "\n")
            if proc.stderr:
                sys.stderr.write(proc.stderr[-1000:] + "\n")
            return 1
        print(f"  PASS {rel_path} ({elapsed_ms} ms)")

    total_ms = round((time.monotonic() - t_all) * 1000.0, 1)
    corpus_sha256 = corpus_hasher.hexdigest()
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(
            json.dumps(
                {
                    "schema": 2,
                    "backend": "WASM32_TURBO",
                    "sanitizer": "ubsan-trap",
                    "qjs_wasm": str(qjs_wasm),
                    "qjs_wasm_sha256": qjs_wasm_sha256,
                    "qjs_wasm_bytes": qjs_wasm_bytes,
                    "corpus_sha256": corpus_sha256,
                    "passed": len(results),
                    "total": len(PINNED_WASI_SUBSET),
                    "total_ms": total_ms,
                    "results": results,
                },
                indent=2,
            )
            + "\n",
            encoding="utf-8",
            newline="\n",
        )
    print(
        f"WASI_UBSAN_SUBSET_OK passed={len(results)}/{len(PINNED_WASI_SUBSET)} "
        f"total_ms={total_ms} wasm_sha256={qjs_wasm_sha256[:12]} corpus_sha256={corpus_sha256[:12]}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
