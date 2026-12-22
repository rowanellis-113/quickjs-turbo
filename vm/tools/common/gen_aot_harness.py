#!/usr/bin/env python3
"""Build-time AOT kernel & source-map generator driving self-hosted qjsc --aot-harness.

Extracts JS workloads from existing QuickJS-Turbo C harnesses, upstream QuickJS tests,
and official Test262 suites, strips Node.js from PATH to enforce 100% self-hosted qjsc
execution, and emits a single C source file containing the compiled Zero-Frame C kernels
plus an O(1) source lookup table.
"""

from __future__ import annotations

import argparse
import ast
import os
import shutil
from pathlib import Path
import re
import struct
import subprocess
import tempfile

JS_TOKENS = (
    "0",
    "-0",
    "1",
    "-1",
    "2147483647",
    "-2147483648",
    "0.5",
    "NaN",
    "null",
    "true",
    "false",
    "undefined",
    "1n",
    "-1n",
    " + ",
    " - ",
    " * ",
    " | ",
    " ^ ",
    " >>> ",
    " === ",
    " !== ",
    "?.a",
    "[0]",
    ".x",
    "delete o.x;",
    "break;",
    "continue;",
    "Object.keys(o).length",
    ".replace(/a+/g,'b')",
    ".split(/[,;]/,2)",
    "new Proxy({}, {})",
)
SYNTH_OPS = ("+", "-", "*", "|", "&", "^", ">>>", "<<", "==", "===", "<")
SYNTH_VALS = (
    "0",
    "-0",
    "1",
    "-1",
    "2",
    "7",
    "0x7ffffffe",
    "-0x80000000",
    "1.5",
    "-2.25",
    "NaN",
    "true",
    "false",
    "null",
    "undefined",
    "'s'",
    "'12'",
)


def xorshift32(state: list[int]) -> int:
    x = (state[0] & 0xFFFFFFFF) or 0x9E3779B9
    x = (x ^ ((x << 13) & 0xFFFFFFFF)) & 0xFFFFFFFF
    x = (x ^ (x >> 17)) & 0xFFFFFFFF
    x = (x ^ ((x << 5) & 0xFFFFFFFF)) & 0xFFFFFFFF
    state[0] = x
    return x


def to_i32(u: int) -> int:
    u &= 0xFFFFFFFF
    return u - 0x100000000 if (u & 0x80000000) else u


def custom_mutate(data: bytearray, max_size: int, seed: int) -> bytearray:
    rng = [seed & 0xFFFFFFFF if (seed & 0xFFFFFFFF) else 1]
    size = len(data)
    if size == 0 or max_size < 16:
        return data
    action = xorshift32(rng) % 4
    if action == 0 and size >= 4:
        pos = xorshift32(rng) % size
        chars = b"012379+-*^|&<>="
        data[pos] = chars[xorshift32(rng) % len(chars)]
        return data
    if action == 3 and size >= 12:
        del_len = 1 + (xorshift32(rng) % 6)
        pos = xorshift32(rng) % (size - del_len)
        del data[pos : pos + del_len]
        return data
    tok = JS_TOKENS[xorshift32(rng) % len(JS_TOKENS)].encode("utf-8")
    if size + len(tok) < max_size:
        pos = xorshift32(rng) % (size + 1)
        data[pos:pos] = tok
    return data


def synthesize_fuzz_tjit_program(seed: int) -> bytes:
    rng = [((seed * 2654435761) + 17) & 0xFFFFFFFF]
    op1 = SYNTH_OPS[xorshift32(rng) % 11]
    op2 = SYNTH_OPS[xorshift32(rng) % 11]
    v1 = SYNTH_VALS[xorshift32(rng) % 17]
    v2 = SYNTH_VALS[xorshift32(rng) % 17]
    v3 = SYNTH_VALS[xorshift32(rng) % 17]
    n_iters = 8 + (xorshift32(rng) % 26)
    variant = seed % 10

    if variant == 0:
        s = (
            f"function leaf(a, b) {{ return (a {op1} b) {op2} ({v1}); }}\n"
            f"function run() {{\n"
            f"  let acc = {v2};\n"
            f"  const arr = [{{x:1,y:2}}, {{y:3,x:4,z:5}}, {{a:0,x:{v1},y:{v3}}}];\n"
            f"  for (let i = 0; i < {n_iters}; i++) {{\n"
            f"    const o = arr[i % 3];\n"
            f"    const fn = (k) => leaf(o.x, k);\n"
            f"    acc = leaf(acc, fn(i));\n"
            f"  }}\n"
            f"  return String(acc) + ':' + (1 / acc === -Infinity);\n"
            f"}}\n"
            f"run();\n"
        )
    elif variant == 1:
        throw_at = xorshift32(rng) % 8
        s = (
            f"function f(a, stop) {{\n"
            f"  let log = [];\n"
            f"  try {{\n"
            f"    for (const x of a) {{\n"
            f"      try {{\n"
            f"        if (x === stop) throw new RangeError('t' + x);\n"
            f"        if (x === {throw_at}) break;\n"
            f"        log.push(x {op1} ({v1}));\n"
            f"      }} finally {{\n"
            f"        log.push('F' + x);\n"
            f"      }}\n"
            f"    }}\n"
            f"  }} catch (e) {{\n"
            f"    log.push(e.name + ':' + e.message);\n"
            f"  }}\n"
            f"  return JSON.stringify(log);\n"
            f"}}\n"
            f"let r = '';\n"
            f"for (let i = 0; i < {n_iters}; i++) r = f([0,1,2,3,4,5,6], i % 7);\n"
            f"r;\n"
        )
    elif variant == 2:
        s = (
            f"function P() {{}}\n"
            f"P.prototype.k = {v1};\n"
            f"function pair(i) {{ return {{ u: i {op1} ({v2}), v: (i * 3) | 0 }}; }}\n"
            f"function step(n) {{\n"
            f"  let out = [];\n"
            f"  const p = new P();\n"
            f"  for (let i = 0; i < n; i++) {{\n"
            f"    if (i === (n >> 1)) P.prototype.k = {v3};\n"
            f"    const {{ u, v }} = pair(i);\n"
            f"    switch (i & 3) {{\n"
            f"      case 0: out.push(u); break;\n"
            f"      case 1: out.push(v); break;\n"
            f"      default: out.push(p.k);\n"
            f"    }}\n"
            f"  }}\n"
            f"  return JSON.stringify(out);\n"
            f"}}\n"
            f"let s = ''; for (let r = 0; r < 12; r++) s = step({n_iters});\n"
            f"s;\n"
        )
    elif variant == 3:
        b1 = to_i32(xorshift32(rng))
        b2 = to_i32(xorshift32(rng) | 1)
        s = (
            f"function biWork(a, b, n) {{\n"
            f"  let x = BigInt(a), y = BigInt(b) | 1n;\n"
            f"  for (let i = 0; i < n; i++) {{\n"
            f"    x = (x * y + BigInt(i)) - (x / y);\n"
            f"    if ((x % 3n) === 0n) x = -x;\n"
            f"  }}\n"
            f"  return x.toString() + ':' + (x < y);\n"
            f"}}\n"
            f"let last = '';\n"
            f"for (let k = 0; k < 15; k++) last = biWork({b1}, {b2}, {8 + (n_iters % 12)});\n"
            f"last;\n"
        )
    elif variant == 4:
        s = (
            f"function* g(n) {{\n"
            f"  for (let i = 0; i < n; i++) yield (i {op1} ({v1}));\n"
            f"}}\n"
            f"async function runAsync(n) {{\n"
            f"  let acc = [];\n"
            f"  for (const v of g(n)) {{\n"
            f"    acc.push(await Promise.resolve(v));\n"
            f"  }}\n"
            f"  globalThis.__res = JSON.stringify(acc);\n"
            f"}}\n"
            f"for (let k = 0; k < 12; k++) runAsync({4 + (n_iters % 8)});\n"
            f"globalThis.__res;\n"
        )
    elif variant == 5:
        s = (
            f"function callee(a, b, c) {{\n"
            f"  return String(a) + '|' + String(b) + '|' + String(c);\n"
            f"}}\n"
            f"function testProxy(n) {{\n"
            f"  const target = {{ a: {v1}, b: {v2} }};\n"
            f"  const px = new Proxy(target, {{\n"
            f"    get(t, p) {{\n"
            f"      if (p === 'a') t['dyn_' + n] = 1;\n"
            f"      return t[p];\n"
            f"    }}\n"
            f"  }});\n"
            f"  let r = '';\n"
            f"  for (let i = 0; i < n; i++) {{\n"
            f"    r = (i & 1) ? callee(px.a) : callee(px.a, px.b, i, 'extra');\n"
            f"  }}\n"
            f"  return r;\n"
            f"}}\n"
            f"let out = ''; for (let k = 1; k <= 14; k++) out = testProxy(k);\n"
            f"out;\n"
        )
    elif variant == 6:
        flip = 3 + (n_iters >> 1)
        s = (
            f"class B {{ constructor(w) {{ this.w = w; }} calc(x) {{ return (this.w {op1} x) {op2} ({v1}); }} }}\n"
            f"class C1 extends B {{ constructor(w) {{ super(w); this.p1 = 1; }} }}\n"
            f"class C2 extends B {{ constructor(w) {{ super(w); this.p2 = 2; this.q = 3; }} }}\n"
            f"class C3 extends C1 {{ calc(x) {{ return String(this.w) + ':' + String(x); }} }}\n"
            f"function runPic(n) {{\n"
            f"  const xs = [new B(2), new C1(5), new C2(9), new C3(4)];\n"
            f"  let out = [];\n"
            f"  for (let i = 0; i < n; i++) {{\n"
            f"    if (i === {flip}) B.prototype.calc = function(z) {{ return (this.w - z) | 0; }};\n"
            f"    out.push(xs[i & 3].calc(i));\n"
            f"  }}\n"
            f"  return JSON.stringify(out);\n"
            f"}}\n"
            f"runPic({n_iters});\n"
        )
    elif variant == 7:
        lim = 1 + (xorshift32(rng) % 4)
        s = (
            f"const rxs = [/^(?<h>[a-z]+)-(\\d+)$/, /(a+)+b/, /[0-9]+/y, /[,;|]+/, /\\s+/g, /([xy])\\1/];\n"
            f"function lex(i) {{\n"
            f"  const s = 'ab-42 ; xx  aaab,cd|' + String(i);\n"
            f"  const m = rxs[0].exec('tok-' + i);\n"
            f"  const bt = rxs[1].test((i & 1) ? 'aaaaab' : 'aaaaac');\n"
            f"  rxs[2].lastIndex = 3;\n"
            f"  const st = rxs[2].test('id=987');\n"
            f"  const cl = s.replace(rxs[4], '_');\n"
            f"  const sp = cl.split(rxs[3], {lim});\n"
            f"  return (m ? m.groups.h + m[2] : '') + ':' + bt + st + ':' + sp.join('/') + ':' + rxs[5].test(cl);\n"
            f"}}\n"
            f"let acc = ''; for (let i = 0; i < {n_iters}; i++) acc = lex(i);\n"
            f"acc;\n"
        )
    elif variant == 8:
        s = (
            f"let Cfg = {{ K: {v1} }};\n"
            f"class Sub {{ constructor(u) {{ this.u = u; this.tag = 'S'; }} }}\n"
            f"class Node {{\n"
            f"  constructor(x) {{\n"
            f"    let l0=1,l1=2,l2=3,l3=4,l4=5,l5=6;\n"
            f"    this.x = x; this.sum = (l0+l1+l2+l3+l4+l5) {op1} ({v2});\n"
            f"    this.arr = [x]; this.meta = {{ ok: !x }};\n"
            f"    this.sub = new Sub(x); this.k = Cfg.K;\n"
            f"  }}\n"
            f"}}\n"
            f"class SubNode extends Node {{}}\n"
            f"function build(n) {{\n"
            f"  let log = [];\n"
            f"  for (let i = 0; i < n; i++) {{\n"
            f"    if (i === (n >> 1)) Cfg.K = {v3};\n"
            f"    if (i === n - 2) Object.defineProperty(Cfg, 'K', {{ get() {{ return 99; }}, configurable: true }});\n"
            f"    const o = (i & 1) ? new Node(i) : new SubNode(i);\n"
            f"    log.push(String(o.k) + ':' + Object.keys(o).length + ':' + o.sub.u);\n"
            f"  }}\n"
            f"  return log.join(',');\n"
            f"}}\n"
            f"build({n_iters});\n"
        )
    else:
        base_ov = 2147483640 if (xorshift32(rng) & 1) else -2147483640
        s = (
            f"function hofAndDfg(n) {{\n"
            f"  let v = {base_ov};\n"
            f"  const a = [];\n"
            f"  for (let i = 0; i < n; i++) {{\n"
            f"    v = (i & 1) ? (v + i) : (v - (i {op1} 3));\n"
            f"    a.push((i * 17) ^ 5);\n"
            f"  }}\n"
            f"  a.sort((x, y) => (x | 0) - (y | 0));\n"
            f"  const s = a.map(x => x + 1).reduce((p, c) => p + c, 0);\n"
            f"  return String(v) + ':' + String(s) + ':' + a.length;\n"
            f"}}\n"
            f"let r = ''; for (let k = 4; k < {8 + (n_iters % 14)}; k++) r = hofAndDfg(k);\n"
            f"r;\n"
        )
    return s.encode("utf-8")[:4095]


def extract_c_js_literals(c_path: Path) -> list[tuple[str, bytes]]:
    text = c_path.read_text(encoding="utf-8")
    # Strip block and line comments while keeping string literals intact.
    token_re = re.compile(r'"(?:\\.|[^"\\])*"|/\*.*?\*/|//[^\n]*', re.S)
    cleaned_parts: list[str] = []
    pos = 0
    for m in token_re.finditer(text):
        cleaned_parts.append(text[pos : m.start()])
        tok = m.group(0)
        if tok.startswith('"'):
            cleaned_parts.append(tok)
        else:
            cleaned_parts.append(" ")
        pos = m.end()
    cleaned_parts.append(text[pos:])
    cleaned = "".join(cleaned_parts)

    out: list[tuple[str, bytes]] = []
    for idx, blk in enumerate(re.finditer(r'(?:"(?:\\.|[^"\\])*"\s*)+', cleaned)):
        pieces: list[str] = []
        ok = True
        for lm in re.finditer(r'"((?:\\.|[^"\\])*)"', blk.group(0)):
            try:
                pieces.append(ast.literal_eval('"' + lm.group(1) + '"'))
            except Exception:
                ok = False
                break
        if not ok:
            continue
        joined = "".join(pieces)
        if len(joined) >= 24 and ("function" in joined or "=>" in joined):
            out.append((f"{c_path.name}:{idx}", joined.encode("utf-8")))
    return out


def stripped_node_env(qjsc_path: Path, stress_admission: bool) -> dict[str, str]:
    env = dict(os.environ)
    qdir = str(qjsc_path.resolve().parent)
    kept_dirs: list[str] = [qdir]
    for d in env.get("PATH", "").split(os.pathsep):
        if not d:
            continue
        p = Path(d)
        if any((p / nm).exists() for nm in ("node", "node.exe", "nodejs", "nodejs.exe")):
            continue
        kept_dirs.append(d)
    env["PATH"] = os.pathsep.join(kept_dirs)
    for k in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
        prev = env.get(k, "")
        env[k] = f"{qdir}{os.pathsep}{prev}" if prev else qdir
    prev_asan = env.get("ASAN_OPTIONS", "")
    asan_base = "detect_stack_use_after_return=0:allocator_may_return_null=1"
    env["ASAN_OPTIONS"] = f"{asan_base}:{prev_asan}" if prev_asan else asan_base
    if stress_admission:
        env["TALARIA_STRESS_ADMISSION"] = "1"
    return env


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--qjsc", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--c-source", type=Path, action="append", default=[])
    ap.add_argument("--js-dir", type=Path, action="append", default=[])
    ap.add_argument("--test262-dir", type=Path)
    ap.add_argument("--fuzz-tjit-seeds", type=int, default=0)
    ap.add_argument("--stress-admission", action="store_true")
    ap.add_argument("--emulator", default="")
    args = ap.parse_args()

    records: list[tuple[str, bytes]] = []
    seen_payloads: set[bytes] = set()

    def add_record(label: str, payload: bytes) -> None:
        if not payload or b"\x00" in payload or payload in seen_payloads:
            return
        seen_payloads.add(payload)
        records.append((label, payload))

    for c_src in args.c_source:
        for lbl, payload in extract_c_js_literals(c_src):
            add_record(lbl, payload)

    if args.fuzz_tjit_seeds > 0:
        for i in range(args.fuzz_tjit_seeds):
            prog = synthesize_fuzz_tjit_program(i + 1)
            add_record(f"fuzz_seed_{i + 1}", prog)
            if (i & 1) == 1:
                mut = bytes(custom_mutate(bytearray(prog), 4095, (i * 977 + 3) & 0xFFFFFFFF))
                add_record(f"fuzz_mut_{i + 1}", mut)

    for js_dir in args.js_dir:
        if js_dir.is_dir():
            for p in sorted(js_dir.rglob("*.js")):
                add_record(p.name, p.read_bytes())

    if args.test262_dir and (args.test262_dir / "harness").is_dir():
        for p in sorted((args.test262_dir / "harness").rglob("*.js")):
            add_record(f"harness/{p.name}", p.read_bytes())
        for sub in (
            "staging",
            "language/statements/for",
            "language/statements/while",
            "language/statements/do-while",
            "built-ins/Math",
            "built-ins/TypedArray",
        ):
            sub_dir = args.test262_dir / "test" / sub
            if sub_dir.is_dir():
                for p in sorted(sub_dir.rglob("*.js")):
                    raw = p.read_bytes()
                    if b"negative:" in raw:
                        continue
                    if (b"function" in raw or b"=>" in raw) and (b"for" in raw or b"while" in raw):
                        add_record(f"{sub}/{p.name}", raw)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="qjs-aot-gen-") as td:
        manifest_path = Path(td) / "manifest.bin"
        with manifest_path.open("wb") as fh:
            for lbl, payload in records:
                lbl_b = lbl.encode("utf-8")
                fh.write(struct.pack("<I", len(lbl_b)))
                fh.write(lbl_b)
                fh.write(struct.pack("<I", len(payload)))
                fh.write(payload)

        emu = [tok for tok in args.emulator.split("|") if tok] if args.emulator else []
        if emu and "/" not in emu[0] and "\\" not in emu[0]:
            resolved_emu = shutil.which(emu[0])
            if resolved_emu:
                emu[0] = resolved_emu
        cmd = [*emu, str(args.qjsc), "--aot-harness", str(manifest_path), "-o", str(args.output)]
        subprocess.run(cmd, check=True, env=stripped_node_env(args.qjsc, args.stress_admission))

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
