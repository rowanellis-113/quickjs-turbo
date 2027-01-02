# QuickJS-Turbo v0.18.0-turbo.6 benchmark report

We measured [`61fc72b1`](https://github.com/rowanellis-113/quickjs-turbo/commit/61fc72b19f715a79bb5ea832dac1a67f8a9b288c) on January 2, 2027. Each pair uses the same executable or WebAssembly module. We changed one runtime flag between launches. Stock QuickJS-NG `0.18.0` comes from the pinned source tree with Turbo disabled.

## V8-v7 and peak memory

| Target | Mode | V8-v7 median ↑ | Min–max | Peak RSS MiB ↓ |
| --- | --- | ---: | ---: | ---: |
| Linux x86-64 | TJIT + RJIT | 3,784.5 | 3,762–3,816 | 208.5 |
| Linux x86-64 | JIT off | 2,318.5 | 2,306–2,334 | 182.6 |
| Linux x86-64 | NG 0.18.0 | 1,146.5 | 1,144–1,156 | 154.5 |
| macOS x86-64 | TJIT + RJIT | 3,260.1 | 3,182.0–3,275.7 | 205.1 |
| macOS x86-64 | JIT off | 2,075.9 | 2,052.4–2,080.9 | 179.3 |
| macOS x86-64 | NG 0.18.0 | 1,017.8 | 997.3–1,032.3 | 170.7 |
| WASI · Wasmtime 48 | AUTO (Tier-0) | 1,027.0 | 1,018–1,046 | 114.4 |
| WASI · Wasmtime 48 | JIT off | 1,041.0 | 1,032–1,044 | 114.3 |
| WASI · Wasmtime 48 | NG 0.18.0 | 747.0 | 744–748 | 112.8 |

On Linux, the default scored **1.63×** the interpreter result (**3.30×** stock NG `0.18.0`) and used **26.0 MiB** more peak RSS than JIT off. It led in all four blocks. On macOS x86-64 (`f74ea02a`, Intel Core i5-7360U, Apple Clang 15.0), the default scored **1.57×** the interpreter result (**3.20×** stock NG `0.18.0`, **2.71×** Bellard) and used **25.8 MiB** more peak RSS than JIT off (**205.1** vs **179.3 MiB**), leading in all four blocks. On standalone Wasmtime 48 (where default `QJS_WASM_JIT=AUTO` stays on the `WASM32_TURBO` Tier-0 split-loop interpreter because no Layer-2 host bridge is bound), default and JIT-off tracked within **1.34%** (**0.99×**, **1.37×** stock NG `0.18.0`) with identical median peak RSS (**+0.03 MiB**; default won block 4 and JIT off won blocks 1–3). We calculate ratios and differences from the unrounded medians for each target.

| Block | Linux default / off | WASI default / off | WASI peak MiB (default / off / NG) |
| --- | ---: | ---: | ---: |
| 1 | 3,816 / 2,334 | 1,023 / 1,032 | 180.1 / 114.3 / 112.8 |
| 2 | 3,784 / 2,320 | 1,018 / 1,040 | 114.4 / 114.3 / 112.7 |
| 3 | 3,785 / 2,306 | 1,031 / 1,042 | 114.3 / 114.4 / 112.8 |
| 4 | 3,762 / 2,317 | 1,046 / 1,044 | 114.2 / 114.3 / 113.1 |

The first Turbo WASI launch peaked at 180.1 MiB while Wasmtime populated its module cache; subsequent launches settled at 114.2–114.4 MiB. We left the Wasmtime cache in place across launches. These peaks include host memory. Measuring guest heap usage requires separate instrumentation.

- **Linux x86-64.** GCC 13.3, Release, `LINUX_X86_64`. The default enables TJIT for JavaScript and RJIT for regular expressions. The control sets `QJS_BASELINE_JIT=0` (equivalent to `qjs --no-jit` or `QJS_TURBO_OPT_JIT_OFF`).
- **macOS x86-64.** Apple Clang 15.0, Release, `MACOS_X86_64` on `MacBookPro14,1` (Intel Core i5-7360U, Darwin 22.6.0, `darwin-thread-affinity-tag-1`), measured on commit [`f74ea02a`](https://github.com/rowanellis-113/quickjs-turbo/commit/f74ea02a0301e764e0e3998b09ede3cf0a86de79) (same C/ASM engine as `61fc72b1`). Default TJIT and `QJS_BASELINE_JIT=0` TVM share one executable; same-session controls add `PORTABLE`, Bellard `2026-06-04`, and stock NG `0.18.0`.
- **WASI.** WASI SDK 34, `WASM32_TURBO`, Wasmtime 48.0.11. Under default `QJS_WASM_JIT=AUTO`, standalone Wasmtime stays on the Tier-0 split-loop interpreter with zero L1 compilation overhead until a host binds a Layer-2 compiler callback (`QJS_WasmJitBindHost`). Explicit `QJS_WASM_JIT=1` forces the Layer-1 register interpreter. The control sets `QJS_WASM_JIT=0` inside the guest. The host engine keeps its default settings. RSS covers the entire Wasmtime process, including host compilation and the guest.
- **Sampling.** Ryzen 3 3300X, WSL2, CPU 2, ASLR enabled, idle host. Four serial blocks alternate default → off → NG and the reverse. Each sample starts a fresh process. We take the median score and the median of the process peaks separately. GNU time reports peak RSS in KiB. Divide by 1,024 for MiB.
- **Limits.** We kept all samples, including the first launch of each Wasm module with the normal Wasmtime cache settings. The ranges show all four scores. Compare modes within each target and session. These measurements cannot establish a per-context footprint or performance on other operating systems.

[Linux samples and hashes](linux.json) · [WASI samples and hashes](wasm.json) · [macOS x86-64 5-engine report](macos-x86_64.md) · [macOS samples and hashes](macos-x86_64.json)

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

### macOS ARM64 5-engine cohort and C → JS calls

We also ran the full 5-engine cohort (`V8-v7` 4 blocks, `micro56` 6 blocks, `JetStream-17` 2 bench blocks + 17×5 compatibility checks, and `nsh_jscall` 5 alternating blocks) on `iMac21,2` (Apple M1, Darwin 25.5.0, Apple Clang 14.0, `f74ea02a`) via [`vm/tools/arm64/macos/bench_macos.py`](../../../tools/arm64/macos/bench_macos.py). See [macos-arm64.md](macos-arm64.md) and [macos-arm64.json](macos-arm64.json) for per-workload medians, launch-order ranges, and binary SHA-256 digests.

| Engine (`MACOS_ARM64` · `f74ea02a`) | V8-v7 ↑ | micro56 ns/op ↓ | JetStream-17 ms ↓ | V8 peak MiB ↓ | Five C → JS ns ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (default) | 5,251.7 | 13.45 | 59.44 | 210.9 | 66.30 |
| QuickJS-Turbo TVM (`QJS_BASELINE_JIT=0`) | 2,860.9 | 22.86 | 91.64 | 164.8 | 82.16 |
| QuickJS-Turbo PORTABLE | 2,183.2 | 34.14 | 104.80 | 161.1 | 68.99 |
| Bellard QuickJS 2026-06-04 | 1,773.6 | 39.74 | 143.96 | 152.0 | — |
| QuickJS-NG 0.18.0 | 1,562.4 | 41.41 | 155.97 | 160.8 | 88.12 |

On macOS ARM64, TJIT swept **17/17** JetStream-17 workloads against both stock NG `0.18.0` (**2.62×**) and Bellard (**2.42×**) at **19.73 MiB** median JetStream peak RSS (`10.57 MiB` with JIT off, `188.09 MiB` on `typescript-octane`), reached **3.36×** NG (**1.84×** TVM) on V8-v7, and cut `mount_component` from **366.6 ns** (JIT off) and **606.1 ns** (NG) to **178.1 ns**, reaching **66.30 ns** on the five C → JS cases (**47.16 ns** all-6 geomean, **145.39 ns** reactive 1–3 geomean). Head-to-head 3-block alternating A/B checks against the PR #64 build (`43e39488`) confirmed TJIT V8-v7 parity (**+0.42%**) with **-180 KB** smaller Mach-O `__TEXT`, alongside the intentional Phase 2A/2B tradeoffs on `array_push`/`array_pop` (`#77`) and `--no-jit` call-leaf microbenchmarks (`#78`).

### macOS x86-64 5-engine cohort and C → JS calls

We also ran the full 5-engine cohort (`V8-v7` 4 blocks, `micro56` 6 blocks, `JetStream-17` 2 bench blocks + 17×5 compatibility checks, and `nsh_jscall` 32 alternating blocks) on `MacBookPro14,1` (Intel Core i5-7360U, Darwin 22.6.0, Apple Clang 15.0, `f74ea02a`) via [`vm/tools/x86/macos/bench_macos.py`](../../../tools/x86/macos/bench_macos.py). See [macos-x86_64.md](macos-x86_64.md) and [macos-x86_64.json](macos-x86_64.json) for per-workload medians, launch-order ranges, and binary SHA-256 digests.

| Engine (`MACOS_X86_64` · `f74ea02a`) | V8-v7 ↑ | micro56 ns/op ↓ | JetStream-17 ms ↓ | V8 peak MiB ↓ | Five C → JS ns ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| QuickJS-Turbo TJIT (default) | 3,260.1 | 26.83 | 94.61 | 205.1 | 116.03 |
| QuickJS-Turbo TVM (`QJS_BASELINE_JIT=0`) | 2,075.9 | 42.36 | 148.97 | 179.3 | 137.91 |
| QuickJS-Turbo PORTABLE | 1,413.2 | 63.41 | 183.77 | 159.0 | 127.79 |
| Bellard QuickJS 2026-06-04 | 1,201.5 | 72.89 | 236.48 | 159.3 | — |
| QuickJS-NG 0.18.0 | 1,017.8 | 78.10 | 258.04 | 170.7 | 160.96 |

On macOS x86-64, TJIT swept **17/17** JetStream-17 workloads against both stock NG `0.18.0` (**2.73×**) and Bellard (**2.50×**) at **16.89 MiB** median JetStream peak RSS (`9.23 MiB` with JIT off). Across 32 C → JS blocks, TJIT cut `mount_component` from **670.2 ns** (JIT off) and **1,115.1 ns** (NG) to **345.9 ns**, reaching **116.03 ns** on the five C → JS cases (**88.92 ns** all-6 geomean, **284.82 ns** reactive 1–3 geomean).

### Seven-platform non-macOS full-suite cohort (`61fc72b1`)

Alongside the two macOS cohorts above, we measured `61fc72b1` across **7 additional hardware targets (8 runtime configurations)**, **4 engines** (`default`, `--no-jit`, stock QuickJS-NG `0.18.0`, and Bellard QuickJS `2026-06-04`), and **5 suites** (V8-v7, Micro56, JetStream-17/11, C → JS, and Real-World npm100) on AMD Ryzen 3 3300X (CPU 2) and AWS Graviton2 `Neoverse-N1` (CPU 1):

| Target | V8-v7 ↑ (`def` / `--no-jit` / NG / Bel) | Micro56 ns/op ↓ | JetStream ms ↓ | C → JS ns/call ↓ | npm100 ms ↓ |
| --- | --- | ---: | ---: | ---: | ---: |
| **Linux x86-64** | **3,839.8** / 2,291.3 / 1,160.6 / 1,324.2 | **19.24** | **79.94** | **66.61** | **21.09** |
| **Linux ARM64 (Graviton2)** | **2,288.0** / 1,292.7 / 712.4 / 838.2 | **27.31** | **154.27** | **113.11** | **38.03** |
| **Android x86-64** | **3,764.5** / 2,336.0 / 1,180.5 / 1,370.7 | **19.94** | **81.95** | **63.76** | **21.39** |
| **Android ARM64 (Graviton2)** | **2,252.8** / 1,280.0 / 751.3 / 858.3 | **25.80** | **158.58** | **117.12** | **38.99** |
| **Windows x64 MSVC** | **3,558.2** / 2,179.7 / 883.4 / 1,222.9 | **23.44** | **81.51** | **99.81** | **21.94** |
| **Windows x64 MinGW** | **3,841.8** / 2,294.4 / 1,071.2 / 1,204.5 | **20.17** | **73.26** | **75.40** | **19.62** |
| **WASM · Wasmtime 48 (`AUTO`)** | **1,052.0** / 1,055.0 / 752.0 / 798.0 | **68.18** | **162.65** *(JS11)* | **158.00** | **55.42** |
| **WASM · Node 24 (`L2`)** | **1,319.0** / 1,272.0 / 943.0 / 979.0 | **46.42** | **144.23** *(JS11)* | — | **79.05** |

See the full [seven-platform report](MULTIPLATFORM-turbo.6.md) and [machine-readable summary](multiplatform-summary.json) for all four-engine tables, V8-v7 subtests, JetStream-17 case medians, C → JS breakdowns, and npm100 win rates.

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
