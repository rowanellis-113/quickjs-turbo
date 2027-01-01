# QuickJS-Turbo v0.18.0-turbo.6 benchmark report

We measured [`61fc72b1`](https://github.com/rowanellis-113/quickjs-turbo/commit/61fc72b19f715a79bb5ea832dac1a67f8a9b288c) on January 2, 2027. Each pair uses the same executable or WebAssembly module. We changed one runtime flag between launches. Stock QuickJS-NG `0.18.0` comes from the pinned source tree with Turbo disabled.

## V8-v7 and peak memory

| Target | Mode | V8-v7 median ↑ | Min–max | Peak RSS MiB ↓ |
| --- | --- | ---: | ---: | ---: |
| Linux x86-64 | TJIT + RJIT | 3,784.5 | 3,762–3,816 | 208.5 |
| Linux x86-64 | JIT off | 2,318.5 | 2,306–2,334 | 182.6 |
| Linux x86-64 | NG 0.18.0 | 1,146.5 | 1,144–1,156 | 154.5 |
| WASI · Wasmtime 48 | AUTO (Tier-0) | 1,027.0 | 1,018–1,046 | 114.4 |
| WASI · Wasmtime 48 | JIT off | 1,041.0 | 1,032–1,044 | 114.3 |
| WASI · Wasmtime 48 | NG 0.18.0 | 747.0 | 744–748 | 112.8 |

On Linux, the default scored **1.63×** the interpreter result (**3.30×** stock NG `0.18.0`) and used **26.0 MiB** more peak RSS than JIT off. It led in all four blocks. On standalone Wasmtime 48 (where default `QJS_WASM_JIT=AUTO` stays on the `WASM32_TURBO` Tier-0 split-loop interpreter because no Layer-2 host bridge is bound), default and JIT-off tracked within **1.34%** (**0.99×**, **1.37×** stock NG `0.18.0`) with identical median peak RSS (**+0.03 MiB**; default won block 4 and JIT off won blocks 1–3). We calculate ratios and differences from the unrounded medians for each target.

| Block | Linux default / off | WASI default / off | WASI peak MiB (default / off / NG) |
| --- | ---: | ---: | ---: |
| 1 | 3,816 / 2,334 | 1,023 / 1,032 | 180.1 / 114.3 / 112.8 |
| 2 | 3,784 / 2,320 | 1,018 / 1,040 | 114.4 / 114.3 / 112.7 |
| 3 | 3,785 / 2,306 | 1,031 / 1,042 | 114.3 / 114.4 / 112.8 |
| 4 | 3,762 / 2,317 | 1,046 / 1,044 | 114.2 / 114.3 / 113.1 |

The first Turbo WASI launch peaked at 180.1 MiB while Wasmtime populated its module cache; subsequent launches settled at 114.2–114.4 MiB. We left the Wasmtime cache in place across launches. These peaks include host memory. Measuring guest heap usage requires separate instrumentation.

- **Linux x86-64.** GCC 13.3, Release, `LINUX_X86_64`. The default enables TJIT for JavaScript and RJIT for regular expressions. The control sets `QJS_BASELINE_JIT=0` (equivalent to `qjs --no-jit` or `QJS_TURBO_OPT_JIT_OFF`).
- **WASI.** WASI SDK 34, `WASM32_TURBO`, Wasmtime 48.0.11. Under default `QJS_WASM_JIT=AUTO`, standalone Wasmtime stays on the Tier-0 split-loop interpreter with zero L1 compilation overhead until a host binds a Layer-2 compiler callback (`QJS_WasmJitBindHost`). Explicit `QJS_WASM_JIT=1` forces the Layer-1 register interpreter. The control sets `QJS_WASM_JIT=0` inside the guest. The host engine keeps its default settings. RSS covers the entire Wasmtime process, including host compilation and the guest.
- **Sampling.** Ryzen 3 3300X, WSL2, CPU 2, ASLR enabled, idle host. Four serial blocks alternate default → off → NG and the reverse. Each sample starts a fresh process. We take the median score and the median of the process peaks separately. GNU time reports peak RSS in KiB. Divide by 1,024 for MiB.
- **Limits.** We kept all samples, including the first launch of each Wasm module with the normal Wasmtime cache settings. The ranges show all four scores. Compare modes within each target and session. These measurements cannot establish a per-context footprint or performance on other operating systems.

[Linux samples and hashes](linux.json) · [WASI samples and hashes](wasm.json)

### Node.js 24 WASI Layer-2 host bridge comparison

To show active Layer-2 dynamic `.wasm` code generation (`wasi-jit-host.mjs` / `QJS_WasmJitBindHost`) on the same `61fc72b1` `.wasm` modules, we also ran two alternating V8-v7 blocks on the same Ryzen 3 3300X (Windows, Node.js `v24.13.0`, CPU 2) via [`run_wasi_jit_cli.mjs`](../../../tests/wasm/run_wasi_jit_cli.mjs) with `--require-l2`:

| Host & mode | V8-v7 median ↑ | Min–max | `Crypto` | `EarleyBoyer` | vs NG 0.18.0 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Node 24 WASI · WJIT L2 (`wasi-jit-host.mjs`) | 1,280.0 | 1,273–1,287 | 749.5 | 2,055.0 | 1.37× |
| Node 24 WASI · JIT off (`--no-jit`) | 1,281.0 | 1,278–1,284 | 636.5 | 1,993.0 | 1.37× |
| Node 24 WASI · NG 0.18.0 | 932.0 | 924–940 | 637.5 | 1,567.0 | 1.00× |

With the host bridge bound, Layer-2 compilation lifted compute-heavy `Crypto` by **+17.8%** (`749.5` vs `636.5`) and `EarleyBoyer` by **+3.1%** (`2,055.0` vs `1,993.0`), while call- and allocation-heavy suites (`Richards` `705.5` vs `750.5`, `DeltaBlue` `740.5` vs `783.5`, `Splay` `3,366.5` vs `3,521.0`) balanced out against V8 TurboFan's already-fast Tier-0 interpreter and per-function dynamic module compilation, leaving the overall geomean at parity (**1.00×** vs `--no-jit`, **1.37×** vs NG `0.18.0`).

### Phase 2A / 2B retirement microbenchmark tradeoffs

Retiring high-risk bare-ASM stencils (#77) and Tier-0 overspecializations (#78) removed **-172.0 KB** of `LINUX_X86_64` `.text` and **-12 KiB/thread** of dead ARM64 TLS while improving whole-suite `--no-jit` V8-v7 throughput and nested `Date` `JSON.stringify` (`-32.4%` in head-to-head A/B checks). Targeted microbenchmarks reflect two intentional tradeoffs: removing bare-stack return-object SRO slows synthetic small-object factory loops in TJIT (`36.1 → 61.5 ns/op`, still **2.27×** faster than `--no-jit`), and removing Tier-0 JSON/sort callback capsules routes `--no-jit` `JSON.parse(..., reviver)` and object-comparator `Array.sort(cmp)` through the generic call path (default TJIT `Array.sort(cmp)` remains unchanged and **4.4×** faster than `--no-jit`).

## Calls from C into JavaScript

The [call harness](../../../tools/common/bench/nsh_root_jscall_microbench.c) ran on Linux with the same CPU and runtime controls. Each process warms up for 2,000 iterations. We report the median of 32 blocks for each case. The last row takes a geometric mean inside each block, then the median across blocks. The JS loop stays inside JavaScript, so it is excluded from the five-call aggregate.

| Case (ns) ↓ | Default | JIT off | NG 0.18.0 |
| --- | ---: | ---: | ---: |
| Leaf | 13.50 | 14.85 | 17.80 |
| Captured add | 25.75 | 28.85 | 19.30 |
| JS loop (excluded) | 16.45 | 20.20 | 42.95 |
| Reactive thunk | 164.70 | 190.00 | 242.80 |
| Property getter | 233.65 | 288.80 | 301.15 |
| Mount component | 368.45 | 812.30 | 1204.10 |
| Five C → JS cases | 87.36 | 113.75 | 124.97 |

The largest change was in `mount_component`. The default took 368.45 ns/call against 812.30 ns with JIT off. QuickJS-NG led on captured add (19.30 ns vs 25.75 ns for Turbo).

The initial six blocks recorded five-case medians of 87.97 ns (default), 114.51 ns (off), and 124.28 ns (NG). We kept that screen separate from the [32-block repeat](calls-repeat.json).

## Earlier cohorts and archives

- [v0.18.0-turbo.5 execution-mode report](../turbo.5/BENCHMARK-turbo.5.md) (including December 29 PR #64 builds across Linux, macOS ARM64, macOS x86-64, and WASI)
- [v0.18.0-turbo.4 eight-platform interpreter report](../turbo.4/BENCHMARK-turbo.4.md) and [100 npm packages](../turbo.4/realworld-npm100.md)

## Reproduce the measurements

Start in a fresh build directory. Set `REPO` to the repository path, `V8_DIR` to the V8-v7 corpus from the [benchmark runner](../../../tools/common/bench/README.md), `WASI_SDK` to WASI SDK 34 and `WASMTIME` to the Wasmtime 48.0.11 executable. Run on Linux with CPU 2 available. Save the script below as `run.py` next to the build directories.

```sh
mkdir src
git -C "$REPO" archive 61fc72b19f715a79bb5ea832dac1a67f8a9b288c | tar -xC src
cmake -S src/vm -B native -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQJS_FRAME_BACKEND=AUTO -DQJS_BASELINE_JIT=AUTO -DQJS_FRAME_BUILD_TESTS=OFF
cmake --build native --parallel 1 --target qjs_exe
cmake -S src -B ng -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQJS_ENABLE_TURBO=OFF -DQJS_BUILD_EXAMPLES=OFF
cmake --build ng --parallel 1 --target qjs_exe
for dir in native ng; do
  gcc -O3 -DNDEBUG -Isrc src/vm/tools/common/bench/nsh_root_jscall_microbench.c "$dir/libqjs.a" -lm -ldl -lpthread -o "$dir/call"
done
python3 -B run.py linux
python3 -B src/vm/tools/wasm/build_wasi_peers.py --wasi-sdk "$WASI_SDK" --build-root wasi/build --out-dir wasi/bin --only turbo-tjit,ng --ng-src src --jobs 1
python3 -B run.py wasm
python3 -B run.py linux --repeat-calls
```

<details>
<summary>Measurement script · run.py</summary>

```python
"""Run from the build root described in BENCHMARK-turbo.6.md with Python 3.10+."""
import hashlib
import json
import os
import platform
import re
import subprocess
import sys
from pathlib import Path

root = Path.cwd()
sys.path.insert(0, str(root / "src/vm/tools/common/bench"))
from bootstrap import V8_V7_FILES, verify_v8_dir
from run_bench import V8_SUBTESTS, parse_v8_output

v8 = Path(os.environ["V8_DIR"]).resolve()
assert verify_v8_dir(v8)
os.sched_setaffinity(0, {2})
target = sys.argv[1]
assert target in ("linux", "wasm")
wasm = target == "wasm"
env = {k: v for k, v in os.environ.items() if not k.startswith("QJS_")}


def sha(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def version(*cmd):
    return subprocess.check_output(cmd, text=True).splitlines()[0]


if wasm:
    host = Path(os.environ["WASMTIME"]).resolve()
    binaries = {"turbo": "wasi/bin/qjs-wasm-turbo-tjit.wasm", "ng": "wasi/bin/qjs-wasm-ng.wasm"}
else:
    binaries = {"turbo": "native/qjs", "ng": "ng/qjs", "turbo-call": "native/call", "ng-call": "ng/call"}

receipt = {
    "commit": "61fc72b19f715a79bb5ea832dac1a67f8a9b288c",
    "platform": platform.release(),
    "cpu": re.search(r"model name\s+: (.+)", Path("/proc/cpuinfo").read_text())[1],
    "affinity": sorted(os.sched_getaffinity(0)),
    "aslr": int(Path("/proc/sys/kernel/randomize_va_space").read_text()),
    "compiler": version(os.environ["WASI_SDK"] + "/bin/clang" if wasm else "gcc", "--version"),
    "host": version(str(host), "--version") if wasm else "native",
    "sha256": {key: sha(root / binary) for key, binary in binaries.items()},
    "workload": V8_V7_FILES,
    "v8": [],
}
if not wasm:
    receipt["calls"] = []
    receipt["callSource"] = sha(root / "src/vm/tools/common/bench/nsh_root_jscall_microbench.c")
    receipt["versions"] = [version(str(root / binary), "--version") for binary in ["native/qjs", "ng/qjs"]]
else:
    receipt["hostSha256"] = sha(host)


def measure(mode, suite, block):
    key = "ng" if mode == "ng" else "turbo"
    settings = env.copy()
    args = []
    if wasm:
        args = [str(host), f"--dir={v8}::/v8"]
        if mode == "off":
            args.append("--env=QJS_WASM_JIT=0")
    elif mode == "off":
        settings["QJS_BASELINE_JIT"] = "0"
    if suite == "calls":
        key += "-call"
    args.append(str(root / binaries[key]))
    if suite == "v8":
        path = "/v8/" if wasm else "./"
        args += ["--std", "-e", f"globalThis.load=p=>std.loadScript('{path}'+p); load('run.js');"]
    result = subprocess.run(
        ["/usr/bin/time", "-f", "usage %M %e %U %S", *args],
        cwd=v8, env=settings, text=True, capture_output=True, check=True,
    )
    row = {"block": block, "mode": mode}
    if suite == "v8":
        score, cases = parse_v8_output(result.stdout)
        assert set(cases) == set(V8_SUBTESTS)
        rss, wall, user, system = result.stderr.strip().splitlines()[-1].split()[1:]
        row.update(score=score, cases=cases, rssKiB=int(rss), wall=float(wall),
                   user=float(user), system=float(system))
    else:
        times = re.findall(r"([\d.]+) ns/(?:call|iter)", result.stdout)
        assert len(times) == 6
        row["ns"] = list(map(float, times))
    receipt[suite].append(row)
    Path(f"{target}.json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(suite, block, mode, row.get("score", row.get("ns")), row.get("rssKiB"), flush=True)


suites = [("v8", 4)]
if not wasm:
    suites.insert(0, ("calls", 6))
if sys.argv[2:] == ["--repeat-calls"]:
    assert not wasm
    target = "calls-repeat"
    receipt.pop("v8")
    suites = [("calls", 32)]

for suite, blocks in suites:
    for block in range(1, blocks + 1):
        order = ["default", "off", "ng"]
        for mode in order if block % 2 else reversed(order):
            measure(mode, suite, block)
```

</details>
