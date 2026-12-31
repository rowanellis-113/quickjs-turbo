"""Zero-compile contract test ensuring core/interpreter edits never break QJS_DEBUGGER=ON overlays
or leak debugger symbols into QJS_DEBUGGER=OFF generated sources."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile


FORBIDDEN_OFF_TOKENS = (
    "qjs_debug_",
    "QJS_DEBUG_",
    "QJSDebug",
    "quickjs-debug-interp.inc",
)
REQUIRED_ON_TOKENS = (
    '#include "src/common/debug/debug-hooks.h"',
    '#include "src/common/debug/debug-core.inc"',
    "quickjs-debug-interp.inc",
)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root", type=Path, required=True)
    return parser.parse_args()


def run_backport(source_root: Path, build_root: Path, debugger: bool) -> Path:
    cmd = [
        sys.executable,
        "-B",
        str(source_root / "tools/common/backports/backport-core.py"),
        "--source-root",
        str(source_root),
        "--build-root",
        str(build_root),
        "--portable-regexp",
        "--map-pointer-hash",
        "--property-ic",
        "--coroutine-segments",
        "--hybrid-gc",
        "--realm-isolation",
        "--generate-only",
    ]
    if debugger:
        cmd.append("--debugger")
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(
            f"backport-core.py (debugger={debugger}) failed (rc={res.returncode}):\n"
            f"{res.stdout}\n{res.stderr}"
        )
    out = build_root / "generated/backports/quickjs.c"
    if not out.is_file():
        raise RuntimeError(f"Expected generated file missing: {out}")
    return out


def main() -> int:
    args = parse_args()
    vm_root = args.source_root.resolve()
    check_dbg = (vm_root / "ci/check_debugger.py").read_text(encoding="utf-8")
    for token in FORBIDDEN_OFF_TOKENS:
        if f'b"{token}"' not in check_dbg:
            raise RuntimeError(
                f"vm/ci/check_debugger.py FORBIDDEN_OFF_TOKENS missing token {token!r}"
            )

    with tempfile.TemporaryDirectory(prefix="qjs-dbg-overlay-") as tmp:
        tmp_path = Path(tmp)
        off_build = tmp_path / "off"
        off_repeat = tmp_path / "off-repeat"
        on_build = tmp_path / "on"

        # 1. Generate debugger-OFF core and verify #line header, zero leakage, and determinism.
        off_core = run_backport(vm_root, off_build, debugger=False)
        off_bytes = off_core.read_bytes()
        first, _, rest = off_bytes.partition(b"\n")
        if not first.startswith(b'#line 1 "') or not rest:
            raise RuntimeError(f"Unexpected #line header in debugger-OFF core: {first[:80]!r}")
        off_sha = hashlib.sha256(rest).hexdigest()
        off_repeat_bytes = run_backport(vm_root, off_repeat, debugger=False).read_bytes()
        _, _, rest_repeat = off_repeat_bytes.partition(b"\n")
        if rest_repeat != rest:
            raise RuntimeError("Debugger-OFF generated quickjs.c is not deterministic")
        off_text = rest.decode("utf-8")
        for token in FORBIDDEN_OFF_TOKENS:
            if token in off_text:
                raise RuntimeError(f"Debugger token {token!r} leaked into QJS_DEBUGGER=OFF core")

        # 2. Generate debugger-ON core and verify exact line preservation + isolated debug loop.
        on_core = run_backport(vm_root, on_build, debugger=True)
        on_bytes = on_core.read_bytes()
        off_lines = off_bytes.count(b"\n")
        on_lines = on_bytes.count(b"\n")
        if off_lines != on_lines:
            raise RuntimeError(
                "Debugger-ON overlay changed logical line count of quickjs.c: "
                f"off={off_lines} on={on_lines}"
            )
        on_text = on_bytes.decode("utf-8")
        for token in REQUIRED_ON_TOKENS:
            if token not in on_text:
                raise RuntimeError(
                    f"Debugger-ON generated quickjs.c missing required token {token!r}"
                )
        diff_lines = sum(
            1
            for a, b in zip(off_text.splitlines(), on_text.partition("\n")[2].splitlines())
            if a != b
        )
        if diff_lines == 0:
            raise RuntimeError("Debugger-ON overlay produced zero differences vs Debugger-OFF")
        dbg_inc = on_build / "generated/backports/quickjs-debug-interp.inc"
        dbg_receipt = on_build / "generated/backports/DEBUG-INTERP.json"
        if not dbg_inc.is_file() or not dbg_receipt.is_file():
            raise RuntimeError("Missing generated quickjs-debug-interp.inc or DEBUG-INTERP.json")
        receipt = json.loads(dbg_receipt.read_text(encoding="utf-8"))
        actual_inc_sha = hashlib.sha256(dbg_inc.read_bytes()).hexdigest()
        if receipt.get("generated_sha256") != actual_inc_sha:
            raise RuntimeError("DEBUG-INTERP.json SHA-256 mismatch")

        # 3. Verify quickjs-libc.c (debugger=True) and qjs.c CLI inspector overlays cleanly apply.
        sys.path.insert(0, str(vm_root / "tools/common/backports"))
        from file_loader import compiler_input as libc_compiler_input
        from qjs_cli import compiler_input as cli_compiler_input

        libc_out = Path(libc_compiler_input(vm_root, on_build, debugger=True))
        if not libc_out.is_file() or "libc-cdp-wakeup.inc" not in libc_out.read_text("utf-8"):
            raise RuntimeError("quickjs-libc.c debugger wakeup overlay missing")
        cli_out = Path(cli_compiler_input(vm_root, on_build))
        if not cli_out.is_file() or "qjs-cli-inspect.inc" not in cli_out.read_text("utf-8"):
            raise RuntimeError("qjs.c CLI inspector overlay missing")

    off_lines = off_bytes.count(b"\n")
    print(
        f"DEBUGGER_OVERLAY_CONTRACT_OK off_sha={off_sha[:12]} lines={off_lines} "
        f"debug_interp_sha={actual_inc_sha[:12]}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
