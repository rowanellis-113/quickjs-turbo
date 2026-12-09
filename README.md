<div align="center">

# ⚡ QuickJS-Turbo

**`V8 --jitless` speed in a QuickJS-sized binary.**<br>
<sub>Focused on performance &amp; developer experience; ECMAScript standards &amp; compatibility track upstream QuickJS-NG directly.</sub>

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Stability](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/stability.yml?branch=main&label=stability)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/stability.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.10)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [Quick Start](#quick-start) · [Reproduce Benchmarks](#reproduce-benchmarks) · [Docs](docs/docs/quickjs-turbo.md) · [SDKs (`v0.17.0-turbo.10`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.10)

</div>

---

> [!TIP]
> Need an AI/untrusted JS sandbox? **[Capsid](https://github.com/rowanellis-113/capsid)** — OS-isolated, 8.5 ms cold, 730 workers / 2 GiB.

## Benchmarks

Same-host release comparison against `Node --jitless`, Bellard QuickJS, and stock QuickJS-NG.

<a href="https://rowanellis-113.github.io/quickjs-turbo/#platforms">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-native-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-native-light.svg" />
    <img alt="QuickJS-Turbo v0.17.0-turbo.10 Linux x86-64 Benchmarks" src="vm/docs/architecture/common/assets/bench-native-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Full benchmark numbers (Linux x86-64, all 8 platforms &amp; whole-bundle compile memory)</summary>

**Linux x86-64 (v0.17.0-turbo.10 · `80f3ca32`, Ryzen 3 3300X, GCC 13.3)**

| Engine | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.10) | 2,374.4 | 35.99 | 128.66 | 172.0 |
| `Node v24.13.0 --jitless` | 2,341.4 | 38.51 | 117.03 | 463.8 |
| Bellard QuickJS 2026-06-04 | 1,440.1 | 55.72 | 190.60 | 146.0 |
| QuickJS-NG 0.17.0 | 1,176.0 | 62.75 | 220.62 | 154.6 |

**x86-64 — AMD Ryzen 3 3300X (CPU 2)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 (GCC 13.3) | 2,374.4 | 35.99 | 128.66 | 172.0 | 101.4% |
| Windows x64 MinGW (GCC 13.1) | 2,300.8 | 37.32 | 129.77 | 204.7 | 96.3% |
| Windows x64 MSVC (19.50 `/MT`) | 2,208.7 | 38.72 | 137.31 | 204.5 | 93.4% |

**ARM64 — AWS Graviton2 (CPU 1)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Peer |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 (GCC 13.4) | 1,352.2 | 57.52 | 205.29 | 173.0 | 98.3% Node |
| Android arm64-v8a\* (Bionic) | 1,301.5 | 58.72 | 226.74 | 173.1 | 1.84× NG |

**macOS x86-64 — Intel Core i5-7360U (MacBookPro14,1, affinity-pinned)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS x86-64 (Clang 15.0) | 2,035.9 | 43.58 | 153.20 | 186.4 | 92.6% |

**macOS ARM64 — Apple M1 (iMac21,2, P-core locked)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 (Clang 14.0) | 3,439.9 | 21.60 | 79.91 | 178.9 | 108.2% |

<sub>\* `dev 80f3ca32` static Bionic on Graviton2 (16 KiB `PT_LOAD`, Hybrid GC RSS fix integrated) · WebAssembly (`wasm32`) numbers are in the WebAssembly section below.</sub>

**Whole-bundle compile heap (Linux x86-64, post-`std.gc()`)**

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bel |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | **0.73 MiB** | 1.35 MiB | 1.47 MiB | **−45.8% / −50.4%** |
| `prettier.bundle.js` | **2.45 MiB** | 4.82 MiB | 5.28 MiB | **−49.2% / −53.6%** |
| `typescript-compiler.js` | **2.60 MiB** | 5.66 MiB | 5.97 MiB | **−54.0% / −56.4%** |

</details>

[Full turbo.10 report & hashes](vm/docs/benchmarks/turbo.10/BENCHMARK-turbo.10.md) · [Audit & CI summary](vm/docs/benchmarks/turbo.10/AUDIT-SUMMARY-turbo.10.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## WebAssembly · `WASM32_TURBO`

Run QuickJS inside Wasmtime, Node WASI, or browser sandboxes with a dedicated WebAssembly interpreter — fast out of the box with zero runtime flags.

<a href="https://rowanellis-113.github.io/quickjs-turbo/#wasm">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-wasm-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-wasm-light.svg" />
    <img alt="QuickJS-Turbo WASM32_TURBO WebAssembly Benchmarks" src="vm/docs/architecture/common/assets/bench-wasm-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Full WebAssembly numbers &amp; WASI build commands</summary>

**AMD Ryzen 3 3300X (`80f3ca32`) · Node v24 / Wasmtime 48 · Size: `-Oz`+gz · Linear peak: V8 / JSON**

| Engine | V8-v7 ↑ | JS-11 ms ↓ | Size KiB ↓ | Linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,322.0 / 1,073.4** | **160.70 / 177.14** | **505.9** | **94.25 / 69.69** |
| PORTABLE | 1,197.3 / 923.6 | 169.91 / 194.04 | 491.2 | 94.00 / 69.44 |
| Bellard 260604 | 926.8 / 790.5 | 215.92 / 244.27 | 317.7\* | 126.88 / 66.88 |
| QuickJS-NG 0.17 | 911.4 / 753.8 | 229.99 / 259.83 | 381.8 | 94.81 / 80.00 |

```sh
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel
# Disable tail-call hot core: -DQJS_WASM_TAILCALL=OFF (CMake) or -DQJS_WASM_TAILCALL=0 (C macro)
```

</details>

[Architecture & build](vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI report & hashes](vm/docs/benchmarks/turbo.10/wasm32-wasi.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

## Real-World JS · 100 npm Packages

Beyond synthetic benchmarks, we run **100 popular pure-JS/TS npm libraries** (parsers, routers, schemas, Markdown, crypto, state, compression) and verify every output bit-for-bit against Node.js. Here is how QuickJS-Turbo performs natively on Linux:

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages (Native)" src="vm/docs/architecture/common/assets/bench-realworld-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Native 12-category breakdown (Turbo / PORTABLE / Bellard / NG) &amp; 9 upstream suites (55,133 PASS)</summary>

**Native (Linux x86-64, GCC 13.3, CPU 2) · 100 pure JS/TS npm libraries · 100/100 digest match vs Node oracle · `15.7 MiB` median peak RSS (parity across all 4 engines)**

| Category | N | Turbo ms ↓ | PORTABLE ms ↓ | Bellard ms ↓ | NG ms ↓ | Turbo vs NG ↑ | Turbo vs Bel ↑ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **48.0** | 47.0 | 69.1 | 90.4 | **1.89×** | **1.44×** |
| Crypto & IDs | 9 | **31.1** | 39.0 | 39.5 | 47.8 | **1.54×** | **1.27×** |
| Web & Routing | 8 | **22.4** | 21.7 | 27.9 | 32.5 | **1.45×** | **1.25×** |
| Binary & Compression | 7 | **34.9** | 40.5 | 39.8 | 50.5 | **1.45×** | **1.14×** |
| Utilities & Algorithms | 8 | **32.2** | 33.6 | 35.6 | 44.7 | **1.39×** | **1.11×** |
| Schema & Validation | 9 | **11.4** | 11.1 | 12.9 | 15.6 | **1.36×** | **1.13×** |
| Markdown & Templates | 7 | **32.6** | 32.1 | 38.4 | 43.4 | **1.33×** | **1.18×** |
| Math & Geometry | 8 | **27.2** | 29.8 | 30.5 | 36.0 | **1.32×** | **1.12×** |
| Parsers & AST | 10 | **92.5** | 97.8 | 104.8 | 122.0 | **1.32×** | **1.13×** |
| Data Formats | 10 | **62.8** | 62.3 | 70.4 | 82.0 | **1.31×** | **1.12×** |
| Date & Time | 6 | **14.7** | 13.7 | 16.2 | 18.6 | **1.26×** | **1.10×** |
| State & Reactivity | 9 | **22.7** | 19.4 | 27.6 | 26.1 | **1.15×** | **1.02×** |
| **Native 100-Lib Geomean** | **100** | **32.1** | 32.8 | 38.1\* | 44.6 | **1.39× (96/100)** | **1.17× (84/99\*)** |

<sub>\* Bellard QuickJS 260604 completes 99/100 packages (`p-queue` fails with `ReferenceError: 'DOMException' is not defined`).</sub>

Unmodified Tier-1 upstream test suites: **9/9 PASS** (`55,133` assertions across `big.js`, `bignumber.js`, `decimal.js`, `smol-toml`, `ms`, `p-limit`, `path-to-regexp`, `clsx`, `dequal`).

</details>

<br />

The exact same 100 npm workloads, compiled to WebAssembly (`WASI`) and run on both Wasmtime and Node.js:

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-wasm-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-wasm-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages (WebAssembly WASM32_TURBO)" src="vm/docs/architecture/common/assets/bench-realworld-wasm-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>WebAssembly 12-category breakdown (Wasmtime 48 &amp; Node v24 WASI · Turbo / PORTABLE / Bellard / NG)</summary>

**WebAssembly (`wasi-sdk-34 -O3`, CPU 2, `TZ=UTC`) · 100/100 digest match vs Node oracle · `22.2 MiB` median WT48 peak RSS**

| Category | N | WT48 Turbo / PORT / Bel / NG (ms ↓) | WT48 vs NG ↑ | Node v24 Turbo / PORT / Bel / NG (ms ↓) | Node vs NG ↑ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **85.7** / 92.1 / 118.7 / 147.2 | **1.72×** | **108.1** / 140.7 / 147.7 / 168.4 | **1.56×** |
| Web & Routing | 8 | **39.7** / 42.1 / 52.6 / 56.3 | **1.42×** | **93.2** / 97.6 / 90.4 / 105.7 | **1.13×** |
| Markdown & Templates | 7 | **51.5** / 55.5 / 66.1 / 72.0 | **1.40×** | **97.5** / 134.3 / 123.8 / 134.3 | **1.38×** |
| Data Formats | 10 | **101.0** / 112.6 / 124.0 / 134.8 | **1.33×** | **132.0** / 167.2 / 156.0 / 174.7 | **1.32×** |
| Date & Time | 6 | **21.1** / 22.9 / 23.8 / 27.8 | **1.31×** | **55.2** / 71.9 / 68.8 / 72.9 | **1.32×** |
| Crypto & IDs | 9 | **62.3** / 73.6 / 80.4 / 80.7 | **1.30×** | **100.1** / 120.3 / 122.8 / 129.9 | **1.30×** |
| State & Reactivity | 9 | **32.5** / 34.0 / 47.6 / 41.6 | **1.28×** | **84.3** / 88.0 / 96.0 / 94.8 | **1.12×** |
| Schema & Validation | 9 | **19.8** / 20.9 / 23.7 / 25.2 | **1.27×** | **45.8** / 66.2 / 46.4 / 64.2 | **1.40×** |
| Parsers & AST | 10 | **149.8** / 171.7 / 188.2 / 189.1 | **1.26×** | **160.0** / 184.0 / 177.8 / 186.7 | **1.17×** |
| Math & Geometry | 8 | **48.0** / 57.6 / 60.5 / 59.6 | **1.24×** | **70.3** / 97.8 / 91.3 / 97.8 | **1.39×** |
| Utilities & Algorithms | 8 | **59.4** / 64.5 / 70.7 / 73.3 | **1.23×** | **81.2** / 115.6 / 105.3 / 114.9 | **1.42×** |
| Binary & Compression | 7 | **68.2** / 82.1 / 85.0 / 82.9 | **1.22×** | **83.9** / 130.0 / 109.1 / 121.4 | **1.45×** |
| **WASM 100-Lib Geomean** | **100** | **54.7** / 60.7 / 69.9\* / 72.7 | **1.33× (97/100)** | **90.1** / 114.8 / 108.3\* / 118.9 | **1.32× (89/100)** |

<sub>\* Bellard QuickJS 260604 completes 99/100 packages (`p-queue` fails with `ReferenceError: 'DOMException' is not defined`). `WASM32_TURBO` beats `PORTABLE` by `1.11×` (`90/100`) on Wasmtime 48 and `1.27×` (`84/100`) on Node v24 WASI, and beats `Bellard` by `1.26×` (`97/99`) / `1.20×` (`77/99`).</sub>

</details>

[Full 100-library report](vm/docs/benchmarks/turbo.10/realworld-npm100.md) · [Benchmark harness](vm/tools/common/bench/realworld-npm100/README.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive explorer ↗](https://rowanellis-113.github.io/quickjs-turbo/#realworld)

## Highlights

QuickJS-Turbo focuses on **performance and developer experience** — ECMAScript standards and language compatibility track upstream [QuickJS-NG](https://github.com/quickjs-ng/quickjs) directly.

- **Zero JIT, `0 RWX`** — AOT native assembly VMs with DWARF CFI, Win64 SEH, and CET-IBT.
- **Lean Memory** — Shared source slabs and hybrid GC keep memory ~3× below Node.
- **Developer Experience** — 100% `quickjs.h` drop-in, Chrome DevTools / CDP inspector, and prebuilt SDKs across 8 targets.
- **Low-Coupling Upstream Sync** — All Turbo code stays isolated in `vm/` over byte-identical QuickJS-NG root files, keeping upstream rebases fast and low-cost.

## Platforms

| Target | Arch | Backend | Toolchains |
| --- | --- | --- | --- |
| Linux | `x86-64` | `LINUX_X86_64` | GCC 13+ |
| Linux | `ARM64` | `LINUX_AARCH64` | GCC 13+ |
| Android | `arm64-v8a` | `ANDROID_ARM64` | NDK r26+ (CI: r29, Clang) |
| Windows | `x64` | `WIN_X86_64` | MSVC (`/MD`, `/MT`), MinGW |
| macOS | `x86-64` | `MACOS_X86_64` | Apple Clang |
| macOS | `ARM64` | `MACOS_ARM64` | Apple Clang |
| WebAssembly | `wasm32` | `WASM32_TURBO` | WASI SDK, Emscripten |
| Other / Fallback | Any | `PORTABLE` | Auto-fallback (other ABIs, shared, TSan/MSan, GC stress) |

> **Sanitizers & Hybrid GC**: Native ASM VMs support ASan/UBSan + `QJS_ASAN_POISON_ARENA=ON` via `-DQJS_SANITIZE_NATIVE_VM=ON` (and `WASM32_TURBO` runs UBSan-trap directly under `AUTO`); default ASan/UBSan without that flag, plus TSan/MSan and `FORCE_GC_AT_MALLOC`, auto-route to `PORTABLE` (see [STABILITY-TESTING.md](vm/docs/architecture/common/STABILITY-TESTING.md)).

## Quick Start

### Run via Docker (Zero Setup · `linux/amd64` &amp; `linux/arm64`)

Mount your project directory to `/work` and run scripts directly with the native ASM VM (`QJS_DEBUGGER=ON` built in):

```sh
# Execute a local JS or ES module file from disk
docker run --rm -v "$PWD":/work ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -v "$PWD":/work ghcr.io/rowanellis-113/quickjs-turbo -m app.mjs -- arg1

# Read-only offline sandbox or interactive REPL
docker run --rm --network=none -v "$PWD":/work:ro ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -it -v "$PWD":/work ghcr.io/rowanellis-113/quickjs-turbo

# Built-in Chrome DevTools debugger (open chrome://inspect -> localhost:9229)
docker run --rm -p 9229:9229 -v "$PWD":/work \
  ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js
```

> **Tip**: On Linux hosts, pass `-u "$(id -u):$(id -g)"` if your script writes files back into `/work`. Use `--entrypoint /usr/local/bin/qjsc` to invoke the bytecode compiler.

### Prebuilt SDKs &amp; Build from Source

Download prebuilt SDKs (`libqjs`, `qjs`, `qjsc`) from **[v0.17.0-turbo.10 Release](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.10)**, or build from source (CMake `3.20+`, Ninja, Python `3.10+`; zero Python with `QJS_USE_PREGEN_ASM=ON`):

```sh
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO
cmake --build build/release --parallel
```

Embed via `add_subdirectory(vendor/quickjs-turbo/vm)` or `find_package(quickjs-turbo CONFIG REQUIRED)`:

```cmake
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

> **Native VM activation checklist**: `QJS_FRAME_BACKEND=AUTO` (default) falls back to `PORTABLE` C when `BUILD_SHARED_LIBS=ON`, when using a non-`Ninja` generator without `QJS_USE_PREGEN_ASM=ON` (Linux/macOS/Android), or when `NDEBUG` is absent (e.g., default `Debug` on macOS/Android). Call `QJS_GetTurboInfo(rt, &info)` at startup (or inspect `build/.../interpreter-backend.json`) to verify `backend_name` is the expected native backend.

<details>
<summary>Platform wrappers, static CRT (/MT), density API &amp; offline Pregen builds</summary>

```sh
# Full SDK wrappers
bash vm/tools/x86/linux/build/product-linux.sh build/linux out/sdk
bash vm/tools/arm64/build/product-linux-aarch64.sh build/arm64 out/sdk
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk
bash vm/tools/arm64/build/product-macos-arm64.sh build/macos-arm64 out/sdk

# Windows static CRT (/MT, KERNEL32.dll only)
cmake -S vm -B build/mt -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded

# Export Python-free offline assembly bundle
python3 vm/tools/common/export-pregen.py --source vm --build build/release --output pregen
cmake -S vm -B build/offline -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=pregen
```

```c
#include "quickjs.h"
#include "quickjs-turbo.h"

QJSTurboOptions opts;
QJS_TurboOptionsInit(&opts);
opts.own_bytecode_tail = QJS_TURBO_OFF;
opts.property_ic_warmup = 16;
QJS_SetTurboDefaults(&opts);
```

</details>

## Reproduce Benchmarks

Want to verify these results on your own machine? Run one command with Docker (all toolchains plus offline `V8-v7`, `JetStream`, and 100 npm corpora pre-installed), or run the built-in Python bootstrapper directly on Linux, macOS, or Windows:

```sh
# Docker — zero local setup (quick micro56 ~30s, or full V8-v7 + JetStream + 100 npm Native & WASI)
docker run --rm --cpuset-cpus=2 -v "$PWD":/src -v qjs-bench-cache:/cache \
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite micro56 --mode native

docker run --rm --cpuset-cpus=2 -v "$PWD":/src -v qjs-bench-cache:/cache -v "$PWD/bench-out":/out \
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite v8,micro56,jetstream,npm100 --mode all

# Native host — Linux / macOS / Windows (auto-caches corpora, WASI SDK & Wasmtime on demand)
python3 vm/tools/common/bench/bootstrap.py --suite v8,micro56 --mode native
python3 vm/tools/common/bench/bootstrap.py --suite all --mode all
```

<details>
<summary>Local container build, offline smoke test &amp; Dev Containers / GitHub Codespaces</summary>

```sh
# Build the benchmark container locally
docker build -f vm/tools/common/bench/docker/Dockerfile -t quickjs-turbo-bench .

# Fast 2-package offline smoke test (Native + WASI, zero network)
docker run --rm --network=none --cpuset-cpus=2 -v "$PWD":/src:ro -v qjs-bench-cache:/cache -v "$PWD/bench-out":/out \
  quickjs-turbo-bench --suite npm100 --mode all --only acorn,marked --blocks 1

# Interactive shell with all toolchains pre-configured
docker run --rm -it -v "$PWD":/src -v qjs-bench-cache:/cache quickjs-turbo-bench --shell
```

Also ships [`.devcontainer/devcontainer.json`](.devcontainer/devcontainer.json) for one-click **GitHub Codespaces** / VS Code **Reopen in Container**. Full CLI flags (`--fetch-bellard`, `--no-download`, `--verify-only`, `--with-node-jitless`) are documented in [vm/tools/common/bench/README.md](vm/tools/common/bench/README.md).

</details>

## Chrome DevTools Inspector

Enabled out of the box in the `ghcr.io/rowanellis-113/quickjs-turbo` Docker image (`docker run --rm -p 9229:9229 -v "$PWD":/work ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js`), and opt-in for source builds / prebuilt Release SDKs via `-DQJS_DEBUGGER=ON` (`qjs --inspect-brk app.js`, then attach Chrome DevTools; [CDP guide](vm/docs/architecture/common/CDP-DEBUGGING.md) · [WASI / `quickjs-wasi` CDP guide](vm/docs/architecture/wasm/WASM32-TURBO.md#chrome-devtools-protocol-cdp--quickjs-wasi-integration)).

| Target | Serverless `qjs-cdp-core` | Built-in `qjs-cdp` (`--inspect`) | Notes |
| --- | :---: | :---: | --- |
| **Linux / Windows / macOS** (`x86-64`, `ARM64`, `PORTABLE`) | ✅ | ✅ | CI-verified with real Chrome DevTools (`debugger.yml`); Windows `/MT` dynamically loads `ws2_32` |
| **Android NDK / iOS** (`ANDROID_ARM64`, Apple `ARM64`, `PORTABLE`) | ✅ | ✅ | Opt-in via `-DQJS_DEBUGGER=ON` (`build_android_ndk.py --debugger ON`) |
| **WebAssembly** (`WASM32_TURBO` / `PORTABLE`, WASI & Emscripten) | ✅ | ⚠️ Host-bridged\* | Includes `qjs-wasi-cdp` bridge; CI-verified on Wasmtime 48 + Node WASI (`debugger.yml`) |

<sub>\* WASI Preview 1 and browser sandboxes cannot open `listen()` TCP sockets inside the guest, so `qjs-cdp` compiles as a stub on `__wasi__` / `__EMSCRIPTEN__`. Embedders such as `quickjs-wasi`, Wasmtime hosts, or Web Worker + `SharedArrayBuffer` hosts bridge WebSocket messages directly into `quickjs-turbo::qjs-wasi-cdp` / `qjs-cdp-core` for full breakpoints, stepping, frame eval, and heap snapshots.</sub>

![Chrome DevTools Inspector](vm/docs/architecture/common/assets/cdp-inspector.webp)

## Documentation

| Category | Guides |
| --- | --- |
| **Getting Started** | [Release Guide](docs/docs/quickjs-turbo.md) · [Production & Security Guide](vm/docs/architecture/common/PRODUCTION.md) · [v0.17.0-turbo.10 Notes](vm/docs/releases/v0.17.0-turbo.10.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.md) · [Chrome DevTools / CDP](vm/docs/architecture/common/CDP-DEBUGGING.md) · [Upstream Manual](docs/docs/intro.md) |
| **Platform Backends** | [Linux x86-64](vm/docs/architecture/x86/linux/LINUX-PORT.md) · [Linux ARM64](vm/docs/architecture/arm64/LINUX-AARCH64-RELEASE.md) · [Windows x64](vm/docs/architecture/x86/win64/WIN-X86-64.md) · [Apple CMake (macOS / iOS)](vm/docs/architecture/common/APPLE-CMAKE.md) · [macOS ARM64](vm/docs/architecture/arm64/MACOS-ARM64-RELEASE.md) · [macOS x86-64](vm/docs/architecture/x86/macos/MACOS-X86-64.md) · [Android NDK](vm/docs/architecture/common/ANDROID-NDK.md) · [WebAssembly (`WASM32_TURBO`)](vm/docs/architecture/wasm/WASM32-TURBO.md) |
| **Architecture & Internals** | [Documentation Index](vm/docs/architecture/common/README.md) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.md) · [Hybrid GC & Memory](vm/docs/architecture/common/HYBRID-GC.md) · [ABI & Baseline JIT](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) · [Directory Layout](vm/docs/architecture/common/DIRECTORY-LAYOUT.md) |
| **Quality & Benchmarks** | [Benchmarks (`turbo.10`)](vm/docs/benchmarks/turbo.10/BENCHMARK-turbo.10.md) · [Audit Summary](vm/docs/benchmarks/turbo.10/AUDIT-SUMMARY-turbo.10.md) · [Product Baseline](vm/docs/architecture/common/PRODUCT-BASELINE.md) · [Optimization Fuzzing](vm/docs/architecture/common/OPTIMIZATION-TESTS.md) · [Formatting & Contracts](vm/docs/architecture/common/FORMAT.md) · [Engineering Policy](vm/AGENTS.md) |

---

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
