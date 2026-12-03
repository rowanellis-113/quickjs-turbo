"""Linux 64-bit multi-engine peer benchmark runner (QuickJS-NG, Node --jitless, PrimJS, Hermes).

Runs unchanged V8-v7, micro56, and retained JetStream-17 workloads in alternating reversed blocks
on a single pinned CPU with GNU time peak RSS measurement. Strictly scoped to 64-bit Linux hosts
(ELF e_machine 62 and 183); other operating systems are rejected explicitly.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import signal
import statistics as S
import struct
import subprocess
import sys
import tempfile
import time
import zlib

SUPPORTED_ENGINES = ("quickjs-ng", "node", "primjs", "hermes")
SUPPORTED_LINUX_MACHINES = {62, 183}
V8_FILES = (
    "base.js",
    "richards.js",
    "deltablue.js",
    "crypto.js",
    "raytrace.js",
    "earley-boyer.js",
    "regexp.js",
    "splay.js",
    "navier-stokes.js",
)
V8_CASES = (
    "Crypto",
    "DeltaBlue",
    "EarleyBoyer",
    "NavierStokes",
    "RayTrace",
    "RegExp",
    "Richards",
    "Splay",
)
BENCH_DIR = Path(__file__).resolve().parent


def host_elf_machine() -> int:
    if sys.platform != "linux":
        raise SystemExit(f"linux-peers.py only supports 64-bit Linux hosts (got {sys.platform})")
    hdr = Path("/proc/self/exe").read_bytes()[:20]
    if hdr[:4] != b"\x7fELF" or hdr[4] != 2:
        raise SystemExit("linux-peers.py requires a 64-bit Linux ELF host")
    e_machine = struct.unpack("<H", hdr[18:20])[0]
    if e_machine not in SUPPORTED_LINUX_MACHINES:
        raise SystemExit(f"Unsupported Linux ELF e_machine={e_machine}; expected 62 or 183")
    return e_machine


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def dump_json(path: Path, value) -> None:
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    tmp.replace(path)


def gm(values) -> float:
    vals = list(values)
    return math.exp(sum(math.log(v) for v in vals) / len(vals))


def load_jetstream_manifests(corpus_root: Path):
    prep_dir = corpus_root / "prepared-jet"
    comp_dir = corpus_root / "compressed"
    files: dict[str, str] = {}
    cases: list[dict] = []
    manifest_shas: dict[str, str] = {}
    for name in ("jetstream10.json", "jetstream-extra8.json"):
        mp = BENCH_DIR / name
        manifest_shas[name] = sha(mp)
        m = load_json(mp)
        for rel, digest in m["files"].items():
            if Path(rel).is_absolute() or ".." in Path(rel).parts:
                raise ValueError(f"Unsafe relative path in manifest: {rel}")
            unpack = prep_dir / rel.removesuffix(".z")
            src = comp_dir / Path(rel).name if rel.endswith(".z") else unpack
            if not src.is_file():
                raise FileNotFoundError(f"Missing corpus file: {src}")
            if sha(src) != digest:
                raise ValueError(f"Corpus hash mismatch: {rel}")
            if src != unpack:
                if not unpack.is_file() or zlib.decompress(src.read_bytes()) != unpack.read_bytes():
                    raise ValueError(f"Decompressed corpus mismatch: {rel}")
            files[rel] = unpack.as_posix()
        for c in m["cases"]:
            if c["name"] != "OfflineAssembler":
                cases.append(c)
    runner = prep_dir / "jetstream-extra-runner.js"
    if not runner.is_file():
        runner = BENCH_DIR / "jetstream-extra-runner.js"
    return prep_dir, runner, files, cases, manifest_shas


def engine_cmd(record: dict, script: Path) -> list[str]:
    kind = record["engine"]
    binary = record["binary"]
    extra = list(record.get("arguments", []))
    if kind == "quickjs-ng":
        if "--std" not in extra:
            extra.append("--std")
        return [binary, *extra, str(script)]
    if kind == "node":
        if "--jitless" not in extra:
            extra.append("--jitless")
        return [binary, *extra, str(script)]
    if kind == "primjs":
        return [binary, *extra, str(script)]
    if kind == "hermes":
        if not any(a.startswith("-O") for a in extra):
            extra.append("-O")
        return [binary, *extra, str(script)]
    raise ValueError(f"Unsupported engine kind: {kind}")


def build_v8_script(kind: str, v8_dir: Path, wd: Path) -> Path:
    root = v8_dir.as_posix() + "/"
    if kind == "quickjs-ng":
        p = wd / "host.js"
        p.write_text(
            f"const root={json.dumps(root)};\n"
            "globalThis.load=p=>std.loadScript(root+p);\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            'load("run.js");\n',
            encoding="utf-8",
        )
        return p
    if kind == "node":
        p = wd / "host.cjs"
        p.write_text(
            f"const root={json.dumps(root)};\n"
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "globalThis.print=(...a)=>fs.writeSync(1,a.join(' ')+'\\n');\n"
            "globalThis.load=p=>vm.runInThisContext(fs.readFileSync(root+p,'utf8'),{filename:p});\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            'load("run.js");\n',
            encoding="utf-8",
        )
        return p
    if kind == "primjs":
        p = wd / "host.js"
        p.write_text(
            f"const root={json.dumps(root)};\n"
            "globalThis.performance={now:()=>__date_clock()/1000};\n"
            "const __primLoad=globalThis.load;\n"
            "globalThis.load=p=>__primLoad(root+p);\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            'load("run.js");\n',
            encoding="utf-8",
        )
        return p
    if kind == "hermes":
        parts = [
            "globalThis.performance={now:()=>Date.now()};\n",
            'globalThis.scriptArgs=["bench.js"];\n',
        ]
        for fn in V8_FILES:
            parts.append((v8_dir / fn).read_bytes().decode("utf-8") + "\n")
        run_lines = [
            line
            for line in (v8_dir / "run.js").read_bytes().decode("utf-8").splitlines()
            if not line.strip().startswith("load(")
        ]
        parts.append("\n".join(run_lines) + "\n")
        p = wd / "bundle_v8.js"
        p.write_text("".join(parts), encoding="utf-8")
        return p
    raise ValueError(kind)


def build_micro_script(kind: str, v8_dir: Path, wd: Path) -> Path:
    root = v8_dir.as_posix() + "/"
    micro_name = "micro.js" if (v8_dir / "micro.js").is_file() else "microbench.js"
    if kind == "quickjs-ng":
        p = wd / "host.js"
        p.write_text(
            f"const root={json.dumps(root)};\n"
            "globalThis.load=p=>std.loadScript(root+p);\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            f"load({json.dumps(micro_name)});\n",
            encoding="utf-8",
        )
        return p
    if kind == "node":
        p = wd / "host.cjs"
        p.write_text(
            f"const root={json.dumps(root)};\n"
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "globalThis.print=(...a)=>fs.writeSync(1,a.join(' ')+'\\n');\n"
            "globalThis.load=p=>vm.runInThisContext(fs.readFileSync(root+p,'utf8'),{filename:p});\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            f"load({json.dumps(micro_name)});\n",
            encoding="utf-8",
        )
        return p
    if kind == "primjs":
        p = wd / "host.js"
        p.write_text(
            f"const root={json.dumps(root)};\n"
            "globalThis.performance={now:()=>__date_clock()/1000};\n"
            "const __primLoad=globalThis.load;\n"
            "globalThis.load=p=>__primLoad(root+p);\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            f"load({json.dumps(micro_name)});\n",
            encoding="utf-8",
        )
        return p
    if kind == "hermes":
        p = wd / "bundle_micro.js"
        p.write_text(
            "globalThis.performance={now:()=>Date.now()};\n"
            'globalThis.scriptArgs=["bench.js"];\n'
            + (v8_dir / micro_name).read_bytes().decode("utf-8")
            + "\n",
            encoding="utf-8",
        )
        return p
    raise ValueError(kind)


def build_jet_script(
    kind: str,
    phase: str,
    case: dict,
    iterations: int,
    files: dict[str, str],
    prep_dir: Path,
    runner: Path,
    wd: Path,
) -> Path:
    cfg = dict(
        case,
        phase=phase,
        iterations=iterations,
        files=[files[k] for k in case["files"]],
        preload={k: files[v] for k, v in case["preload"].items()},
        randomScript=(prep_dir / "deterministic-random.js").as_posix()
        if case["deterministic_random"]
        else None,
        binaryPreloads={},
    )
    for k, fp in cfg["preload"].items():
        if k.endswith(".wasm"):
            cfg["binaryPreloads"][fp] = list(Path(fp).read_bytes())
    common = "config:" + json.dumps(cfg, separators=(",", ":"))
    runner_posix = runner.as_posix()

    if kind == "quickjs-ng":
        p = wd / "host.js"
        p.write_text(
            "let __step=0;globalThis.__jetExtra={"
            + common
            + ",now:()=>os.now()/1000,read:p=>std.loadFile(p),load:p=>std.loadScript(p),"
            "flush:()=>std.out.flush(),readline:()=>(__step++===0?'GO':'CHECK'),"
            "exit:n=>std.exit(n)};\n"
            f"__jetExtra.load({json.dumps(runner_posix)});\n",
            encoding="utf-8",
        )
        return p
    if kind == "node":
        p = wd / "host.cjs"
        p.write_text(
            "const fs=require('node:fs'),vm=require('node:vm');\n"
            "const nativePerformance=require('node:perf_hooks').performance;\n"
            "globalThis.print=(...v)=>fs.writeSync(1,v.map(String).join(' ')+'\\n');\n"
            "let __step=0;globalThis.__jetExtra={"
            + common
            + ",now:()=>nativePerformance.now(),read:p=>fs.readFileSync(p,'utf8'),"
            "load:p=>vm.runInThisContext(fs.readFileSync(p,'utf8'),{filename:p}),"
            "flush:()=>{},readline:()=>(__step++===0?'GO':'CHECK'),exit:n=>process.exit(n)};\n"
            f"__jetExtra.load({json.dumps(runner_posix)});\n",
            encoding="utf-8",
        )
        return p
    if kind == "primjs":
        p = wd / "host.js"
        p.write_text(
            "const __primLoad=globalThis.load,__primRead=globalThis.read;\n"
            "let __step=0;globalThis.__jetExtra={"
            + common
            + ",now:()=>__date_clock()/1000,read:p=>__primRead(p),load:p=>__primLoad(p),"
            "flush:()=>{},readline:()=>(__step++===0?'GO':'CHECK'),"
            "exit:n=>{if(n)throw Error('exit:'+n);}};\n"
            f"__jetExtra.load({json.dumps(runner_posix)});\n",
            encoding="utf-8",
        )
        return p
    if kind == "hermes":
        pre_map = {}
        for k, fp in cfg["preload"].items():
            if not k.endswith(".wasm"):
                pre_map[fp] = Path(fp).read_bytes().decode("utf-8")
        if case["name"] == "bigint-noble-ed25519" and len(cfg["files"]) >= 2:
            f1 = cfg["files"][1]
            pre_map[f1] = Path(f1).read_bytes().decode("utf-8")
        parts = [
            "const __HERMES_FILES=" + json.dumps(pre_map, separators=(",", ":")) + ";\n"
            "let __step=0;\n"
            "globalThis.self=globalThis;\n"
            "globalThis.__jetExtra={" + common + ",now:()=>Date.now(),"
            "read:p=>{if(!(p in __HERMES_FILES))throw Error('Missing preload: '+p);"
            "return __HERMES_FILES[p];},"
            "load:p=>{},flush:()=>{},readline:()=>(__step++===0?'GO':'CHECK'),"
            "exit:n=>quit(n)};\n"
        ]
        if cfg["randomScript"]:
            parts.append(Path(cfg["randomScript"]).read_bytes().decode("utf-8") + "\n;\n")
        for fp in cfg["files"]:
            parts.append(Path(fp).read_bytes().decode("utf-8") + "\n;\n")
        parts.append(runner.read_bytes().decode("utf-8") + "\n")
        p = wd / "bundle_jet.js"
        p.write_text("".join(parts), encoding="utf-8")
        return p
    raise ValueError(kind)


def clean_env(record: dict) -> dict[str, str]:
    env = {
        k: v
        for k, v in os.environ.items()
        if not k.upper().startswith(("QJS_", "JSC_", "BENCH_", "NODE_OPTIONS", "NODE_V8_COVERAGE"))
    }
    env["LC_ALL"] = "C"
    env.update(record.get("env", {}))
    return env


def run_process(cmd: list[str], env: dict[str, str], cpu: int, timeout_s: int, wd: Path):
    rss_file = wd / "peak_rss_kib.txt"
    full_cmd = ["/usr/bin/time", "-f", "%M", "-o", str(rss_file), "taskset", "-c", str(cpu), *cmd]
    started = time.monotonic()
    out_file = wd / "stdout.txt"
    err_file = wd / "stderr.txt"
    child = None
    timed_out = False
    try:
        with out_file.open("wb") as so, err_file.open("wb") as se:
            child = subprocess.Popen(
                full_cmd, cwd=wd, env=env, stdout=so, stderr=se, start_new_session=True
            )
            try:
                rc = child.wait(timeout=timeout_s)
            except subprocess.TimeoutExpired:
                timed_out = True
                os.killpg(child.pid, signal.SIGKILL)
                child.wait()
                rc = 124
    except KeyboardInterrupt:
        if child is not None and child.poll() is None:
            os.killpg(child.pid, signal.SIGKILL)
            child.wait()
        raise
    elapsed = time.monotonic() - started
    stdout = out_file.read_text(encoding="utf-8", errors="replace")
    stderr = err_file.read_text(encoding="utf-8", errors="replace")
    rss_kib = 0
    if rss_file.is_file():
        raw = rss_file.read_text(encoding="utf-8", errors="replace").strip().splitlines()
        if raw and raw[-1].strip().isdecimal():
            rss_kib = int(raw[-1].strip())
    return rc, stdout, stderr, rss_kib, elapsed, timed_out


def main() -> int:
    e_machine = host_elf_machine()
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("suite", choices=["v8", "micro", "jetstream", "all"])
    ap.add_argument("--corpus", type=Path, required=True, help="Pinned corpus root directory")
    ap.add_argument("--engines", type=Path, required=True, help="JSON array of engine records")
    ap.add_argument("--output", type=Path, required=True, help="Output directory for results")
    ap.add_argument("--cpu", type=int, default=1, help="Pinned logical CPU id")
    ap.add_argument("--v8-blocks", type=int, default=4)
    ap.add_argument("--micro-blocks", type=int, default=6)
    ap.add_argument("--jet-blocks", type=int, default=2)
    ap.add_argument("--iterations", type=int, default=2, help="Measured JetStream iterations")
    ap.add_argument("--timeout", type=int, default=600)
    ap.add_argument("--cases", help="Optional comma-separated JetStream case subset")
    ap.add_argument(
        "--jet-phase",
        choices=["compatibility", "bench"],
        default="bench",
        help="JetStream execution phase",
    )
    a = ap.parse_args()

    if not Path("/usr/bin/time").is_file():
        raise SystemExit("GNU /usr/bin/time is required for peak RSS measurement")
    if a.cpu not in os.sched_getaffinity(0):
        raise SystemExit(
            f"CPU {a.cpu} is not in allowed affinity set {sorted(os.sched_getaffinity(0))}"
        )
    aslr_mode = int(Path("/proc/sys/kernel/randomize_va_space").read_text().strip())
    if aslr_mode == 0:
        raise SystemExit("Benchmarking requires normal kernel ASLR (randomize_va_space > 0)")

    engines = load_json(a.engines)
    if not isinstance(engines, list) or not engines:
        raise SystemExit("--engines must be a non-empty JSON array")
    seen_names: set[str] = set()
    for rec in engines:
        name = rec["name"]
        if name in seen_names:
            raise SystemExit(f"Duplicate engine name: {name}")
        seen_names.add(name)
        kind = rec.setdefault("engine", "quickjs-ng")
        if kind not in SUPPORTED_ENGINES:
            raise SystemExit(f"Unsupported engine kind {kind!r} for {name}")
        binary = Path(rec["binary"]).resolve()
        if not binary.is_file():
            raise SystemExit(f"Missing binary for {name}: {binary}")
        actual = sha(binary)
        if rec.get("sha256", actual) != actual:
            raise SystemExit(f"SHA-256 mismatch for {name}: expected {rec['sha256']} got {actual}")
        rec["binary"] = str(binary)
        rec["sha256"] = actual

    corpus_root = a.corpus.resolve()
    v8_dir = corpus_root / "v8"
    out_dir = a.output.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    prep_dir = runner = files = cases = manifest_shas = None
    if a.suite in ("jetstream", "all"):
        prep_dir, runner, files, cases, manifest_shas = load_jetstream_manifests(corpus_root)
        if a.cases:
            wanted = set(a.cases.split(","))
            unknown = wanted - {c["name"] for c in cases}
            if unknown:
                raise SystemExit(f"Unknown JetStream cases: {sorted(unknown)}")
            cases = [c for c in cases if c["name"] in wanted]

    meta = {
        "schema": 1,
        "date_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "platform": platform.platform(),
        "machine": platform.machine(),
        "elf_machine": e_machine,
        "affinity_cpu": a.cpu,
        "aslr_mode": aslr_mode,
        "engines": engines,
        "manifest_sha256": manifest_shas or {},
    }
    dump_json(out_dir / "meta.json", meta)

    suites_plan = []
    if a.suite in ("v8", "all"):
        suites_plan.append(("v8", a.v8_blocks))
    if a.suite in ("micro", "all"):
        suites_plan.append(("micro", a.micro_blocks))
    if a.suite in ("jetstream", "all"):
        suites_plan.append((a.jet_phase, 1 if a.jet_phase == "compatibility" else a.jet_blocks))

    ref_checks: dict[str, object] = {}

    def run_item(suite_name: str, block: int, rec: dict, case: dict | None = None):
        ename = rec["name"]
        kind = rec["engine"]
        cname = case["name"] if case else suite_name
        key = f"{suite_name}-{block:02d}-{ename}" + (f"-{cname}" if case else "")
        dest = out_dir / f"{key}.json"
        if dest.exists():
            return load_json(dest)

        with tempfile.TemporaryDirectory(dir=out_dir, prefix="job-") as wd_s:
            wd = Path(wd_s)
            if suite_name == "v8":
                script = build_v8_script(kind, v8_dir, wd)
            elif suite_name == "micro":
                script = build_micro_script(kind, v8_dir, wd)
            else:
                script = build_jet_script(
                    kind, suite_name, case, a.iterations, files, prep_dir, runner, wd
                )
            cmd = engine_cmd(rec, script)
            rc, stdout, stderr, rss_kib, elapsed, timed_out = run_process(
                cmd, clean_env(rec), a.cpu, a.timeout, wd
            )
            (out_dir / f"{key}.log").write_text(stdout, encoding="utf-8")
            if stderr:
                (out_dir / f"{key}.stderr").write_text(stderr, encoding="utf-8")
            if rc != 0:
                row = {
                    "engine": ename,
                    "engine_kind": kind,
                    "block": block,
                    "name": cname,
                    "status": "FAIL",
                    "rc": rc,
                    "timed_out": timed_out,
                    "rss_kib": rss_kib,
                    "elapsed_s": elapsed,
                    "err": (stderr.strip() or stdout.strip())[-400:],
                }
                dump_json(dest, row)
                print(f"[linux-peers] {key} FAIL rc={rc} :: {row['err'][:120]}", flush=True)
                return row

            row = {
                "engine": ename,
                "engine_kind": kind,
                "block": block,
                "status": "OK",
                "rss_kib": rss_kib,
                "elapsed_s": elapsed,
            }
            if suite_name == "v8":
                vals = {
                    k.strip(): float(v)
                    for k, v in re.findall(r"^([^:\n]+):\s*([\d.]+)\s*$", stdout, re.M)
                }
                score = vals.pop("Score (version 7)", None)
                if score is None or set(vals) != set(V8_CASES):
                    row.update(status="FAIL", err="Incomplete V8 output: " + stdout[-300:])
                    dump_json(dest, row)
                    print(f"[linux-peers] {key} FAIL :: {row['err'][:120]}", flush=True)
                    return row
                row.update(score=score, cases=vals)
            elif suite_name == "micro":
                vals = {}
                for line in stdout.splitlines():
                    toks = line.split()
                    if len(toks) >= 3 and toks[1].isdigit():
                        try:
                            vals[toks[0]] = float(toks[2])
                        except ValueError:
                            pass
                if len(vals) < 56:
                    row.update(status="FAIL", found=len(vals), err=stdout[-300:])
                    dump_json(dest, row)
                    print(f"[linux-peers] {key} FAIL micro found={len(vals)}", flush=True)
                    return row
                row.update(
                    cases=vals,
                    score=gm(v for k, v in vals.items() if k != "sort_bench" and v > 0),
                )
            else:
                done_lines = [
                    json.loads(l[5:]) for l in stdout.splitlines() if l.startswith("DONE ")
                ]
                if len(done_lines) != 1:
                    row.update(
                        status="FAIL", name=cname, err=(stderr.strip() or stdout.strip())[-400:]
                    )
                    dump_json(dest, row)
                    print(f"[linux-peers] {key} FAIL no DONE", flush=True)
                    return row
                payload = done_lines[0]
                if not payload.get("supplemental_validation_completed"):
                    row.update(status="FAIL", name=cname, err="Validation incomplete")
                    dump_json(dest, row)
                    print(f"[linux-peers] {key} FAIL validation incomplete", flush=True)
                    return row
                if cname in ref_checks and payload["checks"] != ref_checks[cname]:
                    row.update(
                        status="FAIL",
                        name=cname,
                        err=f"Cross-engine check mismatch: {payload['checks']}",
                    )
                    dump_json(dest, row)
                    print(f"[linux-peers] {key} FAIL check mismatch", flush=True)
                    return row
                if kind == "quickjs-ng" or cname not in ref_checks:
                    ref_checks[cname] = payload["checks"]
                body = [s["body_ms"] for s in payload["samples"]]
                row.update(
                    name=cname,
                    phase=suite_name,
                    cold_ms=payload["cold"]["body_ms"],
                    warmup_ms=payload["warmup"]["body_ms"] if payload["warmup"] else None,
                    body_ms=body,
                    checks=payload["checks"],
                )
            dump_json(dest, row)
            metric = row.get("score", row.get("cold_ms", 0))
            print(
                f"[linux-peers] {key} {round(metric, 3)} (rss={rss_kib / 1024:.1f} MiB)", flush=True
            )
            return row

    done_suites: dict[str, int] = {}
    for suite_name, nblocks in suites_plan:
        print(
            f"=== [linux-peers] SUITE {suite_name} ({nblocks} blocks, {len(engines)} engines) ===",
            flush=True,
        )
        pairs = [
            (rec, c)
            for c in (cases if suite_name in ("compatibility", "bench") else [None])
            for rec in engines
        ]
        for b in range(1, nblocks + 1):
            for rec, c in pairs if b % 2 else pairs[::-1]:
                run_item(suite_name, b, rec, c)
        done_suites[suite_name] = nblocks
        write_summary(out_dir, meta, engines, cases or [], done_suites)

    for rec in engines:
        if sha(Path(rec["binary"])) != rec["sha256"]:
            raise SystemExit(f"Measured binary changed during run: {rec['name']}")
    print("LINUX_PEERS_BENCH_DONE", out_dir / "summary.json", flush=True)
    return 0


def write_summary(
    out_dir: Path, meta: dict, engines: list[dict], cases: list[dict], done_suites: dict[str, int]
) -> None:
    summary = {
        "platform": meta["platform"],
        "machine": meta["machine"],
        "elf_machine": meta["elf_machine"],
        "affinity_cpu": meta["affinity_cpu"],
        "engines": {
            r["name"]: {"engine": r["engine"], "binary": r["binary"], "sha256": r["sha256"]}
            for r in engines
        },
        "suites": {},
    }
    names = [r["name"] for r in engines]

    if "v8" in done_suites:
        nb = done_suites["v8"]
        v8_sum = {}
        for n in names:
            rs = [load_json(out_dir / f"v8-{b:02d}-{n}.json") for b in range(1, nb + 1)]
            ok = [r for r in rs if r.get("status") == "OK"]
            if len(ok) == nb:
                v8_sum[n] = {
                    "status": "OK",
                    "median_score": S.median(r["score"] for r in ok),
                    "rounds": [r["score"] for r in ok],
                    "median_rss_mib": S.median(r["rss_kib"] for r in ok) / 1024.0,
                    "cases": {k: S.median(r["cases"][k] for r in ok) for k in V8_CASES},
                }
            else:
                v8_sum[n] = {"status": "FAIL", "ok": len(ok), "total": nb}
        summary["suites"]["v8"] = v8_sum

    if "micro" in done_suites:
        nb = done_suites["micro"]
        m_sum = {}
        for n in names:
            rs = [load_json(out_dir / f"micro-{b:02d}-{n}.json") for b in range(1, nb + 1)]
            ok = [r for r in rs if r.get("status") == "OK"]
            if len(ok) == nb:
                cnames = [k for k in ok[0]["cases"] if k != "sort_bench"]
                per_case = {k: S.median(r["cases"][k] for r in ok) for k in cnames}
                m_sum[n] = {
                    "status": "OK",
                    "micro56_geomean_ns": gm(per_case.values()),
                    "rounds": [r["score"] for r in ok],
                    "sort_bench_us": S.median(r["cases"]["sort_bench"] for r in ok)
                    if "sort_bench" in ok[0]["cases"]
                    else None,
                    "median_rss_mib": S.median(r["rss_kib"] for r in ok) / 1024.0,
                    "cases": per_case,
                }
            else:
                m_sum[n] = {"status": "FAIL", "ok": len(ok), "total": nb}
        summary["suites"]["micro"] = m_sum

    for jphase in ("compatibility", "bench"):
        if jphase not in done_suites:
            continue
        nb = done_suites[jphase]
        j_sum = {}
        passed_sets = []
        for n in names:
            per_case = {}
            failed = []
            rss_vals = []
            for c in cases:
                cn = c["name"]
                crs = [
                    load_json(out_dir / f"{jphase}-{b:02d}-{n}-{cn}.json") for b in range(1, nb + 1)
                ]
                if all(r.get("status") == "OK" for r in crs):
                    if jphase == "bench":
                        per_case[cn] = S.median(S.mean(r["body_ms"]) for r in crs)
                    else:
                        per_case[cn] = S.median(r["cold_ms"] for r in crs)
                    rss_vals.extend(r["rss_kib"] for r in crs)
                else:
                    failed.append({"case": cn, "err": crs[0].get("err", "failed")[:160]})
            passed_sets.append(set(per_case))
            j_sum[n] = {
                "passed_cases": len(per_case),
                "total_cases": len(cases),
                "failed_cases": failed,
                "all_cases_geomean_ms": gm(per_case.values())
                if len(per_case) == len(cases) and cases
                else None,
                "passed_geomean_ms": gm(per_case.values()) if per_case else None,
                "median_rss_mib": (S.median(rss_vals) / 1024.0) if rss_vals else None,
                "max_rss_mib": (max(rss_vals) / 1024.0) if rss_vals else None,
                "cases": per_case,
            }
        common = sorted(set.intersection(*passed_sets)) if passed_sets else []
        for n in names:
            j_sum[n]["common_cases_count"] = len(common)
            j_sum[n]["common_geomean_ms"] = (
                gm(j_sum[n]["cases"][k] for k in common) if common else None
            )
        summary["suites"]["jetstream17" if jphase == "bench" else "jetstream_compatibility"] = j_sum

    dump_json(out_dir / "summary.json", summary)


if __name__ == "__main__":
    raise SystemExit(main())
