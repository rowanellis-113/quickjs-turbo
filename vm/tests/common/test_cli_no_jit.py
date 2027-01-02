"""End-to-end verification of `qjs --no-jit` CLI flag."""

import argparse
import os
import subprocess


HOT_WORKLOAD = (
    "function hotSum(n) {"
    "  let s = 0;"
    "  for (let i = 0; i < n; i++) s += (i & 7);"
    "  return s;"
    "}"
    "let total = 0;"
    "for (let k = 0; k < 60; k++) total += hotSum(80);"
    "let m = 0;"
    "const re = /ab+c/;"
    "for (let k = 0; k < 60; k++) if (re.test('xxabbbcyy')) m++;"
    "if (total !== 16800 || m !== 60) throw new Error('bad:' + total + ':' + m);"
    "console.log('NO_JIT_CLI_OK:' + total + ':' + m);"
)


def run_qjs(cmd_prefix, args, extra_env=None):
    env = os.environ.copy()
    if extra_env:
        env.update(extra_env)
    return subprocess.run(
        cmd_prefix + args,
        capture_output=True,
        text=True,
        timeout=60,
        env=env,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, help="Path to qjs executable")
    parser.add_argument(
        "--runner", nargs=argparse.REMAINDER, default=[], help="Optional cross-compiling emulator"
    )
    args = parser.parse_args()

    cmd_prefix = list(args.runner) + [args.exe]

    help_res = run_qjs(cmd_prefix, ["--help"])
    help_text = help_res.stdout + help_res.stderr
    assert "--no-jit" in help_text, f"--no-jit missing from qjs --help:\n{help_text}"

    # Under QJS_BASELINE_JIT_VERBOSE=1 / QJS_WASM_JIT=1, --no-jit must still take
    # precedence and suppress TJIT/WJIT compilation.
    no_jit_res = run_qjs(
        cmd_prefix,
        ["--no-jit", "-e", HOT_WORKLOAD],
        extra_env={"QJS_BASELINE_JIT_VERBOSE": "1", "QJS_WASM_JIT": "1"},
    )
    assert no_jit_res.returncode == 0, (
        f"qjs --no-jit failed rc={no_jit_res.returncode}\n"
        f"stdout={no_jit_res.stdout}\nstderr={no_jit_res.stderr}"
    )
    assert "NO_JIT_CLI_OK:16800:60" in no_jit_res.stdout, (
        f"unexpected stdout: {no_jit_res.stdout!r}"
    )
    assert "[tjit]" not in no_jit_res.stderr, (
        f"--no-jit still compiled TJIT code:\n{no_jit_res.stderr}"
    )

    # Default (JIT enabled) must produce the exact same output; also pass
    # QJS_BASELINE_JIT_VERBOSE=1 so native TJIT builds exercise the positive control.
    def_res = run_qjs(
        cmd_prefix,
        ["-e", HOT_WORKLOAD],
        extra_env={"QJS_BASELINE_JIT_VERBOSE": "1"},
    )
    assert def_res.returncode == 0, (
        f"qjs default failed rc={def_res.returncode}\n"
        f"stdout={def_res.stdout}\nstderr={def_res.stderr}"
    )
    assert "NO_JIT_CLI_OK:16800:60" in def_res.stdout, f"unexpected stdout: {def_res.stdout!r}"
    if "[tjit]" in def_res.stderr:
        assert "[tjit]" not in no_jit_res.stderr

    print("CLI_NO_JIT_PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
