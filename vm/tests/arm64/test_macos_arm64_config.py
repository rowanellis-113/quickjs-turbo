"""Exercise the macOS ARM64 source/pregen CMake contract on an Apple Silicon host."""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


SOURCE = Path(__file__).resolve().parents[2]
RECEIPT = Path("generated/aarch64-vm/VM.json")
NATIVE = "MACOS_ARM64"
REQUIRED = (
    "GLOBAL_BINDING",
    "COMPARISONS",
    "CONSTRUCT_CONTINUATION",
    "CALL_FORWARD",
    "ARRAY_SORT",
    "NATIVE_NULL_PROTO",
    "ARGUMENTS",
    "SCALAR_OPS",
    "CALL_LEAVES",
    "STRING_WORKERS",
    "NATIVE_NUMERIC",
    "LITERALS",
    "INDEXED",
    "VARARGS",
)
OPTIONAL = ("ARRAY_OWN", "STACK_INSERT")


@dataclass(frozen=True)
class Case:
    group: str
    name: str
    request: str = "AUTO"
    flags: tuple = ()
    reason: str = ""  # Nonempty means AUTO must fall back and an explicit request must fail.
    bundle: Path | None = None
    parent: Path | None = None
    multi: bool = False
    builds: tuple = ()  # Build and smoke-test each listed configuration.
    recover_header: bool = False
    portable_first: bool = False

    @property
    def label(self):
        return f"{self.group}-{self.name}-{self.request}"


def receipt_variant(work, bundle, field, value):
    """Keep each negative fixture complete, including its per-file manifest hash."""
    root = work / f"{field}-{value}"
    target = root / "macos_arm64"
    shutil.copytree(bundle / "macos_arm64", target)
    path = target / RECEIPT
    vm = json.loads(path.read_text())
    node = vm
    *parents, key = field.split(".")
    for parent in parents:
        node = node[parent]
    if value is None:
        del node[key]
    else:
        node[key] = value
    path.write_text(json.dumps(vm) + "\n")
    manifest = target / "PREGEN-MANIFEST.json"
    data = json.loads(manifest.read_text())
    data["files"][RECEIPT.as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
    manifest.write_text(json.dumps(data) + "\n")
    return root


def parent_project(work, name, cmake):
    path = work / name
    path.mkdir()
    (path / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.20)\nproject(embed C)\n"
        + cmake
        + f'\nadd_subdirectory("{SOURCE.as_posix()}" vm)\n'
    )
    return path


def paired(group, name, **settings):
    return [Case(group, name, request, **settings) for request in ("AUTO", NATIVE)]


def cases(work, bundle):
    matrix = []
    target_property = parent_project(
        work,
        "target-property",
        "add_library(host_defaults INTERFACE)\n"
        "target_compile_options(host_defaults INTERFACE -Wall)\n"
        'add_compile_options("$<TARGET_PROPERTY:host_defaults,INTERFACE_COMPILE_OPTIONS>")',
    )
    signed_zero = parent_project(
        work, "signed-zero", 'add_compile_options("$<$<COMPILE_LANGUAGE:C>:-fno-signed-zeros>")'
    )
    fast_math = parent_project(
        work, "fast-math", 'add_compile_options("$<$<COMPILE_LANGUAGE:C>:-ffast-math>")'
    )
    branch_protection = parent_project(
        work,
        "branch-protection",
        'add_compile_options("$<$<COMPILE_LANGUAGE:C>:-mbranch-protection=standard>")',
    )
    debug_only = parent_project(
        work, "debug-only", 'add_compile_options("$<$<CONFIG:Debug>:SHELL:-fno-signed-zeros>")'
    )
    for mode, pregen in (("source", None), ("pregen", bundle)):
        for name, parent, flags, reason in (
            ("target-property", target_property, (), "target-dependent"),
            ("branch-protection", branch_protection, (), "BTI/PAC"),
            ("property-ic-off", None, ("-DQJS_PROPERTY_IC=OFF",), "QJS_PROPERTY_IC=ON"),
            ("arm64e", None, ("-DCMAKE_OSX_ARCHITECTURES=arm64e",), "arm64e"),
            ("signed-zero", signed_zero, (), "IEEE"),
            ("fast-math", fast_math, (), "IEEE"),
            ("inactive-debug", debug_only, ("-DCMAKE_C_FLAGS_DEBUG=-g -fsanitize=address",), ""),
        ):
            matrix += paired(
                "regression",
                f"{mode}-{name}",
                parent=parent,
                flags=flags,
                reason=reason,
                bundle=pregen,
                builds=("Release",) if name == "target-property" else (),
            )
        for name, flags, reason in (
            ("release", (), ""),
            ("relwithdebinfo", ("-DCMAKE_BUILD_TYPE=RelWithDebInfo",), ""),
            ("o2", ("-DCMAKE_C_FLAGS_RELEASE=-O2",), "NDEBUG"),
            ("undef", ("-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG -UNDEBUG",), "NDEBUG"),
            ("iterators", ("-DQJS_INTERP_FRAME_ITERATORS=OFF",), "ITERATORS=ON"),
            (
                "projection",
                ("-DQJS_INTERP_FRAME_COMPILER_PROJECTION=OFF",),
                "COMPILER_PROJECTION=ON",
            ),
        ):
            for request in ("AUTO", NATIVE):
                smoke = (
                    mode == "source"
                    and request == "AUTO"
                    and name in ("o2", "iterators", "projection")
                )
                matrix.append(
                    Case(
                        "round1",
                        f"{mode}-{name}",
                        request,
                        flags,
                        reason,
                        bundle=pregen,
                        builds=("Release",) if smoke else (),
                    )
                )
                if name in ("o2", "undef"):
                    matrix.append(
                        Case("new", f"direct-{mode}-{name}", request, flags, reason, bundle=pregen)
                    )
    matrix.append(Case("regression", "portable-to-auto", portable_first=True))
    matrix += paired(
        "regression",
        "pregen-arm64e-receipt",
        reason="ordinary Apple ARM64",
        bundle=receipt_variant(work, bundle, "target", "arm64e-apple-macos12"),
    )
    matrix.append(
        Case(
            "regression",
            "compiler-target",
            flags=(
                "-DCMAKE_SYSTEM_NAME=Darwin",
                "-DCMAKE_SYSTEM_PROCESSOR=AMD64",
                "-DCMAKE_OSX_ARCHITECTURES=",
                "-DCMAKE_C_COMPILER_TARGET=arm64-apple-macos12",
                "-DCMAKE_ASM_COMPILER_TARGET=arm64-apple-macos12",
            ),
        )
    )
    matrix.append(
        Case(
            "regression",
            "ipo",
            flags=("-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON",),
            builds=("Release",),
        )
    )
    matrix += paired(
        "round1",
        "no-iterators",
        reason="iterators.enabled",
        bundle=receipt_variant(work, bundle, "iterators.enabled", False),
    )

    for opt in REQUIRED:
        matrix += paired(
            "round2", opt, flags=(f"-DQJS_INTERP_FRAME_{opt}=OFF",), reason=f"{opt}=ON"
        )
    for opt in OPTIONAL:
        matrix.append(Case("round2", opt, flags=(f"-DQJS_INTERP_FRAME_{opt}=OFF",)))
    matrix += paired(
        "round2",
        "no-projection",
        reason="numeric_workers.projection.enabled",
        bundle=receipt_variant(work, bundle, "numeric_workers.projection.enabled", False),
    )
    parent = parent_project(work, "embed", "add_compile_options(-UNDEBUG)")
    matrix.append(Case("round2", "parent", parent=parent, reason="NDEBUG", builds=("Release",)))
    matrix.append(Case("round2", "parent", NATIVE, parent=parent, reason="NDEBUG"))
    matrix += paired(
        "round2",
        "multi-undef",
        bundle=bundle,
        multi=True,
        reason="NDEBUG",
        flags=("-DCMAKE_C_FLAGS_RELWITHDEBINFO=-O2 -g -DNDEBUG -UNDEBUG",),
    )
    matrix += paired(
        "regression",
        "active-relwithdebinfo",
        bundle=bundle,
        multi=True,
        flags=("-DCMAKE_C_FLAGS_RELWITHDEBINFO=-O2 -g -DNDEBUG -fsanitize=address",),
        reason="sanitizer",
    )
    matrix.append(
        Case("round2", "multi", bundle=bundle, multi=True, builds=("Release", "RelWithDebInfo"))
    )

    conditional = parent_project(
        work, "conditional", 'add_compile_options("$<$<CONFIG:Release>:-UNDEBUG>")'
    )
    definitions = parent_project(
        work,
        "definitions",
        'add_compile_definitions("$<$<COMPILE_LANGUAGE:C>:OTHER_DEFINE;NDEBUG>")',
    )
    matrix += paired("new", "parent-config-expression", parent=conditional, reason="NDEBUG")
    matrix += paired(
        "new",
        "parent-language-expression",
        parent=definitions,
        flags=("-DCMAKE_C_FLAGS_RELEASE=-O2",),
    )
    for opt in OPTIONAL:
        flags = (f"-DQJS_INTERP_FRAME_{opt}=OFF",)
        field = opt.lower()
        matrix += paired(
            "new", f"request-{opt}-off", bundle=bundle, flags=flags, reason=f"{field}.enabled=OFF"
        )
        missing = receipt_variant(work, bundle, f"{field}.enabled", None)
        for setting, extra in (("on", ()), ("off", flags)):
            matrix += paired(
                "new",
                f"missing-{opt}-{setting}",
                bundle=missing,
                flags=extra,
                reason=f"{field}.enabled",
            )
    for value in (False, None):
        matrix += paired(
            "new",
            f"numeric-{value}",
            reason="numeric_workers.numeric.enabled",
            bundle=receipt_variant(work, bundle, "numeric_workers.numeric.enabled", value),
        )
    return matrix


def run_case(case, work, output):
    build = work / case.label
    # Round 1 ran via the public root project, which builds the product in vm/.
    source = case.parent or (SOURCE.parent if case.group == "round1" else SOURCE)
    product = build if source == SOURCE else build / "vm"
    rows = []
    with (output / (case.label + ".log")).open("w") as log:

        def run(cmd):
            cmd = list(map(str, cmd))
            log.write(json.dumps(cmd) + "\n")
            result = subprocess.run(
                cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
            )
            log.write(result.stdout)
            return result

        cmd = [
            "cmake",
            "-S",
            source,
            "-B",
            build,
            "-G",
            "Ninja Multi-Config" if case.multi else "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            f"-DPython3_EXECUTABLE={sys.executable}",
            f"-DQJS_FRAME_BACKEND={case.request}",
        ]
        if case.multi:
            cmd += ["-DCMAKE_CONFIGURATION_TYPES=Release;RelWithDebInfo"]
        if case.bundle:
            cmd += ["-DQJS_USE_PREGEN_ASM=ON", f"-DQJS_PREGEN_DIR={case.bundle}"]
        backend_file = product / "interpreter-backend.json"
        if case.portable_first:
            initial = run([*cmd, *case.flags, "-DQJS_FRAME_BACKEND=PORTABLE"])
            receipt = json.loads(backend_file.read_text()) if backend_file.is_file() else {}
            ok = initial.returncode == 0 and receipt.get("effective") == "PORTABLE"
            rows.append(
                dict(group=case.group, case=case.label, stage="initial-portable", passed=ok)
            )
            if not ok:
                return rows
        result = run([*cmd, *case.flags])
        rejected = bool(case.reason) and case.request == NATIVE
        receipt = json.loads(backend_file.read_text()) if backend_file.is_file() else {}
        if rejected:
            ok = (
                result.returncode != 0
                and "QJS_FRAME_BACKEND=MACOS_ARM64:" in result.stdout
                and case.reason in " ".join(result.stdout.split())
                and not receipt
            )
        else:
            ok = (
                result.returncode == 0
                and receipt.get("effective") == ("PORTABLE" if case.reason else NATIVE)
                and case.reason in receipt.get("fallback_reason", "")
            )
        rows.append(
            dict(
                group=case.group,
                case=case.label,
                stage="configure",
                passed=ok,
                exit_code=result.returncode,
                expected_reason=case.reason,
                receipt=receipt,
            )
        )
        if ok and not rejected:
            for config in case.builds:
                target = "qjs" if case.parent else "qjs_exe"
                result = run(
                    [
                        "cmake",
                        "--build",
                        build,
                        "--config",
                        config,
                        "--parallel",
                        "1",
                        "--target",
                        target,
                    ]
                )
                if case.parent:
                    ok = result.returncode == 0 and (product / "libqjs.a").is_file()
                elif result.returncode == 0:
                    cli = product / config / "qjs" if case.multi else product / "qjs"
                    result = run([cli, "-e", "print(6*7)"])
                    ok = result.returncode == 0 and result.stdout.strip() == "42"
                else:
                    ok = False
                rows.append(
                    dict(
                        group=case.group,
                        case=case.label,
                        stage=f"build-{config}",
                        exit_code=result.returncode,
                        passed=ok,
                    )
                )
            if ok and case.recover_header:
                header = (
                    product / RECEIPT.parent / "macos-inc/src/common/property/inline-properties.h"
                )
                original = header.read_bytes()
                header.unlink()
                result = run(["cmake", "--build", build, "--target", "qjs_exe", "--parallel", "1"])
                restored = (
                    result.returncode == 0 and header.is_file() and header.read_bytes() == original
                )
                settled = run(["cmake", "--build", build, "--target", "qjs_exe", "--parallel", "1"])
                rows.append(
                    dict(
                        group=case.group,
                        case=case.label,
                        stage="recover-header",
                        passed=restored
                        and settled.returncode == 0
                        and "no work to do" in settled.stdout,
                    )
                )
    print(f"{case.label}: {'PASS' if all(row['passed'] for row in rows) else 'FAIL'}", flush=True)
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--pregen", required=True, type=Path, help="Parent of a default macos_arm64 bundle"
    )
    parser.add_argument(
        "--output", required=True, type=Path, help="New directory for logs and matrix.json"
    )
    parser.add_argument(
        "--jobs", type=int, default=3, help="Concurrent cases, each building with one job"
    )
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    rows = []
    with tempfile.TemporaryDirectory(prefix="qjs-arm64-matrix-") as tmp:
        work = Path(tmp)
        matrix = cases(work, args.pregen.resolve())
        off_flags = tuple(f"-DQJS_INTERP_FRAME_{opt}=OFF" for opt in OPTIONAL)
        source_off = Case(
            "new", "both-off-source", flags=off_flags, builds=("Release",), recover_header=True
        )
        matrix.append(source_off)
        with ThreadPoolExecutor(max_workers=args.jobs) as executor:
            for result in executor.map(lambda case: run_case(case, work, output), matrix):
                rows.extend(result)
        if all(row["passed"] for row in rows if row["case"] == source_off.label):
            off_bundle = work / "both-off-bundle"
            cmd = [
                sys.executable,
                "-B",
                SOURCE / "tools/common/export-pregen.py",
                "--source",
                SOURCE,
                "--build",
                work / source_off.label,
                "--output",
                off_bundle,
            ]
            with (output / "both-off-export.log").open("w") as stream:
                export = subprocess.run(cmd, stdout=stream, stderr=subprocess.STDOUT)
            rows.append(
                dict(
                    group="new",
                    case="both-off-export",
                    stage="export",
                    passed=export.returncode == 0,
                )
            )
            if export.returncode == 0:
                followups = [
                    Case(
                        "new",
                        "both-off-pregen",
                        flags=off_flags,
                        bundle=off_bundle,
                        builds=("Release",),
                        recover_header=True,
                    )
                ]
                for opt in OPTIONAL:
                    other_off = tuple(flag for flag in off_flags if opt not in flag)
                    followups += paired(
                        "new",
                        f"request-{opt}-on",
                        flags=other_off,
                        bundle=off_bundle,
                        reason=f"{opt.lower()}.enabled=ON",
                    )
                for case in followups:
                    rows.extend(run_case(case, work, output))
    failed = sum(not row["passed"] for row in rows)
    (output / "matrix.json").write_text(
        json.dumps({"failures": failed, "results": rows}, indent=2) + "\n"
    )
    print(f"{len(rows) - failed}/{len(rows)} checks passed")
    return int(failed != 0)


if __name__ == "__main__":
    sys.exit(main())
