#!/usr/bin/env python3
"""CTest wrapper enforcing BOTH zero exit code and required stdout marker regex.

CTest's built-in PASS_REGULAR_EXPRESSION masks non-zero exit codes whenever stdout
matches. This wrapper fails on any non-zero exit code (even if stdout matches) and
also fails when exit code is 0 but the expected marker is absent.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys

try:
    import resource
except ImportError:
    resource = None  # type: ignore[assignment]


def _make_nofile_preexec(max_nofile: int | None):
    if max_nofile is None or resource is None or not hasattr(resource, "RLIMIT_NOFILE"):
        return None

    def _cap_nofile() -> None:
        soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
        if soft == resource.RLIM_INFINITY or soft > max_nofile:
            target = max_nofile if hard == resource.RLIM_INFINITY else min(max_nofile, hard)
            resource.setrlimit(resource.RLIMIT_NOFILE, (target, hard))

    return _cap_nofile


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Run a stability test requiring rc==0 and marker match"
    )
    ap.add_argument("--expect-regex", required=True, help="Regex that must match target output")
    ap.add_argument(
        "--stream",
        choices=("stdout", "stderr", "both"),
        default="stdout",
        help="Output stream to match against --expect-regex (default: stdout)",
    )
    ap.add_argument(
        "--max-nofile",
        type=int,
        default=None,
        help="Optional POSIX soft RLIMIT_NOFILE cap applied downward to child process",
    )
    ap.add_argument("cmd", nargs=argparse.REMAINDER, help="Command after '--'")
    args = ap.parse_args(argv)

    cmd = list(args.cmd)
    if cmd and cmd[0] == "--":
        cmd = cmd[1:]
    if not cmd:
        print("STABILITY_WRAPPER_FAIL: missing target command", file=sys.stderr)
        return 2

    proc = subprocess.run(
        cmd,
        capture_output=True,
        text=True,
        check=False,
        preexec_fn=_make_nofile_preexec(args.max_nofile),
    )
    if proc.stdout:
        sys.stdout.write(proc.stdout)
        sys.stdout.flush()
    if proc.stderr:
        sys.stderr.write(proc.stderr)
        sys.stderr.flush()

    if proc.returncode != 0:
        print(
            f"STABILITY_WRAPPER_FAIL: target exited with non-zero status {proc.returncode}",
            file=sys.stderr,
        )
        return proc.returncode if proc.returncode > 0 else 128 + abs(proc.returncode)

    if args.stream == "stdout":
        haystack = proc.stdout
    elif args.stream == "stderr":
        haystack = proc.stderr
    else:
        haystack = proc.stdout + proc.stderr

    if not re.search(args.expect_regex, haystack):
        print(
            f"STABILITY_WRAPPER_FAIL: expected marker /{args.expect_regex}/ not found in {args.stream}",
            file=sys.stderr,
        )
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
