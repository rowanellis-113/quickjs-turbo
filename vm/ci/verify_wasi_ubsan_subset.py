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

# Pinned manifest: (relative_path, extra_qjs_flags, optional_expected_stdout_substring, expected_sha256)
PINNED_WASI_SUBSET: tuple[tuple[str, tuple[str, ...], str, str], ...] = (
    (
        "tests/test_language.js",
        (),
        "",
        "3fc6681dbd71c7f4a09f30a8108ed8eb80c963c085dbe370191e12888b0d6aaf",
    ),
    (
        "tests/test_queue_microtask.js",
        (),
        "",
        "a4dced2247ff10a104100677994bc77f07a7ed6a4b79b818f30be1d35f9b6f6c",
    ),
    (
        "tests/test_closure.js",
        (),
        "",
        "9d30e68da217a6a9a5153bd4c12c6625adb6b5e89ec6f83fb82cbd47b57da954",
    ),
    (
        "tests/test_loop.js",
        (),
        "",
        "81d143113fad1bfb1f2051bab368252339ff5b084014a7eff330c6d24ab53adf",
    ),
    (
        "tests/test_bigint.js",
        (),
        "",
        "6f6dafce3f7d3de2cec2be47e86ff22c1b51729f6e833ebc2127a83b63e38aab",
    ),
    (
        "tests/test_array_to_gc.js",
        ("--std",),
        "",
        "0a3b9224c725b892df384923407ddcbff54dcf92321cacaf6f19e79cf760c699",
    ),
    (
        "tests/suspended-coroutine-closure-gc.js",
        (),
        "",
        "1a1c26842ef3134c81462e6425b409a22a2b2ce25aa16b66bd0a0cdb74283c78",
    ),
    (
        "tests/suspended-generator-closure-gc.js",
        (),
        "",
        "d80c09a8f9b8c7dabe65de108708c2c4e308de4758b38a8e0d13a2e7cc3a4ad0",
    ),
    (
        "tests/fix_set_array_length-uaf.js",
        (),
        "",
        "9b3ddd233a9298af8a5424b61dc89562d052a2d6742fff3eb726a742a0a12009",
    ),
    (
        "tests/typedarray-slice-overlap.js",
        (),
        "",
        "93fb2b5bd938ebddcc15ebb994a8d871d0cb7919c695d16e45ef5bf00bd21114",
    ),
    (
        "tests/iterator-filter-leak.js",
        (),
        "",
        "eff4e519ab64262cd2ff7db982f0e649d956d663fff2f85f3bf87c0ff16e2c81",
    ),
    (
        "tests/wasi-stack-limit.js",
        (),
        "",
        "c3a1d24e13847b2a110d6fd7295e54ea8c82f280056e91c640d4a7491efd85aa",
    ),
    (
        "vm/tests/common/test_property_ic.js",
        ("-m",),
        "",
        "904e7be78320f117a414bc1cf679b459763877961d7c82d8a2735188d21f59b4",
    ),
    (
        "vm/tests/common/test_hybrid_gc_ab.js",
        ("--std",),
        "HYBRID_GC_AB_TORTURE_OK",
        "de7f6acf0e1859866193c3c25ab8b75f124814188252844df0fb1e6920cd3b52",
    ),
)

# Shared helper modules imported by entry scripts in PINNED_WASI_SUBSET.
PINNED_WASI_HELPERS: tuple[tuple[str, str], ...] = (
    ("tests/assert.js", "b6981d62c9dee2c704c6394ae11f2323fa3d073020e614e6661ce963efa95a03"),
)


def _sha256_file(path: Path) -> tuple[str, int, bytes]:
    raw = path.read_bytes()
    return hashlib.sha256(raw).hexdigest(), len(raw), raw


def inspect_build_identity(
    qjs_wasm: Path, qjs_sha256: str, qjs_bytes: int, build_dir: Path
) -> dict[str, object]:
    """Bind the tested qjs.wasm binary to its link-time qjs-cli-build-receipt.json."""
    receipt_path = build_dir / "qjs-cli-build-receipt.json"
    info: dict[str, object] = {
        "build_dir": str(build_dir),
        "receipt_path": str(receipt_path),
        "backend": "unverified",
        "sanitizer": "unverified",
        "hybrid_gc": "unverified",
        "build_verified": False,
    }
    try:
        qjs_wasm.resolve().relative_to(build_dir.resolve())
    except ValueError:
        info["error"] = f"qjs_wasm ({qjs_wasm}) is outside build_dir ({build_dir})"
        return info

    if not receipt_path.is_file():
        info["error"] = (
            f"missing link-time receipt {receipt_path.name} in build_dir (rebuild qjs_exe)"
        )
        return info

    receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
    rec_sha = str(receipt.get("qjs_sha256", ""))
    rec_bytes = int(receipt.get("qjs_bytes", -1))
    if rec_sha != qjs_sha256 or rec_bytes != qjs_bytes:
        info["error"] = (
            f"qjs_sha256_mismatch receipt={rec_sha[:12]}({rec_bytes}B) "
            f"actual={qjs_sha256[:12]}({qjs_bytes}B)"
        )
        return info

    info["backend"] = str(receipt.get("backend", "unknown"))
    info["sanitizer"] = str(receipt.get("sanitizer", "unknown"))
    info["hybrid_gc"] = "ON" if receipt.get("hybrid_gc") else "OFF"
    info["system_name"] = str(receipt.get("system_name", ""))
    info["build_type"] = str(receipt.get("build_type", ""))
    info["build_verified"] = True
    return info


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo-root", type=Path, required=True)
    ap.add_argument("--wasmtime", required=True)
    ap.add_argument("--qjs-wasm", type=Path, required=True)
    ap.add_argument(
        "--build-dir",
        type=Path,
        default=None,
        help="CMake build directory containing qjs-cli-build-receipt.json "
        "(defaults to --qjs-wasm parent directory)",
    )
    ap.add_argument(
        "--require-backend",
        default="WASM32_TURBO",
        help="Expected effective backend (default: WASM32_TURBO; pass 'any' to disable)",
    )
    ap.add_argument(
        "--require-sanitizer",
        default="ubsan-trap",
        help="Expected sanitizer mode (default: ubsan-trap; pass 'any' to disable)",
    )
    ap.add_argument("--timeout", type=float, default=60.0)
    ap.add_argument("--report", type=Path)
    args = ap.parse_args(argv)

    repo = args.repo_root.resolve()
    qjs_wasm = args.qjs_wasm.resolve()
    if not qjs_wasm.is_file():
        print(f"WASI_UBSAN_SUBSET_FAIL missing_wasm={qjs_wasm}", file=sys.stderr)
        return 2
    qjs_wasm_sha256, qjs_wasm_bytes, _ = _sha256_file(qjs_wasm)
    build_dir = args.build_dir.resolve() if args.build_dir else qjs_wasm.parent
    build_info = inspect_build_identity(qjs_wasm, qjs_wasm_sha256, qjs_wasm_bytes, build_dir)
    if args.require_backend != "any" and build_info["backend"] != args.require_backend:
        print(
            f"WASI_UBSAN_SUBSET_FAIL backend_mismatch expected={args.require_backend} "
            f"actual={build_info['backend']} detail={build_info.get('error', '')}",
            file=sys.stderr,
        )
        return 2
    if args.require_sanitizer != "any" and build_info["sanitizer"] != args.require_sanitizer:
        print(
            f"WASI_UBSAN_SUBSET_FAIL sanitizer_mismatch expected={args.require_sanitizer} "
            f"actual={build_info['sanitizer']} detail={build_info.get('error', '')}",
            file=sys.stderr,
        )
        return 2

    corpus_hasher = hashlib.sha256()
    expected_corpus_hasher = hashlib.sha256()
    helper_records: list[dict[str, object]] = []
    for rel_helper, expected_helper_sha in PINNED_WASI_HELPERS:
        helper_file = repo / rel_helper
        if not helper_file.is_file():
            print(f"WASI_UBSAN_SUBSET_FAIL missing_helper={rel_helper}", file=sys.stderr)
            return 2
        helper_sha, helper_bytes, _ = _sha256_file(helper_file)
        expected_corpus_hasher.update(
            json.dumps(["helper", rel_helper, expected_helper_sha]).encode("utf-8") + b"\n"
        )
        if helper_sha != expected_helper_sha:
            print(
                f"WASI_UBSAN_SUBSET_FAIL helper_sha256_mismatch file={rel_helper} "
                f"expected={expected_helper_sha} actual={helper_sha}",
                file=sys.stderr,
            )
            return 2
        corpus_hasher.update(json.dumps(["helper", rel_helper, helper_sha]).encode("utf-8") + b"\n")
        helper_records.append(
            {"file": rel_helper, "sha256": helper_sha, "bytes": helper_bytes}
        )

    results: list[dict[str, object]] = []
    t_all = time.monotonic()

    for rel_path, qjs_flags, expected_marker, expected_sha256 in PINNED_WASI_SUBSET:
        script = repo / rel_path
        if not script.is_file():
            print(f"WASI_UBSAN_SUBSET_FAIL missing={rel_path}", file=sys.stderr)
            return 2
        script_sha256, script_bytes, _ = _sha256_file(script)
        expected_corpus_hasher.update(
            json.dumps([rel_path, list(qjs_flags), expected_marker, expected_sha256]).encode(
                "utf-8"
            )
            + b"\n"
        )
        if script_sha256 != expected_sha256:
            print(
                f"WASI_UBSAN_SUBSET_FAIL corpus_sha256_mismatch script={rel_path} "
                f"expected={expected_sha256} actual={script_sha256}",
                file=sys.stderr,
            )
            return 2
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
        if build_info["backend"] == "WASM32_TURBO":
            jit_cmd = [
                args.wasmtime,
                "run",
                f"--dir={repo}",
                "--env",
                "QJS_WASM_JIT=1",
                "--env",
                "QJS_WASM_JIT_HOT=1",
                "--env",
                "QJS_WASM_JIT_ALL=1",
                str(qjs_wasm),
                *qjs_flags,
                str(script),
            ]
            jproc = subprocess.run(
                jit_cmd,
                cwd=str(repo),
                capture_output=True,
                text=True,
                timeout=args.timeout,
                check=False,
            )
            jok = jproc.returncode == 0 and (not expected_marker or expected_marker in jproc.stdout)
            if not jok:
                print(
                    f"WASI_UBSAN_WJIT_FAIL script={rel_path} rc={jproc.returncode}",
                    file=sys.stderr,
                )
                if jproc.stdout:
                    sys.stderr.write(jproc.stdout[-1000:] + "\n")
                if jproc.stderr:
                    sys.stderr.write(jproc.stderr[-1000:] + "\n")
                return 1
        print(f"  PASS {rel_path} ({elapsed_ms} ms)")

    total_ms = round((time.monotonic() - t_all) * 1000.0, 1)
    corpus_sha256 = corpus_hasher.hexdigest()
    expected_corpus_sha256 = expected_corpus_hasher.hexdigest()
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(
            json.dumps(
                {
                    "schema": 3,
                    "backend": build_info["backend"],
                    "sanitizer": build_info["sanitizer"],
                    "hybrid_gc": build_info["hybrid_gc"],
                    "build_verified": build_info["build_verified"],
                    "build_dir": build_info["build_dir"],
                    "qjs_wasm": str(qjs_wasm),
                    "qjs_wasm_sha256": qjs_wasm_sha256,
                    "qjs_wasm_bytes": qjs_wasm_bytes,
                    "corpus_sha256": corpus_sha256,
                    "expected_corpus_sha256": expected_corpus_sha256,
                    "helpers": helper_records,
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
        f"WASI_UBSAN_SUBSET_OK backend={build_info['backend']} sanitizer={build_info['sanitizer']} "
        f"passed={len(results)}/{len(PINNED_WASI_SUBSET)} "
        f"total_ms={total_ms} wasm_sha256={qjs_wasm_sha256[:12]} corpus_sha256={corpus_sha256[:12]}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
