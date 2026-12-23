#!/usr/bin/env python3
"""Contract test for qjsc default unified QBC v2 output, --legacy-bytecode, and .rodata zero-copy."""

import argparse
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def _run(cmd, cwd):
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(
            f"command failed ({res.returncode}): {cmd}\nstdout:\n{res.stdout}\nstderr:\n{res.stderr}"
        )
    return res


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qjsc", type=Path, required=True)
    parser.add_argument("--expect-qbc-v2", type=int, default=1)
    args = parser.parse_args()

    qjsc = args.qjsc.resolve()
    if not qjsc.is_file():
        raise FileNotFoundError(f"qjsc binary not found: {qjsc}")

    with tempfile.TemporaryDirectory(prefix="qjs-qjsc-qbcv2-") as td_str:
        td = Path(td_str)
        script = td / "script.js"
        dep = td / "dep.mjs"
        main_mod = td / "main.mjs"

        script.write_text(
            "function coldUnused(n) { return 'unused_' + n; }\n"
            "function hot(n) { let s = 0; for (let i = 0; i < n; i++) s += i; return s; }\n"
            "if (hot(10) !== 45) throw new Error('bad script');\n",
            encoding="utf-8",
        )
        dep.write_text(
            "export const factor = 6;\nexport function mul(a, b) { return a * b; }\n",
            encoding="utf-8",
        )
        main_mod.write_text(
            "import { factor, mul } from './dep.mjs';\n"
            "export const answer = mul(factor, 7);\n"
            "if (answer !== 42) throw new Error('bad module');\n",
            encoding="utf-8",
        )

        # 1. Default qjsc -b -> unified QBC v2 for classic script (-C) and ES module (-m).
        script_qbc = td / "script.qbc"
        mod_qbc = td / "mod.qbc"
        _run([str(qjsc), "-b", "-C", "-o", str(script_qbc), str(script)], td)
        _run([str(qjsc), "-b", "-m", "-o", str(mod_qbc), str(dep)], td)

        sb = script_qbc.read_bytes()
        mb = mod_qbc.read_bytes()
        if args.expect_qbc_v2:
            if sb[:8] != b"QBC\x00\x02\x00\x00\x00":
                raise RuntimeError(f"Expected QBC v2 script header, got {sb[:12]!r}")
            s_flags = struct.unpack_from("<I", sb, 8)[0]
            if (s_flags & (1 << 8)) != 0:
                raise RuntimeError(f"Script QBC v2 must not set module flag: {s_flags:#x}")
            if mb[:8] != b"QBC\x00\x02\x00\x00\x00":
                raise RuntimeError(f"Expected QBC v2 module header, got {mb[:12]!r}")
            m_flags = struct.unpack_from("<I", mb, 8)[0]
            if (m_flags & (1 << 8)) == 0:
                raise RuntimeError(f"Module QBC v2 must set module flag bit 8: {m_flags:#x}")
        else:
            if sb[:4] == b"QBC\x00" or mb[:4] == b"QBC\x00":
                raise RuntimeError("Unexpected QBC v2 header when core overlay is OFF")

        # 2. --legacy-bytecode -> standard QuickJS-NG v29 eager bytecode (BC_VERSION = 29).
        leg_script = td / "leg_script.qbc"
        leg_mod = td / "leg_mod.qbc"
        _run([str(qjsc), "--legacy-bytecode", "-b", "-o", str(leg_script), str(script)], td)
        _run([str(qjsc), "--legacy-bytecode", "-b", "-m", "-o", str(leg_mod), str(dep)], td)
        for label, blob in (("script", leg_script.read_bytes()), ("module", leg_mod.read_bytes())):
            if blob[:4] == b"QBC\x00" or (blob[0] & 0x7F) != 29:
                raise RuntimeError(f"Expected legacy v29 header for {label}, got {blob[:8]!r}")

        # 3. qjsc -e default vs --legacy-bytecode C codegen check (.rodata zero-copy vs stock).
        app_c = td / "app.c"
        leg_app_c = td / "leg_app.c"
        _run([str(qjsc), "-e", "-o", str(app_c), str(main_mod)], td)
        _run([str(qjsc), "--legacy-bytecode", "-e", "-o", str(leg_app_c), str(main_mod)], td)

        app_txt = app_c.read_text(encoding="utf-8")
        leg_txt = leg_app_c.read_text(encoding="utf-8")
        if "static void qjsc_eval_binary(" not in app_txt or "1 << 17" not in app_txt:
            raise RuntimeError("Default qjsc -e must emit static zero-copy qjsc_eval_binary")
        if "qjsc_eval_binary(ctx," not in app_txt:
            raise RuntimeError("Default qjsc -e must invoke qjsc_eval_binary")
        if "qjsc_eval_binary" in leg_txt or "js_std_eval_binary(ctx," not in leg_txt:
            raise RuntimeError("--legacy-bytecode -e must emit stock js_std_eval_binary")

    print(f"QJSC_QBC_V2_CONTRACT_OK expect_qbc_v2={args.expect_qbc_v2}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
