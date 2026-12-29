#!/usr/bin/env python3
"""Apple Silicon macOS ARM64 (`MACOS_ARM64`) 5-engine release cohort benchmark runner."""

from __future__ import annotations

from pathlib import Path
import sys

VM_TOOLS = Path(__file__).resolve().parents[2]
if str(VM_TOOLS) not in sys.path:
    sys.path.insert(0, str(VM_TOOLS))

from common.bench.macos_cohort import (  # noqa: E402,F401
    FORWARD_ORDER,
    LATEST_BELLARD_VERSION,
    LATEST_NG_COMMIT,
    LATEST_NG_VERSION,
    NSH_JSCALL_CASES,
    NSH_JSCALL_ORDER,
    NSH_JSCALL_REACTIVE_CASES,
    REPO_ROOT,
    REPORT_ROW_ORDER,
    V8_CASES,
    parse_jet,
    parse_micro,
    parse_nsh_jscall,
    parse_v8,
    pin_darwin_core,
    render_cohort_markdown,
    run_cohort_main,
    summarize_receipt,
)

ARCH_TITLE = "macOS ARM64 (`MACOS_ARM64`)"


def render_markdown(receipt: dict, json_filename: str = "macos-arm64.json") -> str:
    return render_cohort_markdown(receipt, json_filename, ARCH_TITLE)


def main(argv: list[str] | None = None) -> int:
    return run_cohort_main(
        platform_slug="macos-arm64",
        native_backend="MACOS_ARM64",
        arch_title=ARCH_TITLE,
        runner_file=Path(__file__),
        description=__doc__ or ARCH_TITLE,
        argv=argv,
    )


if __name__ == "__main__":
    raise SystemExit(main())
