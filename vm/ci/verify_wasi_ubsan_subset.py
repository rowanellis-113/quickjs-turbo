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


def _sha256_file(path: Path) -> tuple[str, int, bytes]:
    raw = path.read_bytes()
    return hashlib.sha256(raw).hexdigest(), len(raw), raw


def _parse_cmake_cache(cache_path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for line in cache_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line or line.startswith(("#", "//")):
            continue
        if ":" in line and "=" in line:
            key = line.split(":", 1)[0]
            val = line.split("=", 1)[1]
            values[key] = val.strip()
    return values


def inspect_build_identity(qjs_wasm: Path, wasm_bytes: bytes, build_dir: Path) -> dict[str, object]:
    """Bind the tested qjs.wasm binary to its actual CMake build backend & sanitizer flags."""
    backend_json = build_dir / "interpreter-backend.json"
    cache_txt = build_dir / "CMakeCache.txt"
    ninja_file = build_dir / "build.ninja"
    info: dict[str, object] = {
        "build_dir": str(build_dir),
        "backend": "unverified",
        "sanitizer": "unverified",
        "hybrid_gc": "unverified",
        "binary_has_wasm32_turbo_tag": b"WASM32_TURBO\x00" in wasm_bytes,
        "binary_has_portable_tag": b"C_FALLBACK\x00" in wasm_bytes,
        "build_verified": False,
    }
    try:
        qjs_wasm.resolve().relative_to(build_dir.resolve())
    except ValueError:
        info["error"] = f"qjs_wasm ({qjs_wasm}) is outside build_dir ({build_dir})"
        return info

    if not backend_json.is_file() or not cache_txt.is_file():
        info["error"] = "missing interpreter-backend.json or CMakeCache.txt in build_dir"
        return info

    backend_data = json.loads(backend_json.read_text(encoding="utf-8"))
    effective = str(backend_data.get("effective", ""))
    cache = _parse_cmake_cache(cache_txt)
    ubsan_on = cache.get("QJS_ENABLE_UBSAN", "OFF").upper() in ("ON", "TRUE", "1")
    hybrid_on = cache.get("QJS_HYBRID_GC", "OFF").upper() in ("ON", "TRUE", "1")
    sys_name = str(backend_data.get("wasm_target", "")) or cache.get("CMAKE_SYSTEM_NAME", "")
    ninja_has_ubsan_trap = (
        ninja_file.is_file()
        and "-fsanitize-trap=undefined" in ninja_file.read_text(encoding="utf-8", errors="replace")
    )

    if effective == "WASM32_TURBO" and not info["binary_has_wasm32_turbo_tag"]:
        info["error"] = (
            "interpreter-backend.json reports WASM32_TURBO but binary lacks WASM32_TURBO tag"
        )
        return info
    if effective == "PORTABLE" and info["binary_has_wasm32_turbo_tag"]:
        info["error"] = (
            "interpreter-backend.json reports PORTABLE but binary carries WASM32_TURBO tag"
        )
        return info

    if ubsan_on and (ninja_has_ubsan_trap or (not ninja_file.is_file() and sys_name == "WASI")):
        sanitizer = "ubsan-trap"
    elif ubsan_on:
        sanitizer = "ubsan"
    else:
        sanitizer = "none"

    info["backend"] = effective or "unknown"
    info["sanitizer"] = sanitizer
    info["hybrid_gc"] = "ON" if hybrid_on else "OFF"
    info["cmake_system_name"] = sys_name
    info["ninja_ubsan_trap"] = ninja_has_ubsan_trap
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
        help="CMake build directory containing interpreter-backend.json and CMakeCache.txt "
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
    qjs_wasm_sha256, qjs_wasm_bytes, wasm_raw = _sha256_file(qjs_wasm)
    build_dir = args.build_dir.resolve() if args.build_dir else qjs_wasm.parent
    build_info = inspect_build_identity(qjs_wasm, wasm_raw, build_dir)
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
