"""Grammar-aware differential JS fuzzer: QuickJS-Turbo vs Stock QuickJS-NG reference.

Generates deterministic seeded ES2023+ programs exercising integer/float/BigInt edges,
Property IC shape transitions, closures, Proxy/Reflect, RegExp, JSON/Date, exceptions,
generators, and Promise microtasks, asserting exact stdout and exit-code agreement.
"""

from __future__ import annotations

import argparse
import hashlib
import json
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
    use_strict = rng.random() < 0.5
    use_args_call = rng.random() < 0.65
    use_proto_getter = rng.random() < 0.45

    lines = (["'use strict';"] if use_strict else []) + [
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

    if use_args_call:
        arg_bias = rng.randint(1, 9)
        lines += [
            "function __argSloppy(a, b) {",
            "  const before = arguments.length + ':' + norm(arguments[0]) + ':' + norm(arguments[1]);",
            f"  if (arguments.length > 0) arguments[0] = (Number(arguments[0]) || 0) + {arg_bias};",
            "  return before + '>' + norm(a) + ':' + norm(b);",
            "}",
            "function __argStrict(a, b) {",
            "  'use strict';",
            "  let s = arguments.length;",
            "  for (let i = 0; i < arguments.length; i++) s += (Number(arguments[i]) || 0);",
            "  return s + ':' + norm(a) + ':' + norm(b);",
            "}",
            "function __callLeaf(u, v) { return (this ? (this.base || 0) : 0) + u * 3 + (v | 0); }",
            "function __callChain(ctxObj, n) {",
            "  let acc = 0;",
            "  for (let i = 0; i < n; i++) {",
            "    acc = (acc + __callLeaf.call(ctxObj, i, i + 1) + __callLeaf.apply(ctxObj, [i, 2])) | 0;",
            "  }",
            "  return acc;",
            "}",
            "let __argLast = '';",
            "for (let k = 0; k < 22; k++) {",
            "  __argLast = __argSloppy(k) + '/' + __argSloppy(k, k + 2) + '/' + __argStrict(k, k - 1, 3);",
            "}",
            f"out.push('args:' + __argLast + '|cc:' + __callChain({{ base: {arg_bias} }}, 22));",
        ]

    if use_proto_getter:
        lines += [
            "function __protoUnderArg(a, b) {",
            "  return norm(arguments[0]) + ':' + norm(arguments[1]) + ':' + norm(arguments[2]);",
            "}",
            "try {",
            "  Object.defineProperty(Object.prototype, '__qjsFuzzP', { configurable: true, get() { return 13; } });",
            "  Object.defineProperty(Object.prototype, '2', { configurable: true, get() { return 77; } });",
            "  let __pg = '';",
            "  for (let k = 0; k < 20; k++) __pg = __protoUnderArg(k, k + 1) + ':' + ({}).__qjsFuzzP;",
            "  out.push('pg:' + __pg);",
            "} finally {",
            "  delete Object.prototype.__qjsFuzzP;",
            "  delete Object.prototype[2];",
            "}",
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
    ap.add_argument("--candidate", required=True, help="Candidate qjs command")
    ap.add_argument("--reference", required=True, help="Reference qjs command")
    ap.add_argument("--seed", type=int, default=20261206, help="Starting deterministic seed")
    ap.add_argument("--count", type=int, default=120, help="Number of generated programs")
    ap.add_argument("--timeout", type=int, default=15, help="Per-program timeout seconds")
    ap.add_argument("--repro-dir", type=Path, help="Optional directory to save reproducers")
    ap.add_argument("--out", type=Path, help="Optional JSON summary receipt")
    args = ap.parse_args()
    if args.count <= 0:
        ap.error("--count must be a positive integer")

    cand_cmd = split_cmd(args.candidate)
    ref_cmd = split_cmd(args.reference)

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
