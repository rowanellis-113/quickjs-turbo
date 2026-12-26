"""Prepare normal CMake macOS ARM64 native C and Mach-O assembly inputs."""

import argparse
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from arm64.android.prepare_android_arm64 import verify_jit_no_x18
from arm64.macos.adapt_macho import adapt_all


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, required=True)
    ap.add_argument("--build", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--number-dataflow", action="store_true")
    ap.add_argument("--linear-return", action="store_true")
    ap.add_argument("--fast-vm", action="store_true")
    a = ap.parse_args()
    source, build, out = (p.resolve() for p in (a.source, a.build, a.output))

    cmd = [
        sys.executable,
        "-B",
        str(source / "tools/arm64/vm/prepare_vm.py"),
        "--source",
        str(source),
        "--build",
        str(build),
        "--output",
        str(out),
        "--target-os",
        "macos",
    ]
    if a.number_dataflow:
        cmd.append("--number-dataflow")
    if a.linear_return:
        cmd.append("--linear-return")
    if a.fast_vm:
        cmd.append("--fast-vm")
    subprocess.run(cmd, check=True)
    verify_jit_no_x18(source)
    adapt_all(source, out)


if __name__ == "__main__":
    main()
