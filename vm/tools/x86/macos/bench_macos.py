#!/usr/bin/env python3
"""Intel macOS x86-64 6-engine release cohort benchmark runner.

Measures unchanged V8-v7 (4 alternating blocks), micro56 (6 alternating blocks),
and JetStream-17 (102 compatibility fingerprint runs + 2 alternating blocks)
under Darwin THREAD_AFFINITY_POLICY (tag 1) with /usr/bin/time -l peak RSS,
emitting both the release JSON receipt and Markdown report compatible with
vm/ci/check_release_peers.py.
"""

from __future__ import annotations

import argparse
import ctypes
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import shutil
import statistics as S
import subprocess
import sys
import tempfile
import time

REPO_ROOT = Path(__file__).resolve().parents[4]
FORWARD_ORDER = ("turbo", "density", "previous", "ng", "bellard", "node")
REPORT_ROW_ORDER = ("turbo", "node", "bellard", "ng", "density", "previous")


def _read_upstream_pin() -> tuple[str, str]:
    pin_path = REPO_ROOT / "vm/cmake/QuickJSUpstreamPin.cmake"
    ver = "0.18.0"
    rev = "d7215b0ad3fc2c562e8317fd9bca058fd4863804"
    if pin_path.is_file():
        text = pin_path.read_text(encoding="utf-8")
        m_ver = re.search(r'QJS_UPSTREAM_VERSION\s+"([^"]+)"', text)
        m_rev = re.search(r'QJS_UPSTREAM_REVISION\s+"([^"]+)"', text)
        if m_ver:
            ver = m_ver.group(1)
        if m_rev:
            rev = m_rev.group(1)
    return ver, rev


UPSTREAM_NG_VERSION, UPSTREAM_NG_COMMIT = _read_upstream_pin()
V8_CASES = (
    "Richards",
    "DeltaBlue",
    "Crypto",
    "RayTrace",
    "EarleyBoyer",
    "RegExp",
    "Splay",
    "NavierStokes",
)
NSH_JSCALL_CASES = (
    ("0a.", "leaf_floor", "0a. leaf_floor (non-closure)"),
    ("0b.", "closure_leaf", "0b. closure_leaf (captured k)"),
    ("0c.", "js_loop_closure_leaf", "0c. js_loop_closure_leaf (JS->JS)"),
    ("1.", "reactive_thunk", "1. reactive_thunk (2x C+concat)"),
    ("2.", "prop_getter_thunk", "2. prop_getter_thunk (get+C)"),
    ("3.", "mount_component", "3. mount_component (5x fclosure)"),
)
NSH_JSCALL_REACTIVE_CASES = ("reactive_thunk", "prop_getter_thunk", "mount_component")
NSH_JSCALL_ORDER = ("turbo", "density", "portable", "previous", "ng")


def pin_darwin_core(tag_id: int = 1) -> int:
    """Apply Darwin THREAD_AFFINITY_POLICY scheduling hint."""
    lib = ctypes.CDLL("/usr/lib/libSystem.B.dylib")
    lib.mach_thread_self.restype = ctypes.c_uint
    lib.thread_policy_set.argtypes = [
        ctypes.c_uint,
        ctypes.c_uint,
        ctypes.POINTER(ctypes.c_int),
        ctypes.c_uint,
    ]
    lib.thread_policy_set.restype = ctypes.c_int
    tag = ctypes.c_int(tag_id)
    return int(lib.thread_policy_set(lib.mach_thread_self(), 4, ctypes.byref(tag), 1))


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def geomean(values) -> float:
    vals = list(values)
    return math.exp(sum(math.log(v) for v in vals) / len(vals))


def sanitize_binary_path(path: Path, repo_root: Path) -> str:
    resolved = path.resolve()
    try:
        return resolved.relative_to(repo_root.resolve()).as_posix()
    except ValueError:
        return resolved.name


def detect_host_label() -> str:
    def sysctl_str(key: str) -> str:
        out = subprocess.check_output(["sysctl", "-n", key], text=True).strip()
        return re.sub(r"\s+", " ", out)

    model = sysctl_str("hw.model")
    cpu = sysctl_str("machdep.cpu.brand_string")
    cpu = re.sub(r"\(R\)|\(TM\)", "", cpu)
    cpu = re.sub(r"\s+CPU\s+@.*$", "", cpu).strip()
    cpu = re.sub(r"\s+", " ", cpu)
    darwin_ver = platform.uname().release
    cc_line = subprocess.check_output(["cc", "--version"], text=True).splitlines()[0]
    m = re.search(r"Apple clang version ([0-9]+\.[0-9]+)", cc_line)
    clang_label = f"Apple Clang {m.group(1)}" if m else cc_line.strip()
    return f"{model} · {cpu} · Darwin {darwin_ver} · {clang_label}"


def clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = {
        k: v
        for k, v in os.environ.items()
        if not k.upper().startswith(("QJS_", "JSC_", "BENCH_", "NODE_OPTIONS", "NODE_V8_COVERAGE"))
    }
    env["LC_ALL"] = "C"
    if extra:
        env.update(extra)
    return env


def run_timed(cmd: list[str], env: dict[str, str], cwd: Path, timeout_s: int = 300):
    t0 = time.monotonic()
    res = subprocess.run(
        ["/usr/bin/time", "-l", *cmd],
        env=env,
        cwd=str(cwd),
        capture_output=True,
        text=True,
        timeout=timeout_s,
        preexec_fn=lambda: pin_darwin_core(1),
    )
    elapsed_s = time.monotonic() - t0
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed (rc={res.returncode}): {cmd}\n"
            f"STDOUT:\n{res.stdout[-1000:]}\nSTDERR:\n{res.stderr[-1000:]}"
        )
    m = re.search(r"(\d+)\s+maximum resident set size", res.stderr)
    if not m:
        raise RuntimeError(f"Could not parse Darwin peak RSS:\n{res.stderr}")
    rss_kib = int(m.group(1)) / 1024.0
    return res.stdout, res.stderr, elapsed_s, rss_kib


def prepare_adapted_scripts(repo: Path, work: Path):
    v8_dir = work / "v8"
    v8_run_dir = work / "v8-run"
    v8_run_dir.mkdir(parents=True, exist_ok=True)
    for fn in (
        "richards.js",
        "deltablue.js",
        "crypto.js",
        "raytrace.js",
        "earley-boyer.js",
        "regexp.js",
        "splay.js",
        "navier-stokes.js",
        "run.js",
    ):
        (v8_run_dir / fn).write_bytes((v8_dir / fn).read_bytes())

    base_txt = (v8_dir / "base.js").read_text(encoding="utf-8")
    old_fmt = (
        "  if (value > 100) {\n"
        "    return value.toFixed(0);\n"
        "  } else {\n"
        "    return value.toPrecision(3);\n"
        "  }"
    )
    if old_fmt not in base_txt:
        raise RuntimeError("base.js FormatScore anchor missing")
    base_txt = base_txt.replace(old_fmt, "  return String(value);", 1)

    old_measure = (
        "  function Measure(data) {\n"
        "    var elapsed = 0;\n"
        "    var start = new Date();\n"
        "    for (var n = 0; elapsed < 1000; n++) {\n"
        "      benchmark.run();\n"
        "      elapsed = new Date() - start;\n"
        "    }\n"
        "    if (data != null) {\n"
        "      data.runs += n;\n"
        "      data.elapsed += elapsed;\n"
        "    }\n"
        "  }"
    )
    new_measure = (
        "  function Measure(data) {\n"
        "    var elapsed = 0;\n"
        "    var start = new Date();\n"
        "    var m0 = performance.now();\n"
        "    for (var n = 0; elapsed < 1000; n++) {\n"
        "      benchmark.run();\n"
        "      elapsed = new Date() - start;\n"
        "    }\n"
        "    var melapsed = performance.now() - m0;\n"
        "    if (data != null) {\n"
        "      data.runs += n;\n"
        "      data.elapsed += melapsed;\n"
        "    }\n"
        "  }"
    )
    if old_measure not in base_txt:
        raise RuntimeError("base.js Measure anchor missing")
    base_txt = base_txt.replace(old_measure, new_measure, 1)
    adapted_base = v8_run_dir / "base.js"
    with adapted_base.open("w", encoding="utf-8", newline="\n") as f:
        f.write(base_txt)

    micro_src = (repo / "tests/microbench.js").read_text(encoding="utf-8")
    micro_lines = [line for line in micro_src.splitlines() if not line.startswith("import * as ")]
    micro_txt = "\n".join(micro_lines) + "\n"
    clock_anchor = "var get_clock = os.cputime ?? os.now;"
    if clock_anchor not in micro_txt:
        raise RuntimeError("tests/microbench.js clock anchor missing")
    micro_txt = micro_txt.replace(
        clock_anchor,
        "var get_clock = () => performance.now() * 1000;",
        1,
    )
    micro_path = work / "microbench-shared.js"
    with micro_path.open("w", encoding="utf-8", newline="\n") as f:
        f.write(micro_txt)
    return v8_run_dir, adapted_base, micro_path


def load_jet_cases(repo: Path, work: Path):
    bench_dir = repo / "vm/tools/common/bench"
    prep = work / "prepared-jet" / "prepared"
    if not prep.is_dir():
        prep = work / "prepared-jet"
    files: dict[str, str] = {}
    cases: list[dict] = []
    manifests: dict[str, str] = {}
    for name in ("jetstream10.json", "jetstream-extra8.json"):
        mp = bench_dir / name
        manifests[name] = sha256_file(mp)
        m = json.loads(mp.read_text(encoding="utf-8"))
        for rel in m["files"]:
            dst = prep / (rel[:-2] if rel.endswith(".z") else rel)
            if not dst.is_file():
                raise FileNotFoundError(f"Missing prepared JetStream file: {dst}")
            files[rel] = dst.as_posix()
        for c in m["cases"]:
            if c["name"] != "OfflineAssembler":
                cases.append(c)
    extra_runner = (bench_dir / "jetstream-extra-runner.js").read_text(encoding="utf-8")
    needle = '} else throw Error("Unknown case: " + config.name);'
    if needle not in extra_runner:
        raise RuntimeError("jetstream-extra-runner.js anchor missing")
    jet10_branch = (
        '} else if (["Air","delta-blue","Babylon","cdjs","FlightPlanner","pdfjs",'
        '"typescript-octane","crypto","richards"].includes(config.name)) {\n'
        "    checks = { native_assertions_completed: true };\n"
        '    if (config.name === "Babylon") {\n'
        "      checks.ast = benchmark.sources.map(([, source, options]) => {\n"
        "        const ast = new parserIndexJS(options, source).parse();\n"
        "        return { type: ast.type, end: ast.end, body: ast.program.body.length };\n"
        "      });\n"
        "    }\n"
        '    if (config.name === "typescript-octane")\n'
        "      checks.compiler = { errors: parseErrors.length, checksum: outfile.checksum };\n"
        '    if (config.name === "pdfjs") checks.pdf = { length: 36788, hash: 939524096 };\n'
        '  } else throw Error("Unknown case: " + config.name);'
    )
    runner = work / "jetstream-shared-runner.js"
    with runner.open("w", encoding="utf-8", newline="\n") as f:
        f.write(extra_runner.replace(needle, jet10_branch, 1))
    return prep, runner, files, cases, manifests


def build_v8_host(kind: str, v8_run_dir: Path, wd: Path) -> Path:
    root = v8_run_dir.as_posix() + "/"
    if kind in ("qjs", "bellard"):
        p = wd / "v8_host.js"
        now_expr = "os.now()" if kind == "bellard" else "os.now()/1000"
        txt = (
            f"const root={json.dumps(root)};\n"
            f"globalThis.performance={{now:()=>{now_expr}}};\n"
            "globalThis.load=p=>std.loadScript(root+p);\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            'load("run.js");\n'
        )
    else:
        p = wd / "v8_host.cjs"
        txt = (
            f"const root={json.dumps(root)};\n"
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "const {performance}=require('node:perf_hooks');\n"
            "globalThis.performance=performance;\n"
            "globalThis.print=(...a)=>fs.writeSync(1,a.join(' ')+'\\n');\n"
            "globalThis.load=p=>vm.runInThisContext(fs.readFileSync(root+p,'utf8'),{filename:p});\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            'load("run.js");\n'
        )
    with p.open("w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    return p


def build_micro_host(kind: str, micro_path: Path, wd: Path) -> Path:
    mp = micro_path.as_posix()
    if kind in ("qjs", "bellard"):
        p = wd / "micro_host.js"
        now_expr = "os.now()" if kind == "bellard" else "os.now()/1000"
        txt = (
            f"globalThis.performance={{now:()=>{now_expr}}};\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            f"std.loadScript({json.dumps(mp)});\n"
        )
    else:
        p = wd / "micro_host.cjs"
        txt = (
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "const {performance}=require('node:perf_hooks');\n"
            "globalThis.performance=performance;\n"
            "globalThis.print=(...a)=>fs.writeSync(1,a.join(' ')+'\\n');\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            f"vm.runInThisContext(fs.readFileSync({json.dumps(mp)},'utf8'),{{filename:'microbench.js'}});\n"
        )
    with p.open("w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    return p


def build_jet_host(
    kind: str,
    phase: str,
    case: dict,
    iterations: int,
    files: dict[str, str],
    prep: Path,
    runner: Path,
    wd: Path,
) -> Path:
    cfg = dict(
        case,
        phase=phase,
        iterations=iterations,
        files=[files[k] for k in case["files"]],
        preload={k: files[v] for k, v in case["preload"].items()},
        randomScript=(prep / "deterministic-random.js").as_posix()
        if case["deterministic_random"]
        else None,
        binaryPreloads={},
    )
    for k, fp in cfg["preload"].items():
        if k.endswith(".wasm"):
            cfg["binaryPreloads"][fp] = list(Path(fp).read_bytes())
    common = "config:" + json.dumps(cfg, separators=(",", ":"))
    runner_posix = runner.as_posix()
    if kind in ("qjs", "bellard"):
        p = wd / "jet_host.js"
        now_expr = "os.now()" if kind == "bellard" else "os.now()/1000"
        txt = (
            "let __step=0;globalThis.__jetExtra={"
            + common
            + f",now:()=>{now_expr},read:p=>std.loadFile(p),load:p=>std.loadScript(p),"
            "flush:()=>std.out.flush(),readline:()=>(__step++===0?'GO':'CHECK'),"
            "exit:n=>std.exit(n)};\n"
            f"__jetExtra.load({json.dumps(runner_posix)});\n"
        )
    else:
        p = wd / "jet_host.cjs"
        txt = (
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "const nativePerformance=require('node:perf_hooks').performance;\n"
            "globalThis.print=(...v)=>fs.writeSync(1,v.map(String).join(' ')+'\\n');\n"
            "let __step=0;globalThis.__jetExtra={"
            + common
            + ",now:()=>nativePerformance.now(),read:p=>fs.readFileSync(p,'utf8'),"
            "load:p=>vm.runInThisContext(fs.readFileSync(p,'utf8'),{filename:p}),"
            "flush:()=>{},readline:()=>(__step++===0?'GO':'CHECK'),exit:n=>process.exit(n)};\n"
            f"__jetExtra.load({json.dumps(runner_posix)});\n"
        )
    with p.open("w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    return p


def parse_v8(out: str):
    m = re.search(r"Score \(version 7\):\s*([0-9.]+)", out)
    if not m:
        raise RuntimeError(f"Could not parse V8 score:\n{out}")
    sub = {}
    for c in V8_CASES:
        cm = re.search(rf"^{c}:\s*([0-9.]+)", out, re.M)
        if not cm:
            raise RuntimeError(f"Missing V8 case {c}:\n{out}")
        sub[c] = float(cm.group(1))
    return float(m.group(1)), sub


def parse_micro(out: str):
    sub: dict[str, float] = {}
    adaptive_n: dict[str, float] = {}
    for line in out.splitlines():
        m = re.match(r"^\s*([a-zA-Z0-9_]+)\s+([0-9.]+)\s+([0-9.]+)\s*$", line)
        if m:
            name, n_val, t_val = m.group(1), float(m.group(2)), float(m.group(3))
            if name not in {"TEST", "total"}:
                sub[name] = t_val
                adaptive_n[name] = n_val
    if len(sub) != 57 or "sort_bench" not in sub:
        raise RuntimeError(f"Expected 57 micro cases, got {len(sub)}")
    score = geomean(v for k, v in sub.items() if k != "sort_bench")
    return score, sub, adaptive_n


def parse_jet(out: str):
    for line in reversed(out.splitlines()):
        if line.startswith("DONE "):
            return json.loads(line[len("DONE ") :])
    raise RuntimeError(f"Could not find DONE line:\n{out[-1000:]}")


def parse_nsh_jscall(out: str) -> dict:
    prefix_map = {prefix: key for prefix, key, _ in NSH_JSCALL_CASES}
    cases: dict[str, float] = {}
    for line in out.splitlines():
        m = re.match(r"^\s*([0-9]+[a-z]?\.)\s+.*?:\s+([0-9.]+)\s+ns/(?:call|iter)\b", line)
        if not m:
            continue
        key = prefix_map.get(m.group(1))
        val = float(m.group(2))
        if key and val > 0:
            cases[key] = val
    missing = [key for _, key, _ in NSH_JSCALL_CASES if key not in cases]
    if missing:
        raise RuntimeError(f"Failed to parse nsh_jscall cases (missing {missing}):\n{out}")
    gm = geomean(cases.values())
    rgm = geomean(cases[k] for k in NSH_JSCALL_REACTIVE_CASES)
    return dict(
        case_count=len(cases),
        geomean_ns=round(gm, 2),
        reactive_geomean_ns=round(rgm, 2),
        cases={k: round(cases[k], 1) for _, k, _ in NSH_JSCALL_CASES},
    )


def summarize_receipt(receipt: dict) -> dict[str, dict]:
    engines = receipt["engines"]
    summaries: dict[str, dict] = {}
    for name in engines:
        v8_runs = [r for r in receipt["v8"] if r["engine"] == name]
        micro_runs = [r for r in receipt["micro"] if r["engine"] == name]
        v8_cases = {k: S.median(r["cases"][k] for r in v8_runs) for k in V8_CASES}
        micro_keys = [k for k in micro_runs[0]["cases"] if k != "sort_bench"]
        micro_cases = {
            k: S.median(r["cases"][k] for r in micro_runs) for k in micro_runs[0]["cases"]
        }
        jet_cases: dict[str, float] = {}
        jet_cold: dict[str, float] = {}
        jet_mem: dict[str, float] = {}
        for case in sorted(receipt["jet_checks"]["compatibility"]):
            rows = [r for r in receipt["jet"] if r["engine"] == name and r["name"] == case]
            jet_cases[case] = S.median(S.mean(r["body_ms"]) for r in rows)
            jet_cold[case] = S.median(r["cold_ms"] for r in rows)
            jet_mem[case] = S.median(r["rss_kib"] for r in rows) / 1024.0
        summaries[name] = dict(
            v8v7=S.median(r["score"] for r in v8_runs),
            v8_scores=[r["score"] for r in v8_runs],
            v8_cases=v8_cases,
            rss=S.median(r["rss_kib"] for r in v8_runs) / 1024.0,
            micro_cases=micro_cases,
            micro_order=micro_keys,
            micro_scores=[r["score"] for r in micro_runs],
            sort=micro_cases["sort_bench"],
            micro56=geomean(micro_cases[k] for k in micro_keys),
            micro57=geomean(micro_cases.values()),
            jet_cases=jet_cases,
            js17=geomean(jet_cases.values()),
            jet_cold=geomean(jet_cold.values()),
            jet_rss=S.median(jet_mem.values()),
            ts_octane_rss=jet_mem["typescript-octane"],
        )
    return summaries


def short_turbo_col(tag: str) -> str:
    m = re.search(r"turbo\.(\d+)", tag)
    return f"Turbo .{m.group(1)}" if m else tag


def render_markdown(receipt: dict, json_filename: str = "macos-x86_64.json") -> str:
    totals = summarize_receipt(receipt)
    engines = receipt["engines"]
    tag = receipt["tag"]
    prev_tag = engines["previous"]["version"]
    cur_col = short_turbo_col(tag)
    prev_col = short_turbo_col(prev_tag)
    main_commit = receipt["source_commits"]["main"]

    lines = [
        f"# {tag} · macOS x86-64 (`MACOS_X86_64`)",
        "",
        (
            f"Host: `{receipt['host']}` · Date: `{receipt['date_started']}` · "
            f"Engine commit: `{main_commit}` · Affinity: `{receipt['affinity_cpu']}`"
        ),
        "",
        "| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |",
        "| --- | ---: | ---: | ---: | ---: |",
    ]
    for role in REPORT_ROW_ORDER:
        t = totals[role]
        lbl = engines[role]["label"]
        lines.append(
            f"| {lbl} | {t['v8v7']:,.1f} | {t['micro56']:.2f} | {t['js17']:.2f} | {t['rss']:.1f} |"
        )

    lines.extend(
        [
            "",
            "## Sorting, cold starts and memory",
            "",
            (
                "| Engine | sort_bench (sum_us) | Legacy micro57 index | JetStream cold ms | "
                "JetStream median peak MiB | typescript-octane peak MiB |"
            ),
            "| --- | ---: | ---: | ---: | ---: | ---: |",
        ]
    )
    for role in REPORT_ROW_ORDER:
        t = totals[role]
        lbl = engines[role]["label"]
        lines.append(
            f"| {lbl} | {t['sort']:.3f} | {t['micro57']:.3f} | {t['jet_cold']:.3f} | "
            f"{t['jet_rss']:.3f} | {t['ts_octane_rss']:.2f} |"
        )

    tb = totals["turbo"]
    pv = totals["previous"]
    ng = totals["ng"]
    bl = totals["bellard"]
    nd = totals["node"]
    v8_pct = (tb["v8v7"] / pv["v8v7"] - 1.0) * 100.0
    v8_wins = sum(1 for c in V8_CASES if tb["v8_cases"][c] >= pv["v8_cases"][c])
    micro_pct = (tb["micro56"] / pv["micro56"] - 1.0) * 100.0
    micro_wins = sum(1 for c in tb["micro_order"] if tb["micro_cases"][c] <= pv["micro_cases"][c])
    js_pct = (tb["js17"] / pv["js17"] - 1.0) * 100.0
    js_wins = sum(1 for c in tb["jet_cases"] if tb["jet_cases"][c] <= pv["jet_cases"][c])
    js_wins_ng = sum(1 for c in tb["jet_cases"] if tb["jet_cases"][c] <= ng["jet_cases"][c])
    js_wins_bl = sum(1 for c in tb["jet_cases"] if tb["jet_cases"][c] <= bl["jet_cases"][c])
    node_rss_ratio = nd["jet_rss"] / tb["jet_rss"]

    lines.extend(
        [
            "",
            (
                f"> **Same-session `{tag}` vs `{prev_tag}`**: "
                f"V8-v7 `{v8_pct:+.2f}%` (`{tb['v8v7']:,.1f}` vs `{pv['v8v7']:,.1f}`, "
                f"`{v8_wins}/8` subtests; `{100.0 * tb['v8v7'] / nd['v8v7']:.1f}%` of Node `--jitless`, "
                f"`{tb['v8v7'] / ng['v8v7']:.2f}×` stock NG, `{tb['v8v7'] / bl['v8v7']:.2f}×` Bellard), "
                f"micro56 `{micro_pct:+.2f}%` (`{tb['micro56']:.2f}` vs `{pv['micro56']:.2f} ns/op`, "
                f"`{micro_wins}/56` cases), and JetStream-17 body time `{js_pct:+.2f}%` "
                f"(`{tb['js17']:.2f}` vs `{pv['js17']:.2f} ms`, `{js_wins}/17` vs `{prev_col}`, "
                f"`{js_wins_ng}/17` vs stock NG `{ng['js17'] / tb['js17']:.2f}×`, "
                f"`{js_wins_bl}/17` vs Bellard `{bl['js17'] / tb['js17']:.2f}×`) at "
                f"`{tb['jet_rss']:.2f} MiB` median JetStream peak RSS (`{node_rss_ratio:.2f}×` lower than Node)."
            ),
            "",
            "## Block stability",
            "",
            "| Engine | V8-v7 scores in launch order | micro56 range (ns/op) |",
            "| --- | ---: | ---: |",
        ]
    )
    for role in REPORT_ROW_ORDER:
        t = totals[role]
        lbl = engines[role]["label"]
        v8_seq = ", ".join(f"{s:,.1f}" for s in t["v8_scores"])
        lo, hi = min(t["micro_scores"]), max(t["micro_scores"])
        lines.append(f"| {lbl} | {v8_seq} | {lo:.2f}–{hi:.2f} |")

    peer_hdr = f"| Workload | {cur_col} | Node --jitless | Bellard | NG | Density | {prev_col} |"
    peer_sep = "| --- | ---: | ---: | ---: | ---: | ---: | ---: |"

    lines.extend(["", "## V8-v7 scores ↑", "", peer_hdr, peer_sep])
    for c in V8_CASES:
        vals = " | ".join(f"{totals[r]['v8_cases'][c]:.3f}" for r in REPORT_ROW_ORDER)
        lines.append(f"| {c} | {vals} |")

    lines.extend(["", "## micro56 latency (ns/op) ↓", "", peer_hdr, peer_sep])
    for c in totals["turbo"]["micro_order"]:
        vals = " | ".join(f"{totals[r]['micro_cases'][c]:.3f}" for r in REPORT_ROW_ORDER)
        lines.append(f"| {c} | {vals} |")

    lines.extend(["", "## JetStream-17 body time (ms) ↓", "", peer_hdr, peer_sep])
    for c in sorted(totals["turbo"]["jet_cases"]):
        vals = " | ".join(f"{totals[r]['jet_cases'][c]:.3f}" for r in REPORT_ROW_ORDER)
        lines.append(f"| {c} | {vals} |")

    nsh_runs = receipt.get("nsh_jscall") or []
    nsh_engines = receipt.get("nsh_jscall_engines") or {}
    if nsh_runs and nsh_engines:
        nsh_roles = [r for r in NSH_JSCALL_ORDER if r in nsh_engines]
        nsh_summary: dict[str, dict] = {}
        for role in nsh_roles:
            rows = [r for r in nsh_runs if r["engine"] == role]
            if not rows:
                continue
            med_cases = {
                key: S.median(r["cases"][key] for r in rows) for _, key, _ in NSH_JSCALL_CASES
            }
            nsh_summary[role] = dict(
                cases=med_cases,
                geomean_ns=geomean(med_cases.values()),
                reactive_geomean_ns=geomean(med_cases[k] for k in NSH_JSCALL_REACTIVE_CASES),
                rss_mib=S.median(r["rss_kib"] for r in rows) / 1024.0,
            )
        active_roles = [r for r in nsh_roles if r in nsh_summary]
        if active_roles:
            col_labels = {
                "turbo": cur_col,
                "density": "Density",
                "portable": "Portable",
                "previous": prev_col,
                "ng": "NG",
            }
            nsh_hdr = "| Workload | " + " | ".join(col_labels[r] for r in active_roles) + " |"
            nsh_sep = "| --- | " + " | ".join("---:" for _ in active_roles) + " |"
            lines.extend(
                [
                    "",
                    "## C-to-JS reactive root `JS_Call` (`nsh_jscall`, ns ↓)",
                    "",
                    nsh_hdr,
                    nsh_sep,
                ]
            )
            for _, key, disp in NSH_JSCALL_CASES:
                vals = " | ".join(f"{nsh_summary[r]['cases'][key]:.1f}" for r in active_roles)
                lines.append(f"| {disp} | {vals} |")
            gm_vals = " | ".join(f"{nsh_summary[r]['geomean_ns']:.2f}" for r in active_roles)
            rgm_vals = " | ".join(
                f"{nsh_summary[r]['reactive_geomean_ns']:.2f}" for r in active_roles
            )
            rss_vals = " | ".join(f"{nsh_summary[r]['rss_mib']:.1f}" for r in active_roles)
            lines.append(f"| **All-6 geomean (ns)** | {gm_vals} |")
            lines.append(f"| **Reactive 1–3 geomean (ns)** | {rgm_vals} |")
            lines.append(f"| Peak RSS (MiB) | {rss_vals} |")

    lines.extend(
        [
            "",
            "## Executables",
            "",
            "| Configuration | Source or version | SHA-256 |",
            "| --- | ---: | ---: |",
        ]
    )
    for role in REPORT_ROW_ORDER:
        e = engines[role]
        src = e.get("source") or e.get("commit") or e["version"]
        lines.append(f"| {e['label']} | {src} | {e['sha256']} |")
    if nsh_engines:
        for role in NSH_JSCALL_ORDER:
            if role in nsh_engines:
                e = nsh_engines[role]
                src = e.get("source") or e.get("commit") or e["version"]
                lines.append(f"| {e['label']} (`nsh_jscall`) | {src} | {e['sha256']} |")

    lines.extend(["", f"[Raw runs, inputs and validation fingerprints]({json_filename})", ""])
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--tag", default="v0.18.0-turbo.1", help="Release cohort tag (e.g. v0.18.0-turbo.1)"
    )
    ap.add_argument("--prev-tag", default="v0.17.0-turbo.13", help="Previous release tag")
    ap.add_argument(
        "--turbo",
        type=Path,
        default=REPO_ROOT / "build/macos-x86_64-v018/qjs",
        help="Candidate MACOS_X86_64 qjs binary",
    )
    ap.add_argument("--turbo-commit", default="", help="Commit SHA for candidate qjs")
    ap.add_argument(
        "--previous",
        type=Path,
        default=REPO_ROOT / "build/macos-x86_64-t13-tag/qjs",
        help="Previous release MACOS_X86_64 qjs binary",
    )
    ap.add_argument(
        "--previous-commit",
        default="a5fc8c6d",
        help="Commit SHA for previous release qjs",
    )
    ap.add_argument(
        "--ng",
        type=Path,
        default=REPO_ROOT / "build/stock-ng-018/qjs",
        help=f"Stock QuickJS-NG {UPSTREAM_NG_VERSION} qjs binary",
    )
    ap.add_argument(
        "--ng-version",
        default=UPSTREAM_NG_VERSION,
        help=f"Stock QuickJS-NG version label (default: {UPSTREAM_NG_VERSION})",
    )
    ap.add_argument(
        "--ng-commit",
        default=UPSTREAM_NG_COMMIT,
        help="Stock QuickJS-NG upstream commit SHA",
    )
    ap.add_argument(
        "--bellard",
        type=Path,
        default=REPO_ROOT / "build/macos-bench-corpora/bellard/qjs",
        help="Bellard QuickJS 2026-06-04 qjs binary",
    )
    ap.add_argument(
        "--node", type=Path, default=None, help="Node.js binary (defaults to PATH node)"
    )
    ap.add_argument(
        "--corpora-dir",
        type=Path,
        default=REPO_ROOT / "build/macos-bench-corpora",
        help="Directory containing prepared V8 and JetStream corpora",
    )
    ap.add_argument(
        "--ref-receipt",
        type=Path,
        default=REPO_ROOT / "vm/docs/benchmarks/turbo.13/macos-x86_64.json",
        help="Reference release receipt for pinned workload & JetStream check fingerprints",
    )
    ap.add_argument("--nsh-turbo", type=Path, default=None, help="Candidate nsh_jscall binary")
    ap.add_argument("--nsh-portable", type=Path, default=None, help="Portable nsh_jscall binary")
    ap.add_argument(
        "--nsh-previous", type=Path, default=None, help="Previous release nsh_jscall binary"
    )
    ap.add_argument("--nsh-ng", type=Path, default=None, help="Stock NG nsh_jscall binary")
    ap.add_argument(
        "--nsh-blocks", type=int, default=5, help="Alternating timed blocks for nsh_jscall"
    )
    ap.add_argument("--host-label", default="", help="Override host hardware/compiler label")
    ap.add_argument("--out-json", type=Path, default=None, help="Output JSON receipt path")
    ap.add_argument("--out-md", type=Path, default=None, help="Output Markdown report path")
    ap.add_argument(
        "--probe", action="store_true", help="Run single V8-v7 probe on node/turbo/previous"
    )
    ap.add_argument(
        "--refresh-jet-bench",
        action="store_true",
        help="Re-run Phase 4 JetStream-17 bench (all 204 runs) in an existing receipt",
    )
    ap.add_argument("--render-only", action="store_true", help="Re-render Markdown from --out-json")
    args = ap.parse_args(argv)

    if sys.platform != "darwin" and not args.render_only:
        raise SystemExit(f"bench_macos.py requires a Darwin host (got {sys.platform})")

    short_dir = args.tag.split("-", 1)[1] if "-" in args.tag else args.tag
    out_json = args.out_json or (REPO_ROOT / "vm/docs/benchmarks" / short_dir / "macos-x86_64.json")
    out_md = args.out_md or out_json.with_suffix(".md")

    if args.render_only:
        receipt = json.loads(out_json.read_text(encoding="utf-8"))
        md_text = render_markdown(receipt, out_json.name)
        out_md.parent.mkdir(parents=True, exist_ok=True)
        with out_md.open("w", encoding="utf-8", newline="\n") as f:
            f.write(md_text)
        print(f"RENDER_DONE wrote {out_md}", flush=True)
        return 0

    node_found = str(args.node) if args.node else shutil.which("node")
    if not node_found:
        raise SystemExit("Node.js binary not found on PATH; pass --node")
    node_bin = Path(node_found).resolve()
    node_ver = subprocess.check_output([str(node_bin), "-v"], text=True).strip()

    if pin_darwin_core(1) != 0:
        raise RuntimeError("Darwin THREAD_AFFINITY_POLICY failed")

    head_commit = (
        args.turbo_commit
        or subprocess.check_output(
            ["git", "-C", str(REPO_ROOT), "rev-parse", "HEAD"], text=True
        ).strip()
    )
    prev_commit = args.previous_commit.strip()
    ng_version = args.ng_version.strip()
    ng_commit = args.ng_commit.strip()
    cur_short = args.tag.lstrip("v")
    prev_short = args.prev_tag.lstrip("v")

    runtime_engines = {
        "turbo": dict(
            kind="qjs",
            exec_path=args.turbo.resolve(),
            binary=sanitize_binary_path(args.turbo, REPO_ROOT),
            args=["--std"],
            env={},
            commit=head_commit,
            backend="MACOS_X86_64",
            version=args.tag,
            label=f"QuickJS-Turbo ({cur_short})",
            source=head_commit,
        ),
        "density": dict(
            kind="qjs",
            exec_path=args.turbo.resolve(),
            binary=sanitize_binary_path(args.turbo, REPO_ROOT),
            args=["--std"],
            env={"QJS_DISABLE_OWN_BYTECODE_TAIL": "1", "QJS_PROPERTY_IC_WARMUP": "16"},
            commit=head_commit,
            version=args.tag,
            label=f"QuickJS-Turbo ({cur_short} density)",
            source=head_commit,
        ),
        "previous": dict(
            kind="qjs",
            exec_path=args.previous.resolve(),
            binary=sanitize_binary_path(args.previous, REPO_ROOT),
            args=["--std"],
            env={},
            commit=prev_commit,
            backend="MACOS_X86_64",
            version=args.prev_tag,
            label=f"QuickJS-Turbo ({prev_short})",
            source=prev_commit,
        ),
        "ng": dict(
            kind="qjs",
            exec_path=args.ng.resolve(),
            binary=sanitize_binary_path(args.ng, REPO_ROOT),
            args=["--std"],
            env={},
            commit=ng_commit,
            version=ng_version,
            label=f"QuickJS-NG {ng_version}",
            source=ng_commit,
        ),
        "bellard": dict(
            kind="bellard",
            exec_path=args.bellard.resolve(),
            binary=sanitize_binary_path(args.bellard, REPO_ROOT),
            args=["--std"],
            env={},
            commit=None,
            version="2026-06-04",
            label="Bellard QuickJS 2026-06-04",
            source="2026-06-04",
        ),
        "node": dict(
            kind="node",
            exec_path=node_bin,
            binary=sanitize_binary_path(node_bin, REPO_ROOT),
            args=["--jitless"],
            env={},
            commit=None,
            version=node_ver,
            label=f"Node {node_ver} --jitless",
            source=node_ver,
        ),
    }
    for role, rec in runtime_engines.items():
        p = rec["exec_path"]
        if not p.is_file():
            raise FileNotFoundError(f"Missing binary for {role}: {p}")
        rec["sha256"] = sha256_file(p)

    nsh_runtime_engines: dict[str, dict] = {}
    if args.nsh_turbo is not None:
        nsh_specs = [
            (
                "turbo",
                args.nsh_turbo,
                {},
                head_commit,
                args.tag,
                f"QuickJS-Turbo ({cur_short})",
            ),
            (
                "density",
                args.nsh_turbo,
                {"QJS_DISABLE_OWN_BYTECODE_TAIL": "1", "QJS_PROPERTY_IC_WARMUP": "16"},
                head_commit,
                args.tag,
                f"QuickJS-Turbo ({cur_short} density)",
            ),
            (
                "portable",
                args.nsh_portable,
                {},
                head_commit,
                args.tag,
                f"QuickJS-Turbo ({cur_short} portable)",
            ),
            (
                "previous",
                args.nsh_previous,
                {},
                prev_commit,
                args.prev_tag,
                f"QuickJS-Turbo ({prev_short})",
            ),
            (
                "ng",
                args.nsh_ng,
                {},
                ng_commit,
                ng_version,
                f"QuickJS-NG {ng_version}",
            ),
        ]
        for role, path_arg, env_map, commit, ver, lbl in nsh_specs:
            if path_arg is None:
                continue
            ep = path_arg.resolve()
            if not ep.is_file():
                raise FileNotFoundError(f"Missing nsh_jscall binary for {role}: {ep}")
            nsh_runtime_engines[role] = dict(
                exec_path=ep,
                binary=sanitize_binary_path(ep, REPO_ROOT),
                env=env_map,
                commit=commit,
                version=ver,
                label=lbl,
                source=commit or ver,
                sha256=sha256_file(ep),
            )

    work = args.corpora_dir.resolve()
    v8_run_dir, adapted_base, micro_path = prepare_adapted_scripts(REPO_ROOT, work)
    prep, runner, files, cases, manifests = load_jet_cases(REPO_ROOT, work)
    ref = json.loads(args.ref_receipt.read_text(encoding="utf-8"))

    if args.probe:
        with tempfile.TemporaryDirectory(dir=work) as td:
            wd = Path(td)
            for name in ("node", "turbo", "previous"):
                rec = runtime_engines[name]
                h = build_v8_host(rec["kind"], v8_run_dir, wd)
                out, _, el, rss = run_timed(
                    [str(rec["exec_path"]), *rec["args"], str(h)], clean_env(rec["env"]), wd
                )
                sc, _ = parse_v8(out)
                print(
                    f"PROBE V8 {name:8s}: score={sc:7.1f} rss={rss / 1024.0:5.1f}MiB ({el:.1f}s)",
                    flush=True,
                )
        return 0

    if args.refresh_jet_bench:
        receipt = json.loads(out_json.read_text(encoding="utf-8"))
        receipt["runner_sha256"] = sha256_file(Path(__file__).resolve())
        receipt["jet"] = []
    else:
        started_utc = datetime.datetime.now(datetime.timezone.utc).isoformat()
        date_started = datetime.datetime.now().strftime("%Y-%m-%d")
        host_label = args.host_label or detect_host_label()
        receipt = dict(
            platform="macos-x86_64",
            tag=args.tag,
            date_started=date_started,
            started_utc=started_utc,
            finished_utc="",
            os=platform.platform(),
            machine=platform.machine(),
            affinity_cpu="darwin-thread-affinity-tag-1",
            host=host_label,
            memory_definition="peak RSS (maximum resident set size in bytes / 1024) from Darwin /usr/bin/time -l",
            body_aggregation=(
                "Per-case median of two block means (two timed body iterations per block). "
                "Suite geometric mean over 17 selected workloads."
            ),
            forward_order=list(FORWARD_ORDER),
            source_commits=dict(
                main=head_commit,
                base=head_commit,
                previous=prev_commit,
                ng=ng_commit,
            ),
            workloads=dict(
                v8=dict(
                    commit="89e18f5599cb4cd462cb1ed324addd7388fb4d60",
                    sha256={
                        fn: sha256_file(work / "v8" / fn)
                        for fn in sorted(ref["workloads"]["v8"]["sha256"])
                    },
                ),
                microbench_sha256=sha256_file(REPO_ROOT / "tests/microbench.js"),
                jetstream_revision="06785cf861ac44855f168cbbe829278c2802e6de",
                jetstream_input_manifests=manifests,
                v8_adapted_base_sha256=sha256_file(adapted_base),
                microbench_shared_script_sha256=sha256_file(micro_path),
                jetstream_shared_runner_sha256=sha256_file(runner),
            ),
            runner_sha256=sha256_file(Path(__file__).resolve()),
            jet_cases=[c["name"] for c in cases],
            jet_checks=ref["jet_checks"],
            engines={
                k: {kk: vv for kk, vv in rec.items() if kk not in {"kind", "exec_path"}}
                for k, rec in runtime_engines.items()
            },
            v8=[],
            micro=[],
            jet_compatibility=[],
            jet=[],
        )
        if nsh_runtime_engines:
            receipt["workloads"]["nsh_jscall_sha256"] = sha256_file(
                REPO_ROOT / "vm/tools/common/bench/nsh_root_jscall_microbench.c"
            )
            receipt["nsh_jscall_engines"] = {
                k: {kk: vv for kk, vv in rec.items() if kk != "exec_path"}
                for k, rec in nsh_runtime_engines.items()
            }
            receipt["nsh_jscall"] = []

    def checkpoint() -> None:
        out_json.parent.mkdir(parents=True, exist_ok=True)
        tmp = out_json.with_suffix(".tmp")
        with tmp.open("w", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(receipt, indent=2) + "\n")
        tmp.replace(out_json)

    with tempfile.TemporaryDirectory(dir=work) as td:
        wd = Path(td)

        if not args.refresh_jet_bench:
            print("=== PHASE 1: V8-v7 (4 blocks x 6 engines = 24 runs) ===", flush=True)
            for block in range(1, 5):
                order = FORWARD_ORDER if block % 2 == 1 else tuple(reversed(FORWARD_ORDER))
                for name in order:
                    rec = runtime_engines[name]
                    host_js = build_v8_host(rec["kind"], v8_run_dir, wd)
                    out, _, el, rss = run_timed(
                        [str(rec["exec_path"]), *rec["args"], str(host_js)],
                        clean_env(rec["env"]),
                        wd,
                    )
                    score, sub = parse_v8(out)
                    receipt["v8"].append(
                        dict(
                            engine=name,
                            block=block,
                            elapsed_s=el,
                            rss_kib=rss,
                            host_sha256=sha256_file(host_js),
                            score=score,
                            cases=sub,
                        )
                    )
                    print(
                        f"V8 b{block} {name:9s}: score={score:7.1f} rss={rss / 1024.0:5.1f}MiB ({el:.1f}s)",
                        flush=True,
                    )
                checkpoint()

            print("=== PHASE 2: micro56 (6 blocks x 6 engines = 36 runs) ===", flush=True)
            for block in range(1, 7):
                order = FORWARD_ORDER if block % 2 == 1 else tuple(reversed(FORWARD_ORDER))
                for name in order:
                    rec = runtime_engines[name]
                    host_js = build_micro_host(rec["kind"], micro_path, wd)
                    out, _, el, rss = run_timed(
                        [str(rec["exec_path"]), *rec["args"], str(host_js)],
                        clean_env(rec["env"]),
                        wd,
                    )
                    score, sub, adaptive_n = parse_micro(out)
                    receipt["micro"].append(
                        dict(
                            engine=name,
                            block=block,
                            elapsed_s=el,
                            rss_kib=rss,
                            host_sha256=sha256_file(host_js),
                            score=score,
                            cases=sub,
                            adaptive_n=adaptive_n,
                        )
                    )
                    print(
                        f"MICRO b{block} {name:9s}: micro56={score:6.2f}ns "
                        f"sort={sub['sort_bench']:.3f} rss={rss / 1024.0:5.1f}MiB ({el:.1f}s)",
                        flush=True,
                    )
                checkpoint()

            print("=== PHASE 3: JetStream-17 compatibility (6 x 17 = 102 runs) ===", flush=True)
            for c in cases:
                cname = c["name"]
                for name in FORWARD_ORDER:
                    rec = runtime_engines[name]
                    host_js = build_jet_host(
                        rec["kind"], "compatibility", c, 1, files, prep, runner, wd
                    )
                    out, _, el, rss = run_timed(
                        [str(rec["exec_path"]), *rec["args"], str(host_js)],
                        clean_env(rec["env"]),
                        wd,
                    )
                    payload = parse_jet(out)
                    expected_chk = receipt["jet_checks"]["compatibility"][cname]
                    if payload["checks"] != expected_chk:
                        raise RuntimeError(
                            f"Compat check mismatch {name}/{cname}: {payload['checks']} != {expected_chk}"
                        )
                    receipt["jet_compatibility"].append(
                        dict(
                            engine=name,
                            block=1,
                            elapsed_s=el,
                            rss_kib=rss,
                            host_sha256=sha256_file(host_js),
                            name=cname,
                            phase="compatibility",
                            cold_ms=payload["cold"]["body_ms"],
                            warmup_ms=None,
                            body_ms=[],
                            payload=payload,
                        )
                    )
                print(f"JET-COMPAT {cname:26s}: 6/6 OK", flush=True)
            checkpoint()

        print("=== PHASE 4: JetStream-17 bench (2 blocks x 6 x 17 = 204 runs) ===", flush=True)
        for block in (1, 2):
            order = FORWARD_ORDER if block == 1 else tuple(reversed(FORWARD_ORDER))
            case_order = cases if block == 1 else list(reversed(cases))
            for c in case_order:
                cname = c["name"]
                row_summary = []
                for name in order:
                    rec = runtime_engines[name]
                    host_js = build_jet_host(rec["kind"], "bench", c, 2, files, prep, runner, wd)
                    out, _, el, rss = run_timed(
                        [str(rec["exec_path"]), *rec["args"], str(host_js)],
                        clean_env(rec["env"]),
                        wd,
                    )
                    payload = parse_jet(out)
                    expected_chk = receipt["jet_checks"]["bench"][cname]
                    if payload["checks"] != expected_chk:
                        raise RuntimeError(
                            f"Bench check mismatch {name}/{cname}: {payload['checks']} != {expected_chk}"
                        )
                    body_ms = [s["body_ms"] for s in payload["samples"]]
                    if len(body_ms) != 2:
                        raise RuntimeError(f"Expected 2 body samples for {name}/{cname}")
                    receipt["jet"].append(
                        dict(
                            engine=name,
                            block=block,
                            elapsed_s=el,
                            rss_kib=rss,
                            host_sha256=sha256_file(host_js),
                            name=cname,
                            phase="bench",
                            cold_ms=payload["cold"]["body_ms"],
                            warmup_ms=payload["warmup"]["body_ms"],
                            body_ms=body_ms,
                            payload=payload,
                        )
                    )
                    row_summary.append(f"{name}={S.mean(body_ms):.1f}")
                print(f"JET b{block} {cname:26s}: " + " ".join(row_summary), flush=True)
            checkpoint()

        if nsh_runtime_engines and not args.refresh_jet_bench:
            nsh_order = tuple(r for r in NSH_JSCALL_ORDER if r in nsh_runtime_engines)
            print(
                f"=== PHASE 5: nsh_jscall ({args.nsh_blocks} blocks x {len(nsh_order)} engines "
                f"= {args.nsh_blocks * len(nsh_order)} runs) ===",
                flush=True,
            )
            for block in range(1, args.nsh_blocks + 1):
                order = nsh_order if block % 2 == 1 else tuple(reversed(nsh_order))
                for name in order:
                    rec = nsh_runtime_engines[name]
                    out, _, el, rss = run_timed([str(rec["exec_path"])], clean_env(rec["env"]), wd)
                    parsed = parse_nsh_jscall(out)
                    receipt["nsh_jscall"].append(
                        dict(
                            engine=name,
                            block=block,
                            elapsed_s=el,
                            rss_kib=rss,
                            geomean_ns=parsed["geomean_ns"],
                            reactive_geomean_ns=parsed["reactive_geomean_ns"],
                            cases=parsed["cases"],
                        )
                    )
                    print(
                        f"NSH b{block} {name:9s}: gm={parsed['geomean_ns']:6.2f}ns "
                        f"reactive={parsed['reactive_geomean_ns']:6.2f}ns "
                        f"rss={rss / 1024.0:4.1f}MiB ({el:.1f}s)",
                        flush=True,
                    )
                checkpoint()

    receipt["finished_utc"] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    checkpoint()

    md_text = render_markdown(receipt, out_json.name)
    out_md.parent.mkdir(parents=True, exist_ok=True)
    with out_md.open("w", encoding="utf-8", newline="\n") as f:
        f.write(md_text)
    print(f"COHORT_DONE wrote {out_json} and {out_md}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
