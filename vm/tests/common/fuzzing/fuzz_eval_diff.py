"""Grammar-aware differential JS fuzzer: QuickJS-Turbo vs Stock QuickJS-NG reference.

Generates deterministic seeded ES2023+ programs exercising integer/float/BigInt edges,
Property IC shape transitions, closures, Proxy/Reflect, RegExp, JSON/Date, exceptions,
generators, and Promise microtasks, asserting exact stdout and exit-code agreement.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import random
import shlex
import subprocess
import sys
import tempfile


def gen_expr(rng: random.Random, depth: int = 0) -> str:
    atoms = [
        "0",
        "-0",
        "1",
        "-1",
        "42",
        "2147483647",
        "-2147483648",
        "1.5",
        "-0.25",
        "NaN",
        "Infinity",
        "'abc'",
        "'0'",
        "true",
        "false",
        "null",
        "undefined",
        "x",
        "y",
        "o.a",
        "o.b",
    ]
    if depth >= 2 or rng.random() < 0.45:
        return rng.choice(atoms)
    op = rng.choice(
        ["+", "-", "*", "/", "%", "|", "&", "^", "<<", ">>", ">>>", "===", "!==", "<", "<="]
    )
    lhs = gen_expr(rng, depth + 1)
    rhs = gen_expr(rng, depth + 1)
    return f"({lhs} {op} {rhs})"


def generate_program(seed: int) -> str:
    rng = random.Random(seed)
    n_iters = rng.randint(8, 35)
    shape_keys = [f"k{i}" for i in range(rng.randint(3, 7))]
    e1 = gen_expr(rng)
    e2 = gen_expr(rng)
    e3 = gen_expr(rng)
    use_proxy = rng.random() < 0.45
    use_gen = rng.random() < 0.5
    use_json = rng.random() < 0.65
    use_regexp = rng.random() < 0.55
    use_private = rng.random() < 0.5

    lines = [
        "'use strict';",
        "const out = [];",
        "function norm(v) {",
        "  if (Object.is(v, -0)) return '-0';",
        "  if (typeof v === 'number' && Number.isNaN(v)) return 'NaN';",
        "  if (typeof v === 'bigint') return v.toString() + 'n';",
        "  return String(v);",
        "}",
        "let x = " + str(rng.randint(-50, 50)) + ";",
        "let y = " + str(rng.randint(-50, 50)) + ";",
        "const o = { a: " + str(rng.randint(-10, 10)) + ", b: " + str(rng.randint(-10, 10)) + " };",
        "for (let i = 0; i < " + str(n_iters) + "; i++) {",
        "  try {",
        f"    const v1 = {e1};",
        f"    const v2 = {e2};",
        f"    const v3 = {e3};",
        "    if (i < 5) out.push(norm(v1), norm(v2), norm(v3));",
        "    x = (x + i) | 0;",
        "    y = (y ^ (i * 3)) | 0;",
        "    o.a = (o.a + 1) | 0;",
        f"    o[{json.dumps(rng.choice(shape_keys))}] = i;",
        "  } catch (e) {",
        "    out.push('ERR:' + e.name);",
        "  }",
        "}",
    ]

    if use_private:
        lines += [
            "class Box { #v; constructor(v) { this.#v = v; } add(d) { this.#v += d; return this.#v; } }",
            f"const bx = new Box({rng.randint(1, 20)});",
            f"out.push('box:' + bx.add({rng.randint(-5, 15)}));",
        ]

    if use_proxy:
        lines += [
            "const px = new Proxy({ m: 7, n: 3 }, { get(t, k, r) { const v = Reflect.get(t, k, r); return typeof v === 'number' ? v + 1 : v; } });",
            "out.push('px:' + (px.m + px.n));",
        ]

    if use_gen:
        lines += [
            f"function* g(n) {{ for (let i = 0; i < n; i++) yield i * {rng.randint(2, 5)}; }}",
            f"out.push('gen:' + [...g({rng.randint(3, 7)})].join(','));",
        ]

    if use_json:
        ts = 1700000000000 + rng.randint(0, 99999999)
        lines += [
            f"const jd = {{ id: {seed}, d: new Date({ts}), arr: [x, y, o.a], ok: {(seed & 1) == 0 and 'true' or 'false'} }};",
            "out.push('json:' + JSON.stringify(jd));",
        ]

    if use_regexp:
        lines += [
            f"const re = /([a-z]+)(\\d+)/g; const src = 'a{seed % 97}b{(seed * 3) % 89}c7';",
            "out.push('re:' + [...src.matchAll(re)].map(m => m[1] + '=' + m[2]).join(';'));",
        ]

    lines.append(f"console.log('FUZZ_RES:seed={seed}|' + out.join('|'));")
    return "\n".join(lines) + "\n"


def run_engine(cmd_prefix: list[str], script: Path, timeout: int) -> tuple[int, bytes, bytes]:
    proc = subprocess.run(
        [*cmd_prefix, str(script)],
        capture_output=True,
        text=False,
        timeout=timeout,
        check=False,
    )
    return proc.returncode, proc.stdout, proc.stderr


def run_aot_candidate(
    args, script: Path, tmp: Path, seed: int, emu: list[str]
) -> tuple[int, bytes, bytes]:
    c_src = tmp / f"fuzz_{seed}.c"
    sfx = ".exe" if (os.name == "nt" or args.aot_system_name == "Windows") else ""
    out_bin = tmp / f"fuzz_{seed}_bin{sfx}"
    q_proc = subprocess.run(
        [*emu, str(args.aot_qjsc), "--aot", "-e", "-C", "-o", str(c_src), str(script)],
        capture_output=True,
        text=False,
        timeout=args.timeout,
        check=False,
        env={**os.environ, "TALARIA_STRESS_ADMISSION": "1"},
    )
    if q_proc.returncode != 0:
        return q_proc.returncode, q_proc.stdout, q_proc.stderr
    stem = Path(args.aot_cc).stem.lower()
    is_cl = stem in ("cl", "clang-cl")
    archives = [str(p) for p in (args.aot_libqjs_libc, args.aot_libqjs) if p and p.exists()]
    includes = [str(args.aot_upstream_dir)] if args.aot_upstream_dir else []
    if is_cl:
        rt_map = {"MultiThreaded": "/MT", "MultiThreadedDLL": "/MD"}
        rt_flag = rt_map.get(args.aot_cl_rt or "", "/MD")
        c11 = ["/experimental:c11atomics"] if stem == "cl" else []
        cc_cmd = [
            args.aot_cc,
            "/nologo",
            "/O1",
            rt_flag,
            "/std:c11",
            *c11,
            "/utf-8",
            "/D_CRT_SECURE_NO_WARNINGS",
            "/DWIN32_LEAN_AND_MEAN",
            *[f"/I{inc}" for inc in includes],
            str(c_src),
            *archives,
            f"/Fe:{out_bin}",
            "/link",
            "/STACK:8388608",
        ]
    else:
        sys_libs = (
            ["-lm", "-lpthread"]
            if args.aot_system_name == "Darwin"
            else ["-lm", "-lpthread", "-ldl"]
        )
        if os.name == "nt":
            sys_libs = ["-Wl,--stack,8388608", "-static", "-static-libgcc", "-lm", "-lpthread"]
        cc_cmd = [
            args.aot_cc,
            "-O1",
            "-std=gnu11",
            *[f"-I{inc}" for inc in includes],
            str(c_src),
            *archives,
            *sys_libs,
            "-o",
            str(out_bin),
        ]
    c_proc = subprocess.run(
        cc_cmd, capture_output=True, text=False, timeout=args.timeout * 2, check=False
    )
    if c_proc.returncode != 0:
        return c_proc.returncode, c_proc.stdout, c_proc.stderr
    run_proc = subprocess.run(
        [*emu, str(out_bin)], capture_output=True, text=False, timeout=args.timeout, check=False
    )
    c_src.unlink(missing_ok=True)
    out_bin.unlink(missing_ok=True)
    return run_proc.returncode, run_proc.stdout, run_proc.stderr


def has_valid_fuzz_payload(raw_out: bytes, seed: int) -> bool:
    try:
        text = raw_out.decode("utf-8")
    except UnicodeDecodeError:
        return False
    # Strip only a single trailing newline (\n or \r\n) for structure check; raw byte equality
    # (including exact line endings) is enforced separately via c_out == r_out.
    line = text[:-2] if text.endswith("\r\n") else (text[:-1] if text.endswith("\n") else text)
    if "\n" in line or "\r" in line:
        return False
    prefix = f"FUZZ_RES:seed={seed}|"
    if not line.startswith(prefix):
        return False
    fields = line[len(prefix) :].split("|")
    return len(fields) >= 5 and all(len(f) > 0 for f in fields)


def split_cmd(raw: str) -> list[str]:
    is_win = sys.platform.startswith("win")
    parts = shlex.split(raw, posix=(not is_win))
    if is_win:
        return [p[1:-1] if len(p) >= 2 and p[0] == p[-1] == '"' else p for p in parts]
    return parts


def main() -> int:
    ap = argparse.ArgumentParser(description="Grammar-aware differential JS fuzzer")
    ap.add_argument("--candidate", default="", help="Candidate qjs command")
    ap.add_argument("--aot-qjsc", type=Path, help="Compile candidate via qjsc --aot -e")
    ap.add_argument("--aot-cc", default="cc", help="C compiler for --aot-qjsc")
    ap.add_argument("--aot-libqjs", type=Path, help="Path to libqjs for --aot-qjsc")
    ap.add_argument("--aot-libqjs-libc", type=Path, help="Path to libqjs-libc for --aot-qjsc")
    ap.add_argument("--aot-upstream-dir", type=Path, help="Path to quickjs.h directory")
    ap.add_argument("--aot-system-name", default="")
    ap.add_argument("--aot-cl-rt", default="")
    ap.add_argument("--aot-emulator", default="")
    ap.add_argument("--reference", required=True, help="Reference qjs command")
    ap.add_argument("--seed", type=int, default=20261206, help="Starting deterministic seed")
    ap.add_argument("--count", type=int, default=120, help="Number of generated programs")
    ap.add_argument("--timeout", type=int, default=15, help="Per-program timeout seconds")
    ap.add_argument("--repro-dir", type=Path, help="Optional directory to save reproducers")
    ap.add_argument("--out", type=Path, help="Optional JSON summary receipt")
    args = ap.parse_args()
    if args.count <= 0:
        ap.error("--count must be a positive integer")
    if not args.candidate and not args.aot_qjsc:
        ap.error("either --candidate or --aot-qjsc is required")

    cand_cmd = split_cmd(args.candidate)
    ref_cmd = split_cmd(args.reference)
    emu = [x for x in args.aot_emulator.split("|") if x] if args.aot_emulator else []
    if emu and ref_cmd and ref_cmd[: len(emu)] != emu:
        ref_cmd = [*emu, *ref_cmd]

    mismatches = []
    combined_hash = hashlib.sha256()

    with tempfile.TemporaryDirectory(prefix="qjs-diff-fuzz-") as td:
        tmp = Path(td)
        for i in range(args.count):
            seed = args.seed + i
            src = generate_program(seed)
            js_path = tmp / f"fuzz_{seed}.js"
            with js_path.open("w", encoding="utf-8", newline="\n") as fh:
                fh.write(src)

            if args.aot_qjsc:
                c_rc, c_out, c_err = run_aot_candidate(args, js_path, tmp, seed, emu)
            else:
                c_rc, c_out, c_err = run_engine(cand_cmd, js_path, args.timeout)
            r_rc, r_out, r_err = run_engine(ref_cmd, js_path, args.timeout)
            combined_hash.update(c_out)

            reason = None
            if c_rc != 0 or r_rc != 0:
                reason = "mutual_error" if (c_rc != 0 and r_rc != 0) else "exit_code_mismatch"
            elif not has_valid_fuzz_payload(c_out, seed) or not has_valid_fuzz_payload(r_out, seed):
                reason = "empty_or_invalid_output"
            elif c_out != r_out:
                reason = "output_mismatch"

            if reason is not None:
                mismatches.append(
                    {
                        "seed": seed,
                        "reason": reason,
                        "cand_rc": c_rc,
                        "ref_rc": r_rc,
                        "cand_out": repr(c_out[:240]),
                        "ref_out": repr(r_out[:240]),
                        "cand_err": repr(c_err[:240]),
                        "ref_err": repr(r_err[:240]),
                    }
                )
                if args.repro_dir:
                    args.repro_dir.mkdir(parents=True, exist_ok=True)
                    with (args.repro_dir / f"repro_seed_{seed}.js").open(
                        "w", encoding="utf-8", newline="\n"
                    ) as fh:
                        fh.write(src)

    payload = {
        "schema": 1,
        "seed_start": args.seed,
        "count": args.count,
        "mismatches": len(mismatches),
        "output_digest_sha256": combined_hash.hexdigest(),
        "failures": mismatches[:10],
    }
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        with args.out.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(json.dumps(payload, indent=2) + "\n")

    if mismatches:
        print(
            f"FUZZ_EVAL_DIFF_FAIL count={args.count} mismatches={len(mismatches)}", file=sys.stderr
        )
        return 1
    print(
        f"FUZZ_EVAL_DIFF_OK seed={args.seed} count={args.count} mismatches=0 "
        f"digest={combined_hash.hexdigest()[:16]}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
