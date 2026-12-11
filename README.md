<div align="center">

# ⚡ QuickJS-Turbo

**`V8 --jitless` speed in a QuickJS-sized binary.**<br>
<sub>Focused on performance &amp; developer experience; ECMAScript standards &amp; compatibility track upstream QuickJS-NG directly.</sub>

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Stability](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/stability.yml?branch=main&label=stability)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/stability.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.12)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[How it works](#how-it-works) · [Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [Quick Start](#quick-start) · [Reproduce Benchmarks](#reproduce-benchmarks) · [Docs](docs/docs/quickjs-turbo.md) · [SDKs (`v0.17.0-turbo.12`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.12)

</div>

---

## How it works

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/how-it-works-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/how-it-works-light.svg" />
  <img alt="How QuickJS-Turbo works: QuickJS-NG VM fast path to QuickJS-Turbo VM and future Baseline JIT" src="vm/docs/architecture/common/assets/how-it-works-dark.svg" width="100%" />
</picture>

- **Build on QuickJS-NG** — Keeps its compact layout and grafts a JIT-inspired register VM onto it.
- **Zero ABI break** — Keeping the original VM as fallback preserves 100% QuickJS-NG ABI compatibility.
- **JIT-ready** — Lays a clean foundation for a future Baseline JIT (`TJIT + RJIT`).

## Benchmarks

Same-host release comparison against `Node --jitless`, Bellard QuickJS, and stock QuickJS-NG.

<a href="https://rowanellis-113.github.io/quickjs-turbo/#platforms">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-native-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-native-light.svg" />
    <img alt="QuickJS-Turbo v0.17.0-turbo.12 Linux x86-64 Benchmarks" src="vm/docs/architecture/common/assets/bench-native-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Full benchmark numbers (Linux x86-64, all 8 platforms &amp; whole-bundle compile memory)</summary>

**Linux x86-64 (v0.17.0-turbo.12 · `fac9250c`, Ryzen 3 3300X, GCC 13)**

| Engine | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.12) | 2,388.2 | 35.35 | 126.41 | 172.1 |
| `Node v24.13.0 --jitless` | 2,362.9 | 36.58 | 115.46 | 462.8 |
| Bellard QuickJS 2026-06-04 | 1,444.0 | 55.86 | 190.70 | 146.1 |
| QuickJS-NG 0.17.0 | 1,163.0 | 61.68 | 221.88 | 154.6 |

**x86-64 — AMD Ryzen 3 3300X (CPU 2)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 (GCC 13) | 2,388.2 | 35.35 | 126.41 | 172.1 | 101.1% |
| Windows x64 MinGW (GCC 13.1) | 2,395.7 | 35.65 | 123.83 | 205.5 | 100.1% |
| Windows x64 MSVC (19.50 `/MT`) | 2,245.0 | 38.26 | 133.34 | 204.7 | 93.9% |

**ARM64 — AWS Graviton2 (CPU 1)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Peer |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 (GCC 13) | 1,354.6 | 55.61 | 207.65 | 171.7 | 98.5% Node |
| Android arm64-v8a\* (Bionic) | 1,327.4 | 49.92 | 221.07 | 173.3 | 1.88× NG |

**macOS x86-64 — Intel Core i5-7360U (MacBookPro14,1, `fac9250c`, `turbo.12`, idle full-clock)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS x86-64 (Clang 15.0) | 2,093.3 | 44.28 | 148.54 | 188.8 | 95.2% |

**macOS ARM64 — Apple M1 (iMac21,2, `fac9250c`, `turbo.12`, P-core locked)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 (Clang 14.0) | 3,454.5 | 21.38 | 79.43 | 163.3 | 109.0% |

<sub>\* `fac9250c` static Bionic on Graviton2 (16 KiB `PT_LOAD`, `typescript-octane` peak RSS `136.9 MiB`) · WebAssembly (`wasm32`) numbers are in the WebAssembly section below.</sub>

**Whole-bundle compile heap (Linux x86-64, post-`std.gc()`)**

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bel |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | **0.73 MiB** | 1.35 MiB | 1.47 MiB | **−45.8% / −50.4%** |
| `prettier.bundle.js` | **2.45 MiB** | 4.82 MiB | 5.28 MiB | **−49.2% / −53.6%** |
| `typescript-compiler.js` | **2.60 MiB** | 5.66 MiB | 5.97 MiB | **−54.0% / −56.4%** |

</details>

[Full turbo.12 report & hashes](vm/docs/benchmarks/turbo.12/BENCHMARK-turbo.12.md) · [Audit & CI summary](vm/docs/benchmarks/turbo.12/AUDIT-SUMMARY-turbo.12.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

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

**AMD Ryzen 3 3300X (`fac9250c`) · Node v24 / Wasmtime 48 · Size: `-Oz`+gz · Linear peak: V8 / JSON**

| Engine | V8-v7 ↑ | JS-11 ms ↓ | Size KiB ↓ | Linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,279.0 / 1,042.0** | **162.30 / 180.87** | **513.5** | **95.25 / 70.88** |
| PORTABLE | 1,200.0 / 930.0 | 171.52 / 194.93 | 499.4 | 95.00 / 70.62 |
| Bellard 260604 | 923.0 / 796.0 | 217.32 / 247.25 | 316.9\* | 127.88 / 67.88 |
| QuickJS-NG 0.17 | 924.0 / 755.0 | 232.03 / 261.27 | 381.8 | 94.81 / 80.00 |

```sh
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel
# Disable tail-call hot core: -DQJS_WASM_TAILCALL=OFF (CMake) or -DQJS_WASM_TAILCALL=0 (C macro)
```

</details>

[Architecture & build](vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI report & hashes](vm/docs/benchmarks/turbo.12/wasm32-wasi.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

## Real-World JS · 100 npm Packages

**100 popular pure-JS/TS npm libraries** verified bit-for-bit against Node.js — Native Linux:

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages (Native)" src="vm/docs/architecture/common/assets/bench-realworld-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Native 12-category breakdown (Turbo / PORTABLE / Bellard / NG) &amp; 9 upstream suites (55,133 PASS)</summary>

**Native (Linux x86-64, GCC 13, CPU 2, `fac9250c`) · 100 npm libraries · 100/100 match vs Node · `17.3 MiB` median peak RSS**

| Category | N | Turbo ms ↓ | PORTABLE ms ↓ | Bellard ms ↓ | NG ms ↓ | Turbo vs NG ↑ | Turbo vs Bel ↑ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **49.1** | 47.5 | 68.7 | 89.6 | **1.82×** | **1.40×** |
| Crypto & IDs | 9 | **31.1** | 39.6 | 40.3 | 49.2 | **1.58×** | **1.30×** |
| Web & Routing | 8 | **22.5** | 21.6 | 27.9 | 32.9 | **1.46×** | **1.24×** |
| Binary & Compression | 7 | **34.8** | 41.0 | 39.7 | 49.7 | **1.43×** | **1.14×** |
| Utilities & Algorithms | 8 | **31.4** | 32.8 | 35.2 | 44.1 | **1.41×** | **1.12×** |
| Schema & Validation | 9 | **11.4** | 11.1 | 12.9 | 15.4 | **1.35×** | **1.13×** |
| Math & Geometry | 8 | **26.7** | 29.7 | 30.0 | 35.8 | **1.34×** | **1.13×** |
| Date & Time | 6 | **13.3** | 12.6 | 15.5 | 17.9 | **1.34×** | **1.17×** |
| Parsers & AST | 10 | **91.2** | 96.8 | 103.8 | 121.5 | **1.33×** | **1.14×** |
| Markdown & Templates | 7 | **32.9** | 31.8 | 39.0 | 43.5 | **1.32×** | **1.18×** |
| Data Formats | 10 | **62.2** | 61.9 | 71.2 | 81.9 | **1.32×** | **1.15×** |
| State & Reactivity | 9 | **20.7** | 19.4 | 27.9 | 25.9 | **1.25×** | **1.14×** |
| **Native 100-Lib Geomean** | **100** | **31.6** | 32.5 | 38.1\* | 44.4 | **1.41× (96/100)** | **1.19× (85/99\*)** |

<sub>\* Bellard QuickJS 260604 completes 99/100 packages (`p-queue` fails with `ReferenceError: 'DOMException' is not defined`).</sub>

Unmodified Tier-1 upstream test suites: **9/9 PASS** (`55,133` assertions across `big.js`, `bignumber.js`, `decimal.js`, `smol-toml`, `ms`, `p-limit`, `path-to-regexp`, `clsx`, `dequal`).

</details>

<br />

Same 100 libraries on WebAssembly (`WASI`, Wasmtime 48 & Node v24):

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-wasm-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-wasm-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages (WebAssembly WASM32_TURBO)" src="vm/docs/architecture/common/assets/bench-realworld-wasm-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>WebAssembly 12-category breakdown (Wasmtime 48 &amp; Node v24 WASI · Turbo / PORTABLE / Bellard / NG)</summary>

**WebAssembly (`wasi-sdk-34 -O3`, CPU 2, `TZ=UTC`, `fac9250c`) · 100/100 digest match vs Node oracle · `22.3 MiB` median WT48 peak RSS**

| Category | N | WT48 Turbo / PORT / Bel / NG (ms ↓) | WT48 vs NG ↑ | Node v24 Turbo / PORT / Bel / NG (ms ↓) | Node vs NG ↑ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **87.2** / 93.2 / 117.5 / 144.7 | **1.66×** | **109.2** / 140.9 / 143.6 / 167.8 | **1.54×** |
| Web & Routing | 8 | **39.3** / 41.9 / 50.5 / 54.8 | **1.39×** | **95.9** / 92.8 / 88.9 / 103.3 | **1.08×** |
| Markdown & Templates | 7 | **52.3** / 56.6 / 64.7 / 70.5 | **1.35×** | **104.7** / 133.3 / 128.1 / 134.6 | **1.28×** |
| Data Formats | 10 | **100.9** / 112.9 / 124.2 / 135.1 | **1.34×** | **135.2** / 165.4 / 155.2 / 173.2 | **1.28×** |
| Date & Time | 6 | **21.2** / 22.7 / 27.2 / 27.8 | **1.31×** | **61.6** / 73.5 / 60.3 / 68.5 | **1.11×** |
| Schema & Validation | 9 | **19.6** / 21.1 / 23.6 / 25.1 | **1.28×** | **40.7** / 63.5 / 58.5 / 64.8 | **1.59×** |
| State & Reactivity | 9 | **32.6** / 33.7 / 47.8 / 41.0 | **1.26×** | **80.0** / 89.5 / 94.5 / 93.6 | **1.17×** |
| Crypto & IDs | 9 | **63.4** / 72.6 / 79.7 / 79.8 | **1.26×** | **98.9** / 119.1 / 120.9 / 127.2 | **1.29×** |
| Parsers & AST | 10 | **151.6** / 171.8 / 184.7 / 186.3 | **1.23×** | **157.6** / 179.2 / 175.9 / 192.9 | **1.22×** |
| Math & Geometry | 8 | **48.6** / 55.6 / 59.6 / 59.0 | **1.22×** | **67.2** / 98.8 / 89.2 / 94.5 | **1.41×** |
| Utilities & Algorithms | 8 | **59.7** / 64.5 / 69.0 / 72.1 | **1.21×** | **77.4** / 115.6 / 105.8 / 113.7 | **1.47×** |
| Binary & Compression | 7 | **70.9** / 83.5 / 83.1 / 82.3 | **1.16×** | **83.8** / 125.4 / 107.9 / 116.7 | **1.39×** |
| **WASM 100-Lib Geomean** | **100** | **55.2** / 60.7 / 69.6\* / 71.9 | **1.30× (95/100)** | **89.4** / 113.5 / 107.9\* / 117.5 | **1.31× (86/100)** |

<sub>\* Bellard QuickJS 260604 completes 99/100 packages (`p-queue` fails with `ReferenceError: 'DOMException' is not defined`). `WASM32_TURBO` beats `PORTABLE` by `1.10×` (`86/100`) on Wasmtime 48 and `1.27×` (`83/100`) on Node v24 WASI, and beats `Bellard` by `1.24×` (`94/99`) / `1.20×` (`76/99`).</sub>

</details>

[Full 100-library report](vm/docs/benchmarks/turbo.12/realworld-npm100.md) · [Benchmark harness](vm/tools/common/bench/realworld-npm100/README.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive explorer ↗](https://rowanellis-113.github.io/quickjs-turbo/#realworld)

## Highlights

- **No JIT required, `0 RWX` by default** — Native assembly register VMs with DWARF CFI, Win64 SEH, and CET-IBT.
- **Lean Memory** — Shared source slabs and hybrid GC keep peak memory ~3× below Node.
- **Developer Experience** — Drop-in `quickjs.h` ABI, built-in Chrome DevTools (CDP), and prebuilt SDKs across 8 targets.
- **Low-Coupling Upstream Sync** — All Turbo code stays in `vm/` over unmodified QuickJS-NG root files.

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

> **Sanitizers**: Native ASM VMs support ASan/UBSan + arena poisoning via `-DQJS_SANITIZE_NATIVE_VM=ON` (`WASM32_TURBO` supports UBSan-trap under `AUTO`); TSan/MSan and `FORCE_GC_AT_MALLOC` auto-route to `PORTABLE` ([STABILITY-TESTING.md](vm/docs/architecture/common/STABILITY-TESTING.md)).

## Quick Start

### Run via Docker (Zero Setup · `linux/amd64` &amp; `linux/arm64`)

Mount your project directory to `/work` and run scripts directly with the native ASM VM (`QJS_DEBUGGER=ON` built in):

```sh
# Execute a local JS or ES module file from disk (POSIX shells & Windows PowerShell)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -m app.mjs -- arg1

# Read-only offline sandbox or interactive REPL
docker run --rm --network=none -v "${PWD}:/work:ro" ghcr.io/rowanellis-113/quickjs-turbo app.js
docker run --rm -it -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo

# Built-in Chrome DevTools debugger (loopback-only; open chrome://inspect -> localhost:9229)
docker run --rm -p 127.0.0.1:9229:9229 -v "${PWD}:/work" \
  ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js
```

> **Tip**: On Linux, add `-u "$(id -u):$(id -g)"` when writing files to `/work`. The distroless image omits a C compiler, so invoke `qjsc` with `-c -o` to emit C bytecode (`docker run --rm --entrypoint /usr/local/bin/qjsc -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -c -o /work/app.c /work/app.js`).

### Prebuilt SDKs &amp; Build from Source

Download prebuilt SDKs (`libqjs`, `qjs`, `qjsc`) from **[v0.17.0-turbo.12 Release](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.12)**, or build from source (CMake `3.20+`, Ninja, Python `3.10+`; zero Python with `QJS_USE_PREGEN_ASM=ON`):

```sh
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=AUTO
cmake --build build/release --parallel
```

Embed via `add_subdirectory(vendor/quickjs-turbo/vm)` or `find_package(quickjs-turbo CONFIG REQUIRED)`:

```cmake
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

> **Backend check**: `AUTO` falls back to `PORTABLE` for shared builds, Debug builds (no `NDEBUG`), or non-Ninja generators without `QJS_USE_PREGEN_ASM=ON`. Verify `backend_name` via `QJS_GetTurboInfo(rt, &info)` or `interpreter-backend.json`.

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

Reproduce locally via Docker (toolchains + offline corpora pre-installed) or the Python bootstrapper:

```sh
# Docker — zero local setup (quick micro56 ~30s, or full V8-v7 + JetStream + 100 npm Native & WASI)
docker run --rm --cpuset-cpus=2 -v "${PWD}:/src" -v qjs-bench-cache:/cache \
  ghcr.io/rowanellis-113/quickjs-turbo-bench --suite micro56 --mode native

docker run --rm --cpuset-cpus=2 -v "${PWD}:/src" -v qjs-bench-cache:/cache -v "${PWD}/bench-out:/out" \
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
docker run --rm --network=none --cpuset-cpus=2 -v "${PWD}:/src:ro" -v qjs-bench-cache:/cache -v "${PWD}/bench-out:/out" \
  quickjs-turbo-bench --suite npm100 --mode all --only acorn,marked --blocks 1

# Interactive shell with all toolchains pre-configured
docker run --rm -it -v "${PWD}:/src" -v qjs-bench-cache:/cache quickjs-turbo-bench --shell
```

Also ships [`.devcontainer/devcontainer.json`](.devcontainer/devcontainer.json) for one-click **GitHub Codespaces** / VS Code **Reopen in Container**. Full CLI flags (`--fetch-bellard`, `--no-download`, `--verify-only`, `--with-node-jitless`) are documented in [vm/tools/common/bench/README.md](vm/tools/common/bench/README.md).

</details>

## Chrome DevTools Inspector

Built into the GHCR Docker image (`-p 127.0.0.1:9229:9229 ... --inspect-brk=0.0.0.0:9229 app.js`), and opt-in for source/SDK builds via `-DQJS_DEBUGGER=ON` (`qjs --inspect-brk app.js`). See [CDP guide](vm/docs/architecture/common/CDP-DEBUGGING.md) · [WASI CDP guide](vm/docs/architecture/wasm/WASM32-TURBO.md#chrome-devtools-protocol-cdp--quickjs-wasi-integration).

| Target | Serverless `qjs-cdp-core` | Built-in `qjs-cdp` (`--inspect`) | Notes |
| --- | :---: | :---: | --- |
| **Linux / Windows / macOS** (`x86-64`, `ARM64`, `PORTABLE`) | ✅ | ✅ | Verified with Chrome DevTools (`debugger.yml`); Windows dynamically loads `ws2_32` |
| **Android NDK / iOS** (`ANDROID_ARM64`, Apple `ARM64`, `PORTABLE`) | ✅ | ✅ | Opt-in via `-DQJS_DEBUGGER=ON` |
| **WebAssembly** (`WASM32_TURBO` / `PORTABLE`, WASI & Emscripten) | ✅ | ⚠️ Host-bridged\* | Includes `qjs-wasi-cdp`; verified on Wasmtime 48 + Node WASI |

<sub>\* WASI/browser guests cannot open `listen()` sockets; hosts bridge WebSocket messages into `quickjs-turbo::qjs-wasi-cdp` / `qjs-cdp-core` for full breakpoints, stepping, eval, and heap snapshots.</sub>

![Chrome DevTools Inspector](vm/docs/architecture/common/assets/cdp-inspector.webp)

## Documentation

| Category | Guides |
| --- | --- |
| **Getting Started** | [Release Guide](docs/docs/quickjs-turbo.md) · [Production & Security Guide](vm/docs/architecture/common/PRODUCTION.md) · [v0.17.0-turbo.12 Notes](vm/docs/releases/v0.17.0-turbo.12.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.md) · [Chrome DevTools / CDP](vm/docs/architecture/common/CDP-DEBUGGING.md) · [Upstream Manual](docs/docs/intro.md) |
| **Platform Backends** | [Linux x86-64](vm/docs/architecture/x86/linux/LINUX-PORT.md) · [Linux ARM64](vm/docs/architecture/arm64/LINUX-AARCH64-RELEASE.md) · [Windows x64](vm/docs/architecture/x86/win64/WIN-X86-64.md) · [Apple CMake (macOS / iOS)](vm/docs/architecture/common/APPLE-CMAKE.md) · [macOS ARM64](vm/docs/architecture/arm64/MACOS-ARM64-RELEASE.md) · [macOS x86-64](vm/docs/architecture/x86/macos/MACOS-X86-64.md) · [Android NDK](vm/docs/architecture/common/ANDROID-NDK.md) · [WebAssembly (`WASM32_TURBO`)](vm/docs/architecture/wasm/WASM32-TURBO.md) |
| **Architecture & Internals** | [Documentation Index](vm/docs/architecture/common/README.md) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.md) · [Hybrid GC & Memory](vm/docs/architecture/common/HYBRID-GC.md) · [ABI & Baseline JIT](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) · [Directory Layout](vm/docs/architecture/common/DIRECTORY-LAYOUT.md) |
| **Quality & Benchmarks** | [Benchmarks (`turbo.11`)](vm/docs/benchmarks/turbo.11/BENCHMARK-turbo.11.md) · [Audit Summary](vm/docs/benchmarks/turbo.11/AUDIT-SUMMARY-turbo.11.md) · [Product Baseline](vm/docs/architecture/common/PRODUCT-BASELINE.md) · [Optimization Fuzzing](vm/docs/architecture/common/OPTIMIZATION-TESTS.md) · [Formatting & Contracts](vm/docs/architecture/common/FORMAT.md) · [Engineering Policy](vm/AGENTS.md) |

---

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
