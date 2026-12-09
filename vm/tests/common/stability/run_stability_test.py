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
import time

try:
    import resource
except ImportError:
    resource = None  # type: ignore[assignment]

_SANITIZER_ERROR_RE = re.compile(
    r"AddressSanitizer|UndefinedBehaviorSanitizer|LeakSanitizer|ThreadSanitizer|MemorySanitizer"
)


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
    ap.add_argument(
        "--max-retries",
        type=int,
        default=0,
        help="Optional max retries on transient failure matching --retry-on-regex (default: 0)",
    )
    ap.add_argument(
        "--retry-on-regex",
        default=None,
        help="Retry failed attempts only when output matches this regex (never retries sanitizer/signal crashes)",
    )
    ap.add_argument("cmd", nargs=argparse.REMAINDER, help="Command after '--'")
    args = ap.parse_args(argv)

    if args.max_retries < 0:
        print("STABILITY_WRAPPER_FAIL: --max-retries must be >= 0", file=sys.stderr)
        return 2

    cmd = list(args.cmd)
    if cmd and cmd[0] == "--":
        cmd = cmd[1:]
    if not cmd:
        print("STABILITY_WRAPPER_FAIL: missing target command", file=sys.stderr)
        return 2

    max_attempts = 1 + (args.max_retries if args.retry_on_regex else 0)
    preexec_fn = _make_nofile_preexec(args.max_nofile)

    for attempt in range(1, max_attempts + 1):
        proc = subprocess.run(
            cmd,
            capture_output=True,
            text=True,
            check=False,
            preexec_fn=preexec_fn,
        )
        if args.stream == "stdout":
            haystack = proc.stdout
        elif args.stream == "stderr":
            haystack = proc.stderr
        else:
            haystack = proc.stdout + proc.stderr

        combined = proc.stdout + proc.stderr
        matched = re.search(args.expect_regex, haystack) is not None
        ok = proc.returncode == 0 and matched
        if ok:
            if proc.stdout:
                sys.stdout.write(proc.stdout)
                sys.stdout.flush()
            if proc.stderr:
                sys.stderr.write(proc.stderr)
                sys.stderr.flush()
            return 0

        can_retry = (
            attempt < max_attempts
            and args.retry_on_regex is not None
            and proc.returncode >= 0
            and _SANITIZER_ERROR_RE.search(combined) is None
            and re.search(args.retry_on_regex, combined) is not None
        )
        if can_retry:
            print(
                f"STABILITY_WRAPPER_RETRY: transient match /{args.retry_on_regex}/ "
                f"(attempt {attempt}/{max_attempts})",
                file=sys.stderr,
                flush=True,
            )
            time.sleep(0.25)
            continue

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

        print(
            f"STABILITY_WRAPPER_FAIL: expected marker /{args.expect_regex}/ not found in {args.stream}",
            file=sys.stderr,
        )
        return 1

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
