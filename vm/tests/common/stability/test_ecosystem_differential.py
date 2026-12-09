"""Differential standard-compliance & real-world ecosystem oracle for QuickJS-Turbo.

Compares a QuickJS-Turbo candidate binary against a Stock QuickJS-NG reference binary
(or PORTABLE reference) across real-world JS workloads and ES2023+ semantic edge cases,
asserting exact stdout and exit-code equivalence.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

WORKLOADS: list[tuple[str, str]] = [
    (
        "json_date_orders",
        """
        const base = Date.UTC(2026, 11, 6, 10, 20, 30, 456);
        const orders = [];
        for (let i = 0; i < 64; i++) {
          orders.push({
            id: "ORD-" + (1000 + i),
            qty: (i % 7) + 1,
            price: Number((12.34 * (i + 1)).toFixed(2)),
            created: new Date(base + i * 86400000),
            meta: i % 3 === 0 ? { vip: true, tags: ["a", "b\\nc", "d\\"e"] } : null,
          });
        }
        const raw = JSON.stringify(orders);
        const rt = JSON.parse(raw);
        let h = 2166136261;
        for (let i = 0; i < raw.length; i++) h = Math.imul(h ^ raw.charCodeAt(i), 16777619) >>> 0;
        console.log(rt.length, rt[63].created, h);
        """,
    ),
    (
        "recursive_js_tokenizer",
        """
        function tokenize(src) {
          const toks = [];
          let i = 0;
          while (i < src.length) {
            const c = src.charCodeAt(i);
            if (c <= 32) { i++; continue; }
            if ((c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95) {
              const s = i++;
              while (i < src.length && /[A-Za-z0-9_]/.test(src[i])) i++;
              toks.push("ID:" + src.slice(s, i));
            } else if (c >= 48 && c <= 57) {
              const s = i++;
              while (i < src.length && /[0-9.]/.test(src[i])) i++;
              toks.push("NUM:" + src.slice(s, i));
            } else {
              toks.push("OP:" + src[i++]);
            }
          }
          return toks;
        }
        const sample = "function fib(n){return n<=1?n:fib(n-1)+fib(n-2);} const r=fib(10)+3.14;";
        const out = tokenize(sample.repeat(20));
        console.log(out.length, out[0], out[out.length - 1]);
        """,
    ),
    (
        "bigint_modular_arith",
        """
        function modPow(base, exp, mod) {
          let r = 1n, b = base % mod, e = exp;
          while (e > 0n) {
            if (e & 1n) r = (r * b) % mod;
            b = (b * b) % mod;
            e >>= 1n;
          }
          return r;
        }
        const p = (1n << 255n) - 19n;
        const a = modPow(9n, (p - 1n) >> 1n, p);
        const b = modPow(123456789012345678901234567890n, 65537n, p);
        console.log(a.toString(16), b.toString(16));
        """,
    ),
    (
        "proxy_reflect_membrane",
        """
        const trace = [];
        function wrap(obj) {
          return new Proxy(obj, {
            get(t, k, r) { trace.push("get:" + String(k)); return Reflect.get(t, k, r); },
            set(t, k, v, r) { trace.push("set:" + String(k)); return Reflect.set(t, k, v, r); },
            has(t, k) { trace.push("has:" + String(k)); return Reflect.has(t, k); },
            deleteProperty(t, k) { trace.push("del:" + String(k)); return Reflect.deleteProperty(t, k); },
          });
        }
        const p = wrap({ x: 10, y: 20 });
        p.z = p.x + p.y;
        const hasY = "y" in p;
        delete p.x;
        console.log(p.z, hasY, Reflect.ownKeys(p).join(","), trace.join("|"));
        """,
    ),
    (
        "promise_async_generator_order",
        """
        const events = [];
        async function* stream(n) {
          for (let i = 1; i <= n; i++) {
            await Promise.resolve();
            events.push("yield:" + i);
            yield i * 10;
          }
        }
        (async () => {
          let sum = 0;
          for await (const v of stream(5)) {
            events.push("recv:" + v);
            sum += v;
          }
          console.log(sum, events.join(","));
        })();
        """,
    ),
    (
        "regexp_unicode_lookbehind",
        """
        const s = "item_1=100; item_2=250; café_3=400; π_4=550";
        const re = /(?<=^|;\\s*)(?<key>[\\p{L}0-9_]+)=(?<val>\\d+)/gu;
        const pairs = [...s.matchAll(re)].map(m => `${m.groups.key}:${m.groups.val}`);
        const replaced = s.replace(/(\\d+)/g, (m, d, off) => String(Number(d) + off));
        console.log(pairs.join("|"), replaced);
        """,
    ),
    (
        "array_sort_splice_stability",
        """
        const rows = [];
        for (let i = 0; i < 80; i++) rows.push({ k: i % 11, id: i });
        rows.sort((a, b) => a.k - b.k);
        const spliced = rows.splice(15, 10, { k: -1, id: 999 });
        const check = rows.slice(0, 20).map(r => r.k + ":" + r.id).join(",");
        console.log(rows.length, spliced.length, check);
        """,
    ),
    (
        "typed_array_dataview_endian",
        """
        const ab = new ArrayBuffer(32);
        const dv = new DataView(ab);
        dv.setFloat64(0, Math.PI, true);
        dv.setFloat64(8, -0.0, false);
        dv.setInt32(16, -0x1234567, true);
        dv.setBigInt64(24, -9007199254740993n, false);
        const u8 = new Uint8Array(ab);
        console.log(
          dv.getFloat64(0, true).toFixed(12),
          Object.is(dv.getFloat64(8, false), -0),
          dv.getInt32(16, true),
          dv.getBigInt64(24, false).toString(),
          Array.from(u8.slice(0, 8)).join(",")
        );
        """,
    ),
    (
        "class_private_brand_checks",
        """
        class Account {
          #bal = 0;
          constructor(v) { this.#bal = v; }
          deposit(v) { this.#bal += v; return this.#bal; }
          static isAccount(o) { return #bal in o; }
          static read(o) { return o.#bal; }
        }
        const a = new Account(50);
        a.deposit(25);
        let brandErr = false;
        try { Account.read({}); } catch (e) { brandErr = e instanceof TypeError; }
        console.log(Account.isAccount(a), Account.isAccount({}), Account.read(a), brandErr);
        """,
    ),
    (
        "property_enumeration_ic_transitions",
        """
        function mk(i) {
          const o = {};
          o[String(i % 3)] = i;
          o.b = i + 1;
          o.a = i + 2;
          if (i & 1) o.c = i + 3;
          o["10"] = i + 4;
          return o;
        }
        let acc = 0;
        const keys = [];
        for (let i = 0; i < 200; i++) {
          const o = mk(i);
          acc += o.a + o.b + (o.c || 0);
          if (i < 4) keys.push(Object.keys(o).join(","));
        }
        console.log(acc, keys.join("|"));
        """,
    ),
    (
        "map_set_weakmap_numeric_keys",
        """
        const m = new Map();
        const s = new Set();
        const wm = new WeakMap();
        const refs = [];
        for (let i = 0; i < 120; i++) {
          const o = { i };
          refs.push(o);
          m.set(i, i * i);
          m.set(-0, "zero");
          m.set(NaN, "nan");
          s.add(i % 19);
          wm.set(o, i * 3);
        }
        let sum = 0;
        for (const o of refs) sum += wm.get(o);
        console.log(m.size, m.get(0), m.get(NaN), s.size, sum);
        """,
    ),
    (
        "exception_try_finally_semantics",
        """
        const log = [];
        function f(mode) {
          try {
            log.push("try:" + mode);
            if (mode === 1) throw new RangeError("r1");
            if (mode === 2) return "ret2";
          } catch (e) {
            log.push("catch:" + e.name);
            return "caught";
          } finally {
            log.push("fin:" + mode);
          }
          return "end";
        }
        console.log([f(0), f(1), f(2)].join(","), log.join("|"));
        """,
    ),
]


def run_engine(cmd_prefix: list[str], script_path: Path, timeout: int) -> tuple[int, bytes, bytes]:
    proc = subprocess.run(
        [*cmd_prefix, str(script_path)],
        capture_output=True,
        text=False,
        timeout=timeout,
        check=False,
    )
    return proc.returncode, proc.stdout, proc.stderr


def split_cmd(raw: str) -> list[str]:
    is_win = sys.platform.startswith("win")
    parts = shlex.split(raw, posix=(not is_win))
    if is_win:
        return [p[1:-1] if len(p) >= 2 and p[0] == p[-1] == '"' else p for p in parts]
    return parts


def main() -> int:
    ap = argparse.ArgumentParser(description="Differential ecosystem oracle: Turbo vs Reference")
    ap.add_argument("--candidate", required=True, help="Candidate command (e.g. 'build/qjs')")
    ap.add_argument("--reference", required=True, help="Reference command (e.g. 'build-stock/qjs')")
    ap.add_argument("--timeout", type=int, default=30)
    ap.add_argument("--out", type=Path, help="Optional JSON receipt output")
    args = ap.parse_args()

    cand_cmd = split_cmd(args.candidate)
    ref_cmd = split_cmd(args.reference)

    results = []
    mismatches = 0

    with tempfile.TemporaryDirectory(prefix="qjs-eco-diff-") as td:
        tmp = Path(td)
        for name, code in WORKLOADS:
            js_file = tmp / f"{name}.js"
            with js_file.open("w", encoding="utf-8", newline="\n") as fh:
                fh.write(code.strip() + "\n")
            c_rc, c_out, c_err = run_engine(cand_cmd, js_file, args.timeout)
            r_rc, r_out, r_err = run_engine(ref_cmd, js_file, args.timeout)
            non_empty = bool(c_out.strip()) and bool(r_out.strip())
            matched = (c_rc == r_rc == 0) and non_empty and (c_out == r_out)
            if not matched:
                mismatches += 1
                reason = (
                    "non_zero_exit"
                    if (c_rc != 0 or r_rc != 0)
                    else ("empty_output" if not non_empty else "output_mismatch")
                )
                print(
                    f"MISMATCH {name} ({reason}):\n"
                    f"  cand rc={c_rc} out={c_out!r} err={c_err!r}\n"
                    f"  ref  rc={r_rc} out={r_out!r} err={r_err!r}",
                    file=sys.stderr,
                )
            results.append(
                {
                    "name": name,
                    "matched": matched,
                    "stdout_sha256": hashlib.sha256(c_out).hexdigest()[:16],
                }
            )

    payload = {
        "schema": 1,
        "candidate": cand_cmd,
        "reference": ref_cmd,
        "total": len(results),
        "mismatches": mismatches,
        "workloads": results,
    }
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        with args.out.open("w", encoding="utf-8", newline="\n") as fh:
            fh.write(json.dumps(payload, indent=2) + "\n")

    if mismatches:
        print(f"STABILITY_ECOSYSTEM_DIFF_FAIL mismatches={mismatches}/{len(results)}")
        return 1
    print(f"STABILITY_ECOSYSTEM_DIFF_OK workloads={len(results)} mismatches=0")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
