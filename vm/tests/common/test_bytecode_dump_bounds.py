"""Verify ENABLE_DUMPS (Debug) bytecode dumps respect child source_len bounds."""

import argparse
import os
import re
import subprocess
import sys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--runner", nargs="*", default=[])
    args = ap.parse_args()

    pad = "a" * 600
    js = (
        f"function outerParent() {{\n"
        f"  /* {pad} */\n"
        f"  function childAlpha(x) {{\n"
        f"    /* child_alpha_padding_to_exceed_64_bytes_and_stay_shared_in_parent */\n"
        f"    return x + 1;\n"
        f"  }}\n"
        f"  /* PARENT_ONLY_BETWEEN_MARKER */\n"
        f"  function siblingBeta(y) {{\n"
        f"    /* sibling_beta_padding_to_exceed_64_bytes_and_stay_shared_in_parent */\n"
        f"    return y + 2;\n"
        f"  }}\n"
        f"  /* PARENT_ONLY_TRAILING_MARKER */\n"
        f"  return childAlpha(10) + siblingBeta(20);\n"
        f"}}\n"
        f"print(outerParent());\n"
    )

    cmd = [r for r in args.runner if r] + [args.exe, "-e", js]
    for flag, label in (("1", "FINAL"), ("2", "PASS2"), ("4", "PASS1"), ("7", "ALL")):
        env = dict(os.environ)
        env["QJS_DUMP_FLAGS"] = flag
        res = subprocess.run(cmd, capture_output=True, text=True, env=env)
        if res.returncode != 0:
            raise AssertionError(f"{label} failed ({res.returncode}): {res.stderr}")
        out = res.stdout
        assert "33\n" in out, f"{label}: missing runtime result 33"

        if flag == "1":
            sections = re.split(r"(?m)^(?=<cmdline>:\d+:\d+: function: )", out)
            alpha = [s for s in sections if "function: childAlpha" in s]
            beta = [s for s in sections if "function: siblingBeta" in s]
            parent = [s for s in sections if "function: outerParent" in s]
            assert len(alpha) == 1 and len(beta) == 1 and len(parent) == 1, (
                len(alpha),
                len(beta),
                len(parent),
            )
            a, b = alpha[0], beta[0]
            assert "PARENT_ONLY_BETWEEN_MARKER" not in a, a
            assert "siblingBeta" not in a, a
            assert "PARENT_ONLY_TRAILING_MARKER" not in a, a
            assert "return childAlpha(10)" not in a, a
            assert "return x + 1;" in a, a

            assert "PARENT_ONLY_TRAILING_MARKER" not in b, b
            assert "return childAlpha(10)" not in b, b
            assert "return y + 2;" in b, b
        else:
            blocks = re.split(r"(?m)^pass [12]\n", out)
            checked = 0
            for blk in blocks:
                first_line = blk.splitlines()[0] if blk.splitlines() else ""
                if "function childAlpha" in first_line:
                    checked += 1
                    assert "PARENT_ONLY_BETWEEN_MARKER" not in blk, blk
                    assert "siblingBeta" not in blk, blk
                    assert "PARENT_ONLY_TRAILING_MARKER" not in blk, blk
                elif "function siblingBeta" in first_line:
                    checked += 1
                    assert "PARENT_ONLY_TRAILING_MARKER" not in blk, blk
                    assert "return childAlpha(10)" not in blk, blk
            assert checked >= 2, f"{label}: expected >=2 child dump blocks, got {checked}"

    print("BYTECODE_DUMP_BOUNDS_PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
