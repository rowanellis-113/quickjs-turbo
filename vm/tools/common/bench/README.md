# Benchmark & Memory Harnesses (`vm/tools/common/bench/`)

## One-Command Benchmark Bootstrapper & Docker Environment (`bootstrap.py` & `docker/`)

The fastest way for external developers and auditors to reproduce Native and WebAssembly benchmarks is the unified bootstrapper [`bootstrap.py`](bootstrap.py) — usable either inside the pre-configured multi-arch container [`docker/Dockerfile`](docker/Dockerfile) (bundles GCC 13, CMake/Ninja, Node.js `v24.13.0` as npm100 oracle/WASI host, WASI SDK `34.0`, Wasmtime `v48.0.11`, QuickJS-NG latest `v0.19.0`, Bellard QuickJS latest `2026-06-04`, plus pre-bundled offline `V8-v7`, `JetStream 3.0`, and 100 npm corpora) or directly on any bare-metal Linux, macOS, or Windows host.

```sh
# Option A: Docker (pull from GHCR or build with: docker build -f vm/tools/common/bench/docker/Dockerfile -t quickjs-turbo-bench .)
IMAGE=ghcr.io/rowanellis-113/quickjs-turbo-bench

# 1. Quick Native 5-way comparison (~2 min: Turbo TJIT / Turbo TVM / Turbo PORTABLE / Bellard / NG v0.19.0)
docker run --rm --cpuset-cpus=2 -v "$PWD":/src -v qjs-bench-cache:/cache "$IMAGE" \
  --suite v8,micro56 --mode native

# 2. Full 4-suite 5-way benchmark (V8-v7 + micro56 + JetStream + 100 npm, Native + WASI, writes JSON + Markdown to ./bench-out)
docker run --rm --cpuset-cpus=2 -v "$PWD":/src -v qjs-bench-cache:/cache -v "$PWD/bench-out":/out "$IMAGE" \
  --suite all --mode all --blocks 2

# 3. Fast offline smoke test (--only <slugs>, --jetstream-cases Air) or interactive shell (--shell)
docker run --rm --network=none --cpuset-cpus=2 -v "$PWD":/src:ro -v qjs-bench-cache:/cache -v "$PWD/bench-out":/out "$IMAGE" \
  --suite v8,jetstream,npm100 --mode all --runs 1 --jetstream-cases Air --only acorn,marked --blocks 1

# Option B: Bare-metal host (Linux / macOS / Windows; auto-caches QuickJS-NG v0.19.0, Bellard 2026-06-04, V8-v7, JetStream, WASI SDK & Wasmtime)
python3 -B vm/tools/common/bench/bootstrap.py --suite v8,micro56 --mode native
python3 -B vm/tools/common/bench/bootstrap.py --suite all --mode all --blocks 2
# Track latest upstream git master for Bellard and/or QuickJS-NG:
python3 -B vm/tools/common/bench/bootstrap.py --suite v8,micro56 --mode native --bellard-ref master --ng-ref master
```

Key flags for `bootstrap.py`: `--suite {v8,micro56,nsh_jscall,jetstream,npm100,all}`, `--mode {native,wasm,all}`, `--peers turbo-tjit,turbo-tvm,portable,bellard,ng`, `--ng-ref REF`, `--bellard-ref REF`, `--blocks N`, `--runs N`, `--v8-dir DIR`, `--jetstream-dir DIR`, `--jetstream-cases Air,delta-blue`, `--only slug1,slug2`, `--verify-only`, `--no-download`, `--rebuild`, `--shell`. Node `--jitless` is excluded; `--node` is used solely as the npm100 differential correctness oracle and optional `node:wasi` host. Mount `-v qjs-bench-cache:/cache` in Docker (or reuse `build/bench-cache` locally) to keep compiled engines, corpora, and toolchains cached across runs. You can also open the repository directly via [`.devcontainer/devcontainer.json`](../../../../.devcontainer/devcontainer.json) in VS Code Dev Containers or GitHub Codespaces.

**Peer support by suite** (Native 5-way: `turbo-tjit`, `turbo-tvm`, `portable`, `bellard`, `ng`; Wasm32 4-way with default-ON WJIT: `turbo-tjit` [TVM+WJIT], `portable` [PORTABLE+WJIT], `bellard`, `ng`):

| Suite | Native peers | WebAssembly WASI peers | Notes |
|---|---|---|---|
| `v8` (V8-v7) | `turbo-tjit`, `turbo-tvm`, `portable`, `bellard`, `ng` | `turbo-tjit`, `portable`, `bellard`, `ng` | Native runs all 5 peers; WASI runs 4 peers with default-ON WJIT (`build_wasi_peers.py` exposes `std.loadScript` / `os.now` for Bellard WASI). |
| `jetstream` | `turbo-tjit`, `turbo-tvm`, `portable`, `ng` | `turbo-tjit`, `portable`, `bellard`, `ng` | Native `jetstream10.mjs` imports QuickJS-NG `qjs:std`/`qjs:os` (Bellard skipped automatically); WASI JetStream-11 runs all 4 WASI peers. |
| `micro56` | `turbo-tjit`, `turbo-tvm`, `portable`, `ng` | `turbo-tjit`, `portable`, `ng` | `tests/microbench.js` imports QuickJS-NG `qjs:std`/`qjs:os` (Bellard skipped automatically). |
| `nsh_jscall` | `turbo-tjit`, `turbo-tvm`, `portable`, `ng` | `turbo-tjit`, `portable`, `ng` | C-to-JS reactive root `JS_Call` microbenchmark (`nsh_root_jscall_microbench.c`) linked against each peer's static `libqjs`. |
| `npm100` | `turbo-tjit`, `turbo-tvm`, `portable`, `bellard`, `ng` | `turbo-tjit`, `portable`, `bellard`, `ng` | Standalone ESM bundles with `shim.mjs`; all 5 Native / 4 WASI peers supported. |

## Unified Cross-Platform Entrypoint (`run_bench.py`)

`run_bench.py` provides one CLI across Linux, Android, Windows, macOS, and WebAssembly:

- **WebAssembly** (perf + binary size + linear memory pages + Wasmtime RSS):

```sh
python3 -B tools/common/bench/run_bench.py --target wasm \
  --wasi-sdk "$WASI_SDK" --binaryen "$BINARYEN/bin" --wasmtime "$WASMTIME" \
  --v8-dir /path/to/v8 --jetstream-dir /path/to/prepared-jet \
  --build-dir /tmp/wasm-bench --out /tmp/wasm.json
```

- **Windows / macOS / Linux native** (V8-v7 + `micro56` + compile-memory + OS Peak RSS / Working Set):

```sh
python3 -B tools/common/bench/run_bench.py \
  --engine turbo=/path/to/qjs --engine ng=/path/to/qjs-ng \
  --v8-dir /path/to/v8 --suites v8,micro56 --runs 3 --out /tmp/native.json
```

- **Matched WASI Peer Builder (`vm/tools/wasm/build_wasi_peers.py`)**: builds matched `wasi-sdk` `-O3 -DNDEBUG` (`2 MiB` stack) binaries for `WASM32_TURBO` TVM+WJIT (`turbo-tjit`), `PORTABLE`+WJIT (`portable`), QuickJS-NG latest (`--ng-src`, or repo root `-DQJS_ENABLE_TURBO=OFF` fallback), and Bellard QuickJS latest (`--bellard-src`):

```sh
python3 -B vm/tools/wasm/build_wasi_peers.py \
  --wasi-sdk "$WASI_SDK" --ng-src /path/to/quickjs-ng-v0.19.0 \
  --bellard-src /path/to/quickjs-2026-06-04 \
  --out-dir build/wasi-peers/bin
```

- **Real-World npm 100-Library Suite** (Native 5-way: `Turbo TJIT`, `Turbo TVM`, `Turbo PORTABLE`, `Bellard QuickJS`, `QuickJS-NG latest`; WebAssembly WASI 4-way with default-ON WJIT: `WASM Turbo TVM+WJIT`, `WASM PORTABLE+WJIT`, `WASI Bellard`, `WASI QuickJS-NG`; Node.js is used only as the correctness oracle / WASI host):

```sh
python3 -B vm/tools/common/bench/run_bench.py --target realworld-npm100 \
  --work-dir build/realworld-npm100 --node "$(which node)" \
  --engine turbo-tjit=/path/to/qjs-turbo-tjit --engine turbo-tvm=/path/to/qjs-turbo-tvm \
  --engine portable=/path/to/qjs-portable \
  --engine bellard=/path/to/qjs-bellard --engine ng=/path/to/qjs-ng \
  --engine wasm-turbo-tjit=/path/to/qjs-wasm-turbo-tjit.wasm \
  --engine wasm-portable=/path/to/qjs-wasm-portable.wasm \
  --engine wasm-bellard=/path/to/qjs-wasm-bellard.wasm --engine wasm-ng=/path/to/qjs-wasm-ng.wasm \
  --wasmtime "$WASMTIME" --runtimes wasmtime,node --cpu 2 --blocks 2 \
  --out build/realworld-npm100/results.json --out-md build/realworld-npm100/REPORT.md
```

See [realworld-npm100/README.md](realworld-npm100/README.md) for bundle installation (`build_bundles.mjs --install`), `--verify-only`, and upstream unit test suites (`run_upstream_tests.py`).

- Full Linux / Android alternating multi-peer cohorts remain available directly via `linux-build-peers.py`, `linux-peers.py`, and `linux-compiler-memory.py` below.
- Full macOS 5-way alternating release cohorts (V8-v7 + `micro56` + all 17 JetStream workloads including Bellard + optional 4-way `nsh_jscall` with Darwin `/usr/bin/time -l` peak RSS) are implemented in [`macos_cohort.py`](macos_cohort.py) and invoked via the per-architecture `bench_macos.py` runners under `vm/tools/*/macos/`.

## JetStream 3.0: Ten Application Workloads in QuickJS Shells

- Source: <https://github.com/WebKit/JetStream>
- Pinned branch snapshot: `06785cf861ac44855f168cbbe829278c2802e6de`
- `jetstream10.json` fixes the selection, original file hashes, and rationale. The workload sources are not copied into the engine repository or rewritten.

The subset covers `Air`, `DeltaBlue`, `Babylon`, `CDJS`, `FlightPlanner`, `OfflineAssembler`, `PDF.js`, `Octane TypeScript`, `RSA Crypto`, and `Richards`. `Basic` was replaced solely because its RegExp legacy statics are unavailable in all ten reference images. Preserve that compatibility failure separately; never replace a workload based on its performance result.

Fetch the corpus outside the product source tree. This Windows cohort pins CRLF text checkout bytes; compressed `.z` data stays binary. Reproduce those bytes explicitly so the same manifest also works on another host:

```sh
git -c core.autocrlf=true clone --filter=blob:none --sparse --branch JetStream3.0 https://github.com/WebKit/JetStream.git /path/to/JetStream
git -C /path/to/JetStream config core.autocrlf true
git -C /path/to/JetStream fetch --depth 1 origin 06785cf861ac44855f168cbbe829278c2802e6de
git -C /path/to/JetStream checkout --detach 06785cf861ac44855f168cbbe829278c2802e6de
git -C /path/to/JetStream sparse-checkout set ARES-6 cdjs Octane RexBench
```

Python 3 uses only its standard library. Supply an image manifest:

```json
{"images":[{"name":"native-b2","toolchain":"default","path":"/path/to/qjs.exe",
  "sha256":"<actual SHA256>","environment":{"QJS_EXPERIMENT_ALLOCATOR":"256"}}]}
```

Add original and previous images with an empty environment. Inherited `QJS_*` controls are removed, then only each declared image environment is applied. For shells that need DLLs outside their executable directory, add an explicit `"runtime_paths": ["C:/path/to/toolchain/bin"]` to that image. These must be existing absolute directories; no developer-machine paths are injected. `"required_modules": ["libwinpthread-1.dll"]` optionally asserts required loaded DLLs. CRT names are toolchain-specific; do not assume MSVCRT for a UCRT build. The extra runner also requires `"engine": "quickjs-ng"` (or the documented reference engine name) in each image. These runners use Windows process APIs.

```sh
python -B tools/common/bench/jetstream10.py prepare --corpus /path/to/JetStream --output /path/to/results
python -B tools/common/bench/jetstream10.py quick --corpus /path/to/JetStream --output /path/to/results --images /path/to/images.json
python -B tools/common/bench/jetstream10.py stable --corpus /path/to/JetStream --output /path/to/results --images /path/to/images.json --rounds 2
```

Use `--cases` and `--only-images` for explicitly recorded focused cohorts. Quick measures one whole original `runIteration`. Stable reports one cold iteration, then two timed iterations after that warmup; process samples are repeated in reversed order. Workload sizes and internal loop counts remain unchanged. Loading, cold execution, and warm execution are separate metrics. On Windows all timed child processes use logical CPU 2, one at a time. Images, source inputs, adapters, commands, environment, raw logs, and every sample are recorded. Corpus or executable hash mismatches stop the run.

The shell adapter only supplies file loading, timing, preloaded strings, and the upstream deterministic random generator. It calls original `init`, `prepareForNextIteration`, `runIteration`, and `validate` methods. Native assertions remain enabled. Babylon additionally checks AST structure outside timing. TypeScript here is the historical Octane compiler/typecheck/emit workload, distinct from the modern TypeScript 5.9.3 `transpileModule` library benchmark.

These are custom subset timings, not official JetStream scores. The browser driver's startup/worst-case aggregation and full default iteration counts are not reproduced. Do not compare these numbers to browserbench.org scores or interpret them as full Capsid throughput. Keep exceptionally long tasks separate rather than hiding their sample count or inflating an aggregate.

## Additional Eight Workloads (2026-11-05)

`jetstream-extra8.json` pins eight additional cases at the same corpus revision: `json-parse-inspector`, `json-stringify-inspector`, `acorn-wtb`, `prettier-wtb`, `async-fs`, `lazy-collections`, `js-tokens`, `bigint-noble-ed25519`. Extend the existing sparse checkout with:

```sh
git -C /path/to/JetStream sparse-checkout add SeaMonster bigint generators web-tooling-benchmark
```

The original source bodies, internal work sizes, prepare/reset ordering, and native assertions are unchanged. Text checkout bytes are pinned as before; compressed inputs are decompressed losslessly before measurement. The WTB preload includes its upstream unused source-map Wasm bytes, but neither Acorn nor Prettier executes WebAssembly. Noble uses the same upstream JavaScript WebCrypto implementation in every engine, including Node.

The Windows-only extra runner accepts QuickJS-NG, Bellard QuickJS, and JSC image records with `name`, `engine`, `path`, `sha256`, `arguments`, `environment`, `modules_and_symbols`, and (for native products) `toolchain` fields. Supported engine names: `quickjs-ng`, `quickjs-bellard`, and `jsc` (Node `--jitless` is excluded).

```sh
python -B tools/common/bench/jetstream-extra.py compatibility --corpus /path/to/JetStream --output /path/to/extra-results --images /path/to/images.json
python -B tools/common/bench/jetstream-extra.py bench --corpus /path/to/JetStream --output /path/to/extra-results --images /path/to/images.json --proof /path/to/compatibility-.../RESULTS.json --iterations 12
```

Compatibility runs one whole iteration and validates every selected image. Bench requires the successful matching compatibility report: identical cases, images, host scripts, and input hashes. It runs two exactly reversed blocks; each child gets one cold iteration, one further warmup, then the requested number of measured full iterations. Selection is fixed before seeing times. All roles of the same engine use the same per-case host path and identical host bytes within a cohort, with a common working directory. This also fixes the script filename metadata and `scriptArgs` rather than varying them by role. The first 2026-11-05 extra-eight baseline used per-role host paths; retain it as historical evidence and establish a new cohort after this harness change. The parent observes the actual PID, loaded modules/hashes, and CPU 2 affinity at READY/GO. Standard input is used only outside measured intervals. Timed execution must not overlap builds or the product-only disk cleanup.

Primary time is mean `runIteration` body time, excluding prepare/reset; the complete warm cycle including prepare and awaits is recorded separately. Load time includes host file loading, compilation, and evaluation; init and cold time are separate. No official JetStream score or population tail-latency claim is made from this small cohort. Do not merge it with old-path timings. Windows peak working set and private usage are observed after measured work, before supplemental validation; they include startup/load/cold/warmup costs and are not interchangeable with the engine's allocator/live-heap counters.

After timing: JSON round trips and two independent 32-bit UTF-16 fingerprints, Acorn token/AST counts, Prettier output lengths/fingerprints, and native generator/filesystem checks are compared across engines. Noble's unchanged bundle is re-evaluated outside timing to expose its module API, then Ed25519 RFC 8032 section 7.1 TEST 1 and rejection of a modified message are checked (<https://www.rfc-editor.org/rfc/rfc8032.html#section-7.1>). These are bounded checks, not exhaustive correctness qualification. All incompatibilities and failed attempts remain in the output directory.

## Linux Native and Explicit Cross-Target Runners

`linux-selected.py` uses the retained external `JetStream17` and original `V8-v7` harnesses. The engine source is not a corpus bundle. Copy the qualified `comparisons/jetstream17`, `comparisons/bench-v8` harness directories, and the pinned JetStream Git checkout to the test host without changing their recorded bytes. The loader verifies each declared corpus hash before running the original body.

Use a JSON array of engines with existing absolute binary paths:

```json
[{"name":"arm-native","binary":"/absolute/sdk/bin/qjs",
  "sha256":"<actual SHA256>","guest_machine":183,
  "arguments":["--stack-size","2048k"],
  "env":{"QJS_EXPERIMENT_ALLOCATOR":"256"}}]
```

On a real Linux 64-bit target host, omit `runner`. To execute that same ELF on a cross-target 64-bit Linux host, add an explicit argv list:

```json
"runner":["/usr/bin/qemu-target","-cpu","cortex-a53","-L","/usr/target-linux-gnu"]
```

The target ELF and runner are hashed separately. The READY/GO observer verifies the actual process image, CPU, and PID role. Kernel ASLR and host platform are recorded. An explicit engine hash mismatch fails before execution.

First validate all 17 original JetStream bodies across the selected images:

```sh
python3 -B tools/common/bench/linux-selected.py jetstream compatibility \
  --harness /absolute/comparisons/jetstream17 --corpus /absolute/JetStream \
  --engines /absolute/engines.json --output /absolute/results/compatibility
```

Original supplemental fingerprints, AST/token counts, JSON, generator, and crypto checks must match. The historically excluded `OfflineAssembler` remains excluded. The selection is independent of timing results; `--cases` is an explicit subset.

Quick timing uses one block before spending time on a reversed pair:

```sh
python3 -B tools/common/bench/linux-selected.py jetstream bench \
  --harness /absolute/comparisons/jetstream17 --corpus /absolute/JetStream \
  --engines /absolute/engines.json --proof /absolute/results/compatibility/RESULT.json \
  --output /absolute/results/quick --iterations 1 --blocks 1
python3 -B tools/common/bench/linux-selected.py v8 bench \
  --harness /absolute/comparisons/bench-v8 --engines /absolute/engines.json \
  --output /absolute/results/v8-quick --blocks 1
```

V8-v7 retains its original eight-case calibration, assertions, and aggregate score. For stable native measurement, use `--blocks 2` (the unchanged default), which reverses case/engine order exactly. JetStream `--iterations` controls complete original iterations; it never shrinks the workload. V8 ignores that option and keeps its own calibration. Fresh result directories retain all modes/attempts.

Default affinity is CPU 2. `--cpu` explicitly selects another allowed CPU when a target's cpuset or small board lacks CPU 2; use the same CPU throughout a cohort. `--timeout` bounds each process. Failure returns nonzero and kills the owned process group, including GNU time and the emulator, to avoid orphaned workloads.

Emulated elapsed times/scores include QEMU/TCG. Memory fields are explicitly `host_emulator_*` and include emulator state; they are not guest-only engine RSS. Do not use those rows as physical target speed, memory, or PMU results. Native and emulated processes can validate equal outputs, but their times cannot establish cross-ISA hardware parity. Keep the quick filter and stable results separate. Ctrl-C also reaps the owned benchmark process group before interruption exits. Repeat uncertain/noisy native cohorts; two reversed blocks alone do not establish statistical significance.

## Linux 64-bit Default Peer Benchmark Suite (5-Way QuickJS Comparison + Optional PrimJS / Hermes)

Strictly scoped to 64-bit Linux hosts (ELF `e_machine` 62 and 183). Node `--jitless` is excluded. `linux-selected.py` and `linux-peers.py` accept `"engine"` values `"quickjs-ng"` (default), `"bellard"`, `"primjs"`, or `"hermes"`.

`linux-peers.py` provides the unified Linux peer runner across V8-v7 (4 alternating blocks), `micro56` (6 alternating blocks), and retained `JetStream-17` (2 alternating blocks) with SHA-256 verification, single-CPU affinity via `taskset`, and kernel peak RSS via GNU `/usr/bin/time -f %M`.

```sh
# Generate 5-way engines.json (Turbo TJIT, Turbo TVM, Turbo PORTABLE, Bellard latest, QuickJS-NG latest):
python3 -B tools/common/bench/linux-build-peers.py --output /var/tmp/qjs-peers \
  --qjs-tjit /path/to/qjs-turbo-tjit --qjs-tvm /path/to/qjs-turbo-tvm \
  --qjs-portable /path/to/qjs-portable --qjs-bellard /path/to/qjs-bellard \
  --qjs-ng /path/to/qjs-ng --skip-primjs --skip-hermes

# Run full Linux multi-engine peer cohort:
python3 -B tools/common/bench/linux-peers.py all --corpus /path/to/corpus --engines /var/tmp/qjs-peers/engines.json --output /var/tmp/qjs-peer-results --cpu 1

# Or run individual suites ("v8", "micro", "jetstream"):
python3 -B tools/common/bench/linux-peers.py jetstream --jet-phase compatibility --corpus /path/to/corpus --engines /var/tmp/qjs-peers/engines.json --output /var/tmp/qjs-peer-compat --cpu 1
```

Notes on peer engine execution and compatibility:

- Bellard QuickJS runs with `"engine": "bellard"` (`os.now()` in ms); QuickJS-Turbo (`turbo-tjit`, `turbo-tvm`, `portable`) and QuickJS-NG run with `"engine": "quickjs-ng"` (`os.now() / 1000`).
- On Linux ELF machine 183 hosts, `--android-cohort` builds a static Bionic API 29+ Android native ASM VM benchmark binary (`qjs-android-static-bionic`) via Android NDK (pass `--android-portable` to also include an Android `PORTABLE` static Bionic baseline):

```sh
python3 -B tools/common/bench/linux-build-peers.py --output /var/tmp/qjs-android-bench --android-cohort --android-ndk "$ANDROID_NDK_HOME" --qjs-tjit /path/to/linux/qjs-tjit --skip-primjs --skip-hermes
python3 -B tools/common/bench/linux-peers.py all --corpus /path/to/corpus --engines /var/tmp/qjs-android-bench/engines.json --output /var/tmp/qjs-android-results --cpu 1
```

- PrimJS uses its native `load`/`read`/`__date_clock` helpers; ELF machine 183 builds enable the pre-generated template interpreter snapshot and tracing GC.
- Hermes runs with `-O` on statically assembled workload bundles using raw UTF-8 text preloads (preserving CRLF bytes). Unsupported ES features (such as async generators in `async-fs` and `lazy-collections`) are recorded transparently in `summary.json` alongside both full-17 and common-passed geometric means.

## Whole-Bundle Compiler Memory Benchmark

`linux-compiler-memory.py` measures post-compile heap (`memory_allocated`/`used` via `qjs -d`), `RssAnon`, `VmHWM`, and compile time across `acorn.bundle.js`, `prettier.bundle.js`, and `typescript-compiler.js` in 4 alternating blocks on a single pinned CPU:

```sh
python3 -B tools/common/bench/linux-compiler-memory.py \
  --turbo /path/to/turbo/qjs --turbo-version v0.17.0-turbo.9 \
  --bellard /path/to/quickjs-2026-06-04/qjs --bellard-version 2026-06-04 \
  --ng /path/to/quickjs-ng-0.17.0/qjs --ng-version 0.17.0 \
  --corpus /path/to/prepared-jet \
  --output vm/docs/benchmarks/turbo.9/compiler-memory-bundles.json --cpu 2 --blocks 4
```

`vm/ci/check_release_peers.py` verifies the published compiler-memory receipt against `perf-site/data/benchmarks.json`, `README.md`, the release benchmark report, and `PRODUCT-BASELINE.md`.

## C-to-JS Reactive Root `JS_Call` Microbenchmark (`nsh_root_jscall_microbench.c`)

`nsh_root_jscall_microbench.c` is a `quickjs.h` drop-in C microbenchmark reproducing fine-grained reactive JSX host workloads (high-frequency one-shot `JS_Call` into straightline component mounts, reactive signal thunks, and JS prop getters) alongside a non-poisoning JS-to-JS loop guard (`0c`). It is wired into both `bootstrap.py` / `run_bench.py` (`--suite nsh_jscall`) and CMake (`qjs-bench-nsh-jscall` / `interpreter-bench-nsh-jscall-smoke` when `QJS_FRAME_BUILD_TESTS=ON`):

```sh
# Via bootstrap.py (builds and compares turbo / portable / ng in Native or WASI):
python3 -B vm/tools/common/bench/bootstrap.py --suite nsh_jscall --mode native --runs 3

# Or standalone against a QuickJS-Turbo static SDK ($SDK):
cc -std=c11 -O3 -Wall -Wextra vm/tools/common/bench/nsh_root_jscall_microbench.c \
  -I"$SDK/include" "$SDK/lib/libqjs.a" -lm -ldl -lpthread -o /tmp/nsh_root_jscall_microbench

taskset -c 2 /tmp/nsh_root_jscall_microbench
QJS_DISABLE_STRAIGHTLINE_FILTER=1 taskset -c 2 /tmp/nsh_root_jscall_microbench
QJS_DISABLE_MIN_CALL_FRAME=1 taskset -c 2 /tmp/nsh_root_jscall_microbench
```
