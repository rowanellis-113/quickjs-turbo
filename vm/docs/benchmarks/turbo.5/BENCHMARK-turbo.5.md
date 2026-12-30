# QuickJS-Turbo v0.18.0-turbo.5 benchmark report

We measured the [release branch at `519b40b5`](https://github.com/rowanellis-113/quickjs-turbo/commit/519b40b5670ac7618e271c2d1d8ac7c211759b82) on December 31, 2026. Each pair uses the same executable or WebAssembly module. We changed one runtime flag between launches. Stock QuickJS-NG `0.18.0` comes from the pinned source tree with Turbo disabled.

## V8-v7 and peak memory

| Target | Mode | V8-v7 median ↑ | Min–max | Peak RSS MiB ↓ |
| --- | --- | ---: | ---: | ---: |
| Linux x86-64 | TJIT + RJIT | 3,231.5 | 2,755–3,483 | 208.7 |
| Linux x86-64 | JIT off | 2,067.5 | 1,789–2,154 | 182.8 |
| Linux x86-64 | NG 0.18.0 | 1,007.5 | 932–1,021 | 154.5 |
| WASI · Wasmtime 48 | WJIT | 946.5 | 926–972 | 114.7 |
| WASI · Wasmtime 48 | JIT off | 950.5 | 936–975 | 114.5 |
| WASI · Wasmtime 48 | NG 0.18.0 | 685.5 | 675–692 | 113.0 |

On Linux, the default scored **1.56×** the interpreter result and used **25.9 MiB** more peak RSS. It led in all four blocks. On WASI, enabling WJIT lowered the median score by **0.42%** and raised median peak RSS by **0.1 MiB**. Each mode won two blocks. We calculate ratios and differences from the unrounded medians for each target.

| Block | Linux default / off | WASI default / off | WASI peak MiB (default / off / NG) |
| --- | ---: | ---: | ---: |
| 1 | 2,755 / 1,789 | 946 / 938 | 178.1 / 114.5 / 147.3 |
| 2 | 3,162 / 2,054 | 972 / 936 | 114.7 / 114.1 / 113.1 |
| 3 | 3,483 / 2,154 | 947 / 963 | 114.4 / 114.6 / 112.7 |
| 4 | 3,301 / 2,081 | 926 / 975 | 114.7 / 114.7 / 112.9 |

The first Turbo launch peaked at 178.1 MiB and the first NG launch at 147.3 MiB. We left the Wasmtime cache in place across launches. These peaks include host memory. Measuring guest heap usage requires separate instrumentation.

- **Linux x86-64.** GCC 13.3, Release, `LINUX_X86_64`. The default enables TJIT for JavaScript and RJIT for regular expressions. The control sets `QJS_BASELINE_JIT=0`.
- **WASI.** WASI SDK 34, `WASM32_TURBO`, Wasmtime 48.0.11. Standalone Wasmtime uses WJIT L1. The L2 host bridge was absent. The control sets `QJS_WASM_JIT=0` inside the guest. The host engine keeps its default settings. RSS covers the entire Wasmtime process, including host compilation and the guest.
- **Sampling.** Ryzen 3 3300X, WSL2, CPU 2, ASLR enabled. Four serial blocks alternate default → off → NG and the reverse. Each sample starts a fresh process. We take the median score and the median of the process peaks separately. GNU time reports peak RSS in KiB. Divide by 1,024 for MiB.
- **Limits.** Other jobs ran on this workstation. We kept all samples, including the first launch of each Wasm module with the normal Wasmtime cache settings. The ranges show all four scores. Compare modes within each target and session. These measurements cannot establish a change from `turbo.4`, a per-context footprint or performance on other operating systems.

[Linux samples and hashes](linux.json) · [WASI samples and hashes](wasm.json)

## Calls from C into JavaScript

The [call harness](../../../tools/common/bench/nsh_root_jscall_microbench.c) ran on Linux with the same CPU and runtime controls. Each process warms up for 2,000 iterations. We report the median of 32 blocks for each case. The last row takes a geometric mean inside each block, then the median across blocks. The JS loop stays inside JavaScript, so it is excluded from the five-call aggregate.

| Case (ns) ↓ | Default | JIT off | NG 0.18.0 |
| --- | ---: | ---: | ---: |
| Leaf | 13.65 | 15.40 | 18.20 |
| Captured add | 26.10 | 28.60 | 19.50 |
| JS loop (excluded) | 16.65 | 20.95 | 43.40 |
| Reactive thunk | 178.30 | 210.50 | 249.30 |
| Property getter | 249.45 | 295.90 | 342.65 |
| Mount component | 348.45 | 927.10 | 1273.80 |
| Five C → JS cases | 93.20 | 124.62 | 135.54 |

The largest change was in `mount_component`. The default took 348.45 ns/call against 927.10 ns with JIT off. QuickJS-NG led on captured add (19.50 ns vs 26.10 ns for Turbo).

The initial six blocks varied across short calls. Their five-case medians were 104.85 ns (default), 145.92 ns (off) and 167.52 ns (NG). We kept this screen separate from the [32-block repeat](calls-repeat.json). The archived PR #64 all-six statistic includes the JS loop.

## Development builds from PR #64

These December 29 runs predate the `arguments` and `Function.prototype.call` changes in [#73](https://github.com/rowanellis-113/quickjs-turbo/pull/73). Compare engines within each row. The two Macs ran JetStream-17, Linux ran ten cases and Wasmtime ran eleven.

| Host and report | Build | Mode | V8-v7 ↑ | Same-host control ↑ | NG version | NG score ↑ | Micro 56 ns/op ↓ | JetStream ms ↓ |
| --- | --- | --- | ---: | ---: | --- | ---: | ---: | ---: |
| [Linux x86-64](../pr64/linux-x86_64.md) | `9cabaf0b` | TJIT | 3,765.0 | TVM 2,337.0 | 0.19.0 | 1,147.0 | 17.35 | 80.79 (10) |
| [macOS ARM64](../pr64/macos-arm64.md) | `43e39488` | TJIT | 5,519.4 | TVM 3,054.5 | 0.18.0 | 1,615.2 | 12.82 | 57.00 (17) |
| [macOS x86-64](../pr64/macos-x86_64.md) | `ff5ddf55` | TJIT | 3,311.3 | TVM 2,076.8 | 0.18.0 | 1,023.4 | 26.14 | 92.65 (17) |
| [Wasmtime 48](../pr64/wasm32-wasi.md) | `03a91cc8` | TVM + WJIT | 1,051.0 | PORTABLE + WJIT 933.0 | 0.19.0 | 712.0 | 71.26 | 180.53 (11) |

Linux paired the TJIT build with earlier controls from `03a91cc8`. Both WASI configurations enabled WJIT, so their ratio measures the backend difference. The Linux and WASI NG executables match the archived SHA-256 hashes and both report `0.19.0`. The Mac reports identify NG `0.18.0` by commit `d7215b0a`.

The older [eight-platform interpreter report](../turbo.4/BENCHMARK-turbo.4.md) and [100 npm packages](../turbo.4/realworld-npm100.md) cover `turbo.4`. Their Node.js comparisons, archive sizes and memory readings belong to those builds.

## Reproduce the measurements

Start in a fresh build directory. Set `REPO` to the repository path, `V8_DIR` to the V8-v7 corpus from the [benchmark runner](../../../tools/common/bench/README.md), `WASI_SDK` to WASI SDK 34 and `WASMTIME` to the Wasmtime 48.0.11 executable. Run on Linux with CPU 2 available. Save the script below as `run.py` next to the build directories.

```sh
mkdir src
git -C "$REPO" archive 519b40b5670ac7618e271c2d1d8ac7c211759b82 | tar -xC src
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
"""Run from the build root described in BENCHMARK-turbo.5.md with Python 3.10+."""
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
    "commit": "519b40b5670ac7618e271c2d1d8ac7c211759b82",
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
