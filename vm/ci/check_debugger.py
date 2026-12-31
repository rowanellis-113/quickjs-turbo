"""Build matched native inspector ON/OFF binaries and run the registered debugger tests."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
CASES = {
    "interpreter-" + name
    for name in ("debugger-core", "cdp-protocol", "cli-inspect", "debugger-bytecode")
}
# Debugger-OFF zero-leakage & structural differential contract:
#   - QJS_DEBUGGER=OFF generated quickjs.c must start with a valid #line 1 header
#     and contain zero debugger symbols/includes (FORBIDDEN_OFF_TOKENS).
#   - QJS_DEBUGGER=ON generated quickjs.c must preserve the exact logical line count
#     of QJS_DEBUGGER=OFF and inject only the reviewed debugger hooks/core includes
#     plus a SHA-256-verified quickjs-debug-interp.inc.
FORBIDDEN_CDP_CORE_SYMBOL_RE = re.compile(
    r"cdp_server|QJS_CdpStart|QJS_CdpStop|QJS_CdpPoll|QJS_CdpWaitForAttach|"
    r"pthread|socket|listen|bind|setsockopt|accept"
)
FORBIDDEN_OFF_TOKENS = (
    b"qjs_debug_",
    b"QJS_DEBUG_",
    b"QJSDebug",
    b"quickjs-debug-interp.inc",
)
REQUIRED_ON_TOKENS = (
    b'#include "src/common/debug/debug-hooks.h"',
    b'#include "src/common/debug/debug-core.inc"',
    b"quickjs-debug-interp.inc",
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_root", type=Path)
    parser.add_argument("--performance", choices=("screen", "full"))
    args = parser.parse_args()
    base = args.build_root.resolve()
    windows = os.name == "nt"
    machine = platform.machine().lower()
    backends = {
        ("win32", "amd64"): "WIN_X86_64",
        ("linux", "x86_64"): "LINUX_X86_64",
        ("linux", "aarch64"): "LINUX_AARCH64",
        ("darwin", "x86_64"): "MACOS_X86_64",
        ("darwin", "arm64"): "MACOS_ARM64",
    }
    backend = backends.get((sys.platform, machine))
    if backend is None:
        parser.error(f"No native debugger test backend for {sys.platform}/{machine}")
    suffix = ".exe" if windows else ""
    options = [
        "-G",
        "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DQJS_FRAME_BUILD_TESTS=ON",
        "-DQJS_FRAME_BACKEND=" + backend,
    ]
    if windows:
        options.append("-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded")
    selector = "^(" + "|".join(sorted(CASES)) + ")$"
    for mode in ("off", "on"):
        build = base / mode
        off_exe = base / "off" / ("qjs" + suffix)
        extra = ["-DQJS_BASELINE_JIT=OFF"]
        if mode == "on":
            extra.append(f"-DQJS_TEST_DEBUGGER_OFF_EXE={off_exe.as_posix()}")
        subprocess.run(
            [
                "cmake",
                "-S",
                ROOT / "vm",
                "-B",
                build,
                *options,
                "-DQJS_DEBUGGER=" + mode.upper(),
                *extra,
            ],
            check=True,
        )
        receipt = json.loads((build / "interpreter-backend.json").read_text(encoding="utf-8"))
        if receipt["effective"] != backend:
            raise RuntimeError(f"Expected native backend {backend}, got {receipt}")
        targets = ["qjs_exe", "qjsc", "interpreter-test-turbo_api"]
        if backend == "MACOS_X86_64":
            targets.append("macos-x86-cvm-unwind")
        elif backend == "MACOS_ARM64":
            targets.append("macos-arm64-cvm-unwind")
        if mode == "on":
            targets.extend(
                [
                    "qjs-cdp-core",
                    "qjs-cdp",
                    "interpreter-test-debugger_core",
                    "interpreter-test-cdp_protocol",
                ]
            )
        subprocess.run(
            ["cmake", "--build", build, "--parallel", "3", "--target", *targets], check=True
        )
        subprocess.run([build / ("interpreter-test-turbo_api" + suffix)], check=True)
        if backend in ("MACOS_X86_64", "MACOS_ARM64"):
            unwind_bin = (
                "macos-x86-cvm-unwind" if backend == "MACOS_X86_64" else "macos-arm64-cvm-unwind"
            )
            subprocess.run([build / unwind_bin], check=True)
            build_receipt = json.loads((build / "BUILD.json").read_text(encoding="utf-8"))
            if build_receipt.get("debugger") is not (mode == "on"):
                raise RuntimeError(
                    f"Expected BUILD.json debugger={mode == 'on'} for {mode}, got {build_receipt}"
                )
            if build_receipt.get("baseline_jit") is not False:
                raise RuntimeError(
                    f"Expected BUILD.json baseline_jit=False for {mode}, got {build_receipt}"
                )
        ctest = ["ctest", "--test-dir", str(build), "-R", selector]
        cases = json.loads(subprocess.check_output([*ctest, "--show-only=json-v1"]))["tests"]
        names = {case["name"] for case in cases}
        if names != (CASES if mode == "on" else set()):
            raise RuntimeError(f"Debugger {mode} registered unexpected tests: {names}")
        if mode == "off":
            first, _, core = (build / "generated/backports/quickjs.c").read_bytes().partition(b"\n")
            if not first.startswith(b'#line 1 "') or not core:
                raise RuntimeError(
                    "Debugger-OFF generated core missing expected #line 1 header or body: "
                    f"first={first[:80]!r} core_bytes={len(core)}"
                )
            leaked = [tok.decode("ascii") for tok in FORBIDDEN_OFF_TOKENS if tok in core]
            if leaked:
                raise RuntimeError(f"Debugger-OFF generated core leaked debugger tokens: {leaked}")
            continue
        off_bytes = (base / "off/generated/backports/quickjs.c").read_bytes()
        on_bytes = (build / "generated/backports/quickjs.c").read_bytes()
        off_lines = off_bytes.count(b"\n")
        on_lines = on_bytes.count(b"\n")
        if off_lines != on_lines:
            raise RuntimeError(
                "Debugger-ON overlay changed logical line count of quickjs.c: "
                f"off={off_lines} on={on_lines}"
            )
        missing_on = [tok.decode("ascii") for tok in REQUIRED_ON_TOKENS if tok not in on_bytes]
        if missing_on:
            raise RuntimeError(f"Debugger-ON generated core missing required tokens: {missing_on}")
        dbg_inc = build / "generated/backports/quickjs-debug-interp.inc"
        dbg_receipt = build / "generated/backports/DEBUG-INTERP.json"
        if not dbg_inc.is_file() or not dbg_receipt.is_file():
            raise RuntimeError("Missing generated quickjs-debug-interp.inc or DEBUG-INTERP.json")
        if (
            json.loads(dbg_receipt.read_text(encoding="utf-8")).get("generated_sha256")
            != hashlib.sha256(dbg_inc.read_bytes()).hexdigest()
        ):
            raise RuntimeError("DEBUG-INTERP.json SHA-256 mismatch")
        for case in cases:
            if any(p["name"] == "PASS_REGULAR_EXPRESSION" for p in case["properties"]):
                raise RuntimeError(f"{case['name']} can mask a nonzero exit status")
            if case["name"] == "interpreter-cli-inspect":
                command = case["command"]
                if Path(command[command.index("--off-exe") + 1]).resolve() != off_exe:
                    raise RuntimeError(
                        "CLI scheduling test must exercise the paired OFF executable"
                    )
        if not windows:
            cdp_core_lib = build / "libqjs-cdp-core.a"
            if not cdp_core_lib.is_file():
                raise RuntimeError(f"Expected serverless CDP core archive: {cdp_core_lib}")
            nm_out = subprocess.check_output(["nm", str(cdp_core_lib)], text=True)
            bad_syms = [
                line for line in nm_out.splitlines() if FORBIDDEN_CDP_CORE_SYMBOL_RE.search(line)
            ]
            if bad_syms:
                raise RuntimeError(
                    f"Serverless qjs-cdp-core leaked server/socket/thread symbols: {bad_syms[:8]}"
                )
        subprocess.run(
            [*ctest, "--no-tests=error", "--output-on-failure", "--timeout", "180"], check=True
        )
    if backend in ("LINUX_X86_64", "LINUX_AARCH64", "MACOS_X86_64", "MACOS_ARM64", "WIN_X86_64"):
        tjit_build = base / "on-tjit"
        off_exe = base / "off" / ("qjs" + suffix)
        subprocess.run(
            [
                "cmake",
                "-S",
                ROOT / "vm",
                "-B",
                tjit_build,
                *options,
                "-DQJS_DEBUGGER=ON",
                "-DQJS_BASELINE_JIT=AUTO",
                f"-DQJS_TEST_DEBUGGER_OFF_EXE={off_exe.as_posix()}",
            ],
            check=True,
        )
        subprocess.run(
            [
                "cmake",
                "--build",
                tjit_build,
                "--parallel",
                "3",
                "--target",
                "qjs_exe",
                "qjsc",
                "qjs-cdp-core",
                "qjs-cdp",
                "interpreter-test-debugger_core",
                "interpreter-test-cdp_protocol",
                "tjit-test-debug-cdp",
                "tjit-test-unit",
            ],
            check=True,
        )
        tjit_be = json.loads((tjit_build / "interpreter-backend.json").read_text(encoding="utf-8"))
        if tjit_be.get("effective") != backend:
            raise RuntimeError(f"Expected on-tjit backend {backend}, got {tjit_be}")
        if backend in ("LINUX_X86_64", "MACOS_X86_64", "MACOS_ARM64"):
            tjit_receipt = json.loads((tjit_build / "BUILD.json").read_text(encoding="utf-8"))
            if tjit_receipt.get("baseline_jit") is not True:
                raise RuntimeError(
                    f"Expected BUILD.json baseline_jit=True for on-tjit, got {tjit_receipt}"
                )
        tjit_selector = "^(" + "|".join(sorted(CASES | {"tjit-debug-cdp", "tjit-unit-t16"})) + ")$"
        subprocess.run(
            [
                "ctest",
                "--test-dir",
                str(tjit_build),
                "-R",
                tjit_selector,
                "--no-tests=error",
                "--output-on-failure",
                "--timeout",
                "180",
            ],
            check=True,
        )
        tjit_t1_env = dict(os.environ, QJS_BASELINE_JIT="1", QJS_BASELINE_JIT_THRESHOLD="1")
        subprocess.run(
            [
                "ctest",
                "--test-dir",
                str(tjit_build),
                "-R",
                "^(interpreter-debugger-core|interpreter-cdp-protocol|tjit-debug-cdp)$",
                "--no-tests=error",
                "--output-on-failure",
                "--timeout",
                "180",
            ],
            env=tjit_t1_env,
            check=True,
        )
    if args.performance:
        if not sys.platform.startswith("linux"):
            parser.error("The native timing harness requires Linux")
        perf = base / "performance"
        perf.mkdir(exist_ok=True)
        perf = Path(tempfile.mkdtemp(prefix=args.performance + "-", dir=perf))
        engines = [
            {
                "name": mode,
                "binary": str(base / mode / "qjs"),
                "guest_machine": 183 if backend == "LINUX_AARCH64" else 62,
            }
            for mode in ("off", "on")
        ]
        manifest = perf / "engines.json"
        manifest.write_text(json.dumps(engines), encoding="utf-8")
        allowed = os.sched_getaffinity(0)
        cpu = str(2 if 2 in allowed else max(allowed))
        subprocess.run(
            [
                sys.executable,
                "-B",
                ROOT / "vm/tools/x86/linux/screen.py",
                "--source",
                ROOT,
                "--cpu",
                cpu,
                "--engines",
                manifest,
                "--output",
                perf / "micro",
                *(["--all"] if args.performance == "full" else []),
            ],
            check=True,
        )
        latency = subprocess.check_output(
            ["taskset", "-c", cpu, base / "on/interpreter-test-debugger_core", "--bench-latency"],
            text=True,
        )
        (perf / "pause-latency.txt").write_text(latency, encoding="utf-8")
        if not re.search(
            r"DEBUGGER_PAUSE_LATENCY_MS n=\d+ p50=[\d.]+ p99=[\d.]+ max=[\d.]+", latency
        ):
            raise RuntimeError("Missing pause latency measurement")
        print(latency, end="")


if __name__ == "__main__":
    main()
