#!/usr/bin/env python3
"""Contract test for qjsc default unified QBC v2 output, --legacy-bytecode, and .rodata zero-copy."""

import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

CROSS_SCRIPT_SRC = """\
class SBox {
  constructor(bias) { this.bias = bias; }
  calc(n) {
    const nz = -0.0;
    const f = 3.141592653589793;
    const biPos = 18446744073709551617n + BigInt(n);
    const biNeg = -18446744073709551619n - BigInt(n);
    const wide = "\\u4e2d\\u6587\\u{1F680}";
    const re = /^[\\p{Script=Han}]+\\u{1F680}$/u;
    return [
      Object.is(nz, -0) ? 1 : 0,
      Math.round((f + this.bias + n * 0.25) * 1000),
      (biPos + biNeg).toString(),
      wide.length,
      re.test(wide) ? 1 : 0,
    ].join(":");
  }
}
function coldNeverCalled(x) { return "cold" + x; }
globalThis.__qbcScriptRun = function(rounds) {
  const b = new SBox(1.5);
  let last = "";
  for (let i = 0; i < rounds; i++) last = b.calc(i);
  return last;
};
"""

CROSS_MODULE_SRC = """\
class MBox {
  step(k) {
    const nz = -0.0;
    const f = 2.718281828459045;
    const big = 340282366920938463463374607431768211457n - BigInt(k);
    const neg = -340282366920938463463374607431768211450n + BigInt(k);
    const s = "\\u00e9\\u6f22\\u{1F30D}";
    const ok = /\\u{1F30D}/u.test(s) ? 1 : 0;
    return `${1 / nz === -Infinity ? 1 : 0}:${Math.round((f + k * 0.5) * 100)}:${big + neg}:${s.codePointAt(2)}:${ok}`;
  }
}
export function coldExport(v) { return v * 777; }
export function runModule(rounds) {
  const box = new MBox();
  let res = "";
  for (let i = 0; i < rounds; i++) res = box.step(i);
  return res;
}
"""


def _run(cmd, cwd):
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(
            f"command failed ({res.returncode}): {cmd}\nstdout:\n{res.stdout}\nstderr:\n{res.stderr}"
        )
    return res


def _assert_qbc_v2_header(blob, *, expect_module, label):
    if blob[:8] != b"QBC\x00\x02\x00\x00\x00":
        raise RuntimeError(f"Expected QBC v2 {label} header, got {blob[:12]!r}")
    flags = struct.unpack_from("<I", blob, 8)[0]
    has_module = (flags & (1 << 8)) != 0
    if has_module != expect_module:
        raise RuntimeError(
            f"Unexpected QBC v2 module flag for {label}: {flags:#x} (expect_module={expect_module})"
        )


def _emit_cross_fixtures(qjsc, out_dir):
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    script_js = out_dir / "script.js"
    mod_mjs = out_dir / "mod.mjs"
    script_qbc = out_dir / "script.qbc"
    mod_qbc = out_dir / "mod.qbc"
    script_js.write_text(CROSS_SCRIPT_SRC, encoding="utf-8", newline="\n")
    mod_mjs.write_text(CROSS_MODULE_SRC, encoding="utf-8", newline="\n")
    _run([str(qjsc), "-b", "-C", "-o", str(script_qbc), str(script_js)], out_dir)
    _run([str(qjsc), "-b", "-m", "-o", str(mod_qbc), str(mod_mjs)], out_dir)
    _assert_qbc_v2_header(script_qbc.read_bytes(), expect_module=False, label="cross script")
    _assert_qbc_v2_header(mod_qbc.read_bytes(), expect_module=True, label="cross module")
    print(f"QJSC_QBC_V2_CROSS_FIXTURES_OK dir={out_dir}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qjsc", type=Path, required=True)
    parser.add_argument("--expect-qbc-v2", type=int, default=1)
    parser.add_argument(
        "--emit-cross-fixtures",
        type=Path,
        default=None,
        help="Emit 64->32-bit cross-wordsize script.qbc and mod.qbc fixtures into this directory",
    )
    args = parser.parse_args()

    qjsc = args.qjsc.resolve()
    if not qjsc.is_file():
        raise FileNotFoundError(f"qjsc binary not found: {qjsc}")

    if args.emit_cross_fixtures is not None:
        _emit_cross_fixtures(qjsc, args.emit_cross_fixtures.resolve())
        return 0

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
            _assert_qbc_v2_header(sb, expect_module=False, label="script")
            _assert_qbc_v2_header(mb, expect_module=True, label="module")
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
