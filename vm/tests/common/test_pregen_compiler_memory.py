"""Verify the required own-bytecode receipt on an actual exported native bundle."""

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser()
    for key in ("cmake", "ctest", "build-dir", "cache-dir", "receipt"):
        parser.add_argument("--" + key, required=True, type=Path)
    args = parser.parse_args()
    source = Path(__file__).resolve().parents[2]
    build = args.build_dir.resolve()
    rel = args.receipt.resolve().relative_to(build).as_posix()
    cache = {}
    for line in (args.cache_dir / "CMakeCache.txt").read_text(encoding="utf-8").splitlines():
        field, sep, value = line.partition("=")
        if sep and ":" in field and not field.startswith(("//", "#")):
            cache[field.split(":", 1)[0]] = value
    backend = json.loads((build / "interpreter-backend.json").read_bytes())["effective"]
    with tempfile.TemporaryDirectory(prefix="qjs-pregen-receipt-") as tmp:
        pkg = Path(tmp) / "package"
        subprocess.run(
            [
                sys.executable,
                "-B",
                source / "tools/common/export-pregen.py",
                "--source",
                source,
                "--build",
                build,
                "--output",
                pkg,
            ],
            check=True,
        )
        bundle = pkg / backend.lower()
        manifest_file = bundle / "PREGEN-MANIFEST.json"
        manifest = json.loads(manifest_file.read_bytes())
        configure = [
            args.cmake,
            "-S",
            source,
            "-G",
            cache["CMAKE_GENERATOR"],
            "-DCMAKE_BUILD_TYPE=Release",
            f"-DQJS_FRAME_BACKEND={backend}",
            "-DQJS_FRAME_BUILD_TESTS=ON",
            "-DQJS_USE_PREGEN_ASM=ON",
            f"-DQJS_PREGEN_DIR={pkg}",
            f"-DQJS_PROPERTY_IC={manifest['property_ic']}",
            f"-DQJS_DEBUGGER={manifest['debugger']}",
            f"-DQJS_REALM_ISOLATION={manifest['realm_isolation']}",
            f"-DQJS_BASELINE_JIT={manifest.get('baseline_jit', 'OFF')}",
            "-DQJS_BUILD_CLI=ON",
            "-DQJS_BUILD_LIBC=ON",
        ]
        for key in (
            "CMAKE_TOOLCHAIN_FILE",
            "CMAKE_SYSTEM_NAME",
            "CMAKE_SYSTEM_PROCESSOR",
            "CMAKE_C_COMPILER",
            "CMAKE_C_COMPILER_TARGET",
            "CMAKE_MAKE_PROGRAM",
            "CMAKE_CROSSCOMPILING_EMULATOR",
            "CMAKE_SYSROOT",
            "CMAKE_OSX_ARCHITECTURES",
            "CMAKE_OSX_SYSROOT",
            "ANDROID_ABI",
            "ANDROID_PLATFORM",
        ):
            if cache.get(key):
                configure.append(f"-D{key}={cache[key]}")
        reused = Path(tmp) / "reused"
        subprocess.run([*configure, "-B", reused], check=True)
        command = [
            args.ctest,
            "--test-dir",
            reused,
            "-V",
            "--no-tests=error",
            "-R",
            "^interpreter-compiler-memory-contracts$",
        ]
        subprocess.run(command, check=True)
        consumer_receipt = reused / rel
        for nested in (False, True):
            data = json.loads((bundle / rel).read_bytes())
            owner = data["creator_inventory"] if nested else data
            key = "tail_bound" if not nested and "tail_bound" in owner else "reservation"
            old, new = (
                (
                    "retains extra=6+min(original_function_allocation_bytes,FRAME_MAX_CODE(2048))",
                    "retains extra=0",
                )
                if nested
                else ("; 0 otherwise;", "; 64 otherwise;")
            )
            assert old in owner[key]
            owner[key] = owner[key].replace(old, new)
            consumer_receipt.write_text(json.dumps(data), encoding="utf-8")
            result = subprocess.run(command, capture_output=True, text=True)
            assert (
                result.returncode and "AssertionError" in result.stdout and new in result.stdout
            ), result.stdout
        consumer_receipt.unlink()
        result = subprocess.run(command, capture_output=True, text=True)
        assert result.returncode and "Required own-bytecode receipt missing" in result.stdout, (
            result.stdout
        )
        missing_files = [rel]
        if manifest["debugger"] == "ON":
            missing_files.extend(["generated/cli/qjs.c", "generated/libc/quickjs-libc.c"])
        for missing in missing_files:
            # Leave both copies on disk: a manifest omission must fail even in a reused tree.
            subprocess.run([*configure, "-B", reused], check=True)
            digest = manifest["files"].pop(missing)
            manifest["file_count"] = len(manifest["files"])
            manifest_file.write_text(json.dumps(manifest), encoding="utf-8")
            for directory in (reused, Path(tmp) / ("fresh-" + Path(missing).name)):
                result = subprocess.run(
                    [*configure, "-B", directory], capture_output=True, text=True
                )
                assert result.returncode and missing in result.stderr, (missing, result.stderr)
            manifest["files"][missing] = digest
            manifest["file_count"] = len(manifest["files"])
            manifest_file.write_text(json.dumps(manifest), encoding="utf-8")


if __name__ == "__main__":
    main()
