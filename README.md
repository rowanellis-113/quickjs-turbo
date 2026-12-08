<div align="center">

# ⚡ QuickJS-Turbo

**`V8 --jitless` speed in a QuickJS-sized binary.**<br>
Zero JIT · `0 RWX` · 100% `quickjs.h` drop-in on [QuickJS-NG](https://github.com/quickjs-ng/quickjs) `0.17.0`<br>
<sub>Focused on performance &amp; developer experience; ECMAScript standards &amp; compatibility track upstream QuickJS-NG directly.</sub>

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Stability](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/stability.yml?branch=main&label=stability)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/stability.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.10)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [Quick Start](#quick-start) · [Docs](docs/docs/quickjs-turbo.md) · [SDKs (`v0.17.0-turbo.10`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.10)

</div>

---

> [!TIP]
> Need an AI/untrusted JS sandbox? **[Capsid](https://github.com/rowanellis-113/capsid)** — OS-isolated, 8.5 ms cold, 730 workers / 2 GiB.

## Benchmarks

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

[Full turbo.10 report & hashes](vm/docs/benchmarks/turbo.10/BENCHMARK-turbo.10.md) · [Audit & CI summary](vm/docs/benchmarks/turbo.10/AUDIT-SUMMARY-turbo.10.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## Real-World JS · 100 npm Packages

<a href="https://rowanellis-113.github.io/quickjs-turbo/#realworld">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-realworld-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-realworld-light.svg" />
    <img alt="QuickJS-Turbo Real-World JS · 100 npm Packages Benchmarks" src="vm/docs/architecture/common/assets/bench-realworld-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>12-category summary (Native &amp; WASM32_TURBO) &amp; 9 upstream test suites (55,133 PASS)</summary>

**Linux x86-64 (GCC 13.3 + `wasi-sdk-34`, CPU 2) · 100 pure JS/TS npm libraries · 100/100 digest match vs Node v24 · Native: 81.8% of Node `--jitless` at 3.5× lower RSS (`15.7` vs `54.6 MiB`) · `WASM32_TURBO` (Wasmtime 48 / Node v24 WASI): `1.33×` / `1.32×` vs WASI NG (`97/100` / `91/100`) at `22.2 MiB` RSS (2.5× lower than Node)**

| Category | N | Native ms ↓ | vs NG ↑ | vs Bel ↑ | vs Node ↑ | WASM32 ms (WT48 / Node) ↓ | vs WASI NG ↑ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **47.4** | **1.88×** | **1.44×** | 0.67× | **83.8 / 105.4** | **1.72× / 1.60×** |
| Crypto & IDs | 9 | **31.2** | **1.57×** | **1.30×** | **1.15×** | **63.1 / 99.9** | **1.26× / 1.29×** |
| Web & Routing | 8 | **22.6** | **1.45×** | **1.27×** | **1.52×** | **38.9 / 95.1** | **1.40× / 1.13×** |
| Binary & Compression | 7 | **35.3** | **1.44×** | **1.17×** | **1.07×** | **69.0 / 80.2** | **1.20× / 1.49×** |
| Utilities & Algorithms | 8 | **32.0** | **1.38×** | **1.13×** | 0.70× | **58.4 / 77.2** | **1.24× / 1.48×** |
| Schema & Validation | 9 | **11.3** | **1.35×** | **1.14×** | 0.85× | **18.8 / 43.7** | **1.30× / 1.42×** |
| Math & Geometry | 8 | **26.6** | **1.35×** | **1.15×** | 0.85× | **47.3 / 67.8** | **1.27× / 1.39×** |
| Markdown & Templates | 7 | **32.4** | **1.33×** | **1.20×** | 0.64× | **51.0 / 98.1** | **1.37× / 1.39×** |
| Data Formats | 10 | **63.3** | **1.32×** | **1.12×** | 0.67× | **99.3 / 130.8** | **1.34× / 1.33×** |
| Parsers & AST | 10 | **95.6** | **1.27×** | **1.10×** | 0.72× | **148.4 / 156.8** | **1.25× / 1.19×** |
| Date & Time | 6 | **14.9** | **1.27×** | **1.11×** | 0.69× | **20.5 / 56.5** | **1.34× / 1.13×** |
| State & Reactivity | 9 | **21.1** | **1.21×** | **1.11×** | 0.68× | **32.1 / 85.0** | **1.30× / 1.09×** |
| **100-Library Geomean** | **100** | **32.0** | **1.39× (96/100)** | **1.18× (86/99\*)** | **81.8%** | **53.9 / 88.7** | **1.33× / 1.32×** |

<sub>\* Bellard QuickJS completes 99/100 packages: `p-queue` fails with `ReferenceError: 'DOMException' is not defined` (Native Turbo, `WASM32_TURBO`, QuickJS-NG 0.17, and Node v24 complete 100/100; WASI `dayjs` verified under `TZ=UTC`). `WASM32_TURBO` also beats `WASM PORTABLE` (`1.10×` / `90/100` on Wasmtime 48; `1.27×` / `85/100` on Node v24 WASI) and reaches `82.6%` of Native QuickJS-NG 0.17 inside Wasmtime 48.</sub>

Unmodified Tier-1 upstream test suites: **9/9 PASS** (`55,133` assertions across `big.js`, `bignumber.js`, `decimal.js`, `smol-toml`, `ms`, `p-limit`, `path-to-regexp`, `clsx`, `dequal`).

</details>

[Full 100-library report](vm/docs/benchmarks/turbo.10/realworld-npm100.md) · [Benchmark harness](vm/tools/common/bench/realworld-npm100/README.md) · [Interactive explorer ↗](https://rowanellis-113.github.io/quickjs-turbo/#realworld)

## WebAssembly · `WASM32_TURBO`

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

## Highlights

QuickJS-Turbo focuses on **performance and developer experience** — ECMAScript standards and language compatibility track upstream [QuickJS-NG](https://github.com/quickjs-ng/quickjs) directly.

- **Zero JIT, `0 RWX`** — AOT native assembly VMs with DWARF CFI, Win64 SEH, and CET-IBT.
- **Lean Memory** — Shared source slabs and hybrid GC keep memory ~3× below Node.
- **Developer Experience** — 100% `quickjs.h` drop-in, Chrome DevTools / CDP inspector, and prebuilt SDKs across 8 targets.
- **Low-Coupling Upstream Sync** — All Turbo code stays isolated in `vm/` over byte-identical QuickJS-NG root files, keeping upstream rebases fast and low-cost.

## Platforms

| Target | Arch | Backend | Toolchains |
| --- | --- | --- | --- |
| Linux | `x86-64` | `LINUX_X86_64` | GCC 13, Clang |
| Linux | `ARM64` | `LINUX_AARCH64` | GCC 13, Clang |
| Android | `arm64-v8a` | `ANDROID_ARM64` | NDK r26+ (CI: r29, Clang) |
| Windows | `x64` | `WIN_X86_64` | MSVC (`/MD`, `/MT`), MinGW |
| macOS | `x86-64` | `MACOS_X86_64` | Apple Clang |
| macOS | `ARM64` | `MACOS_ARM64` | Apple Clang |
| WebAssembly | `wasm32` | `WASM32_TURBO` | WASI SDK, Emscripten |
| Other / Sanitizers | Any | `PORTABLE` | Automatic (`AUTO`) fallback |

## Quick Start

Download prebuilt SDKs (`libqjs`, `qjs`, `qjsc`) from **[v0.17.0-turbo.10 Release](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.10)**, or build from source (CMake `3.20+`, Ninja, Python `3.9+`):

```sh
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --parallel
```

Embed via `add_subdirectory(vendor/quickjs-turbo/vm)` or `find_package(quickjs-turbo CONFIG REQUIRED)`:

```cmake
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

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

## Chrome DevTools Inspector

Off by default (including prebuilt Release SDKs). Build with `-DQJS_DEBUGGER=ON`, run `qjs --inspect-brk app.js`, and attach Chrome DevTools ([CDP guide](vm/docs/architecture/common/CDP-DEBUGGING.md) · [WASI / `quickjs-wasi` CDP guide](vm/docs/architecture/wasm/WASM32-TURBO.md#chrome-devtools-protocol-cdp--quickjs-wasi-integration)).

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
| **Getting Started** | [Release Guide](docs/docs/quickjs-turbo.md) · [v0.17.0-turbo.10 Notes](vm/docs/releases/v0.17.0-turbo.10.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.md) · [Chrome DevTools / CDP](vm/docs/architecture/common/CDP-DEBUGGING.md) · [Upstream Manual](docs/docs/intro.md) |
| **Platform Backends** | [Linux x86-64](vm/docs/architecture/x86/linux/LINUX-PORT.md) · [Linux ARM64](vm/docs/architecture/arm64/LINUX-AARCH64-RELEASE.md) · [Windows x64](vm/docs/architecture/x86/win64/WIN-X86-64.md) · [Apple CMake (macOS / iOS)](vm/docs/architecture/common/APPLE-CMAKE.md) · [macOS ARM64](vm/docs/architecture/arm64/MACOS-ARM64-RELEASE.md) · [macOS x86-64](vm/docs/architecture/x86/macos/MACOS-X86-64.md) · [Android NDK](vm/docs/architecture/common/ANDROID-NDK.md) · [WebAssembly (`WASM32_TURBO`)](vm/docs/architecture/wasm/WASM32-TURBO.md) |
| **Architecture & Internals** | [Documentation Index](vm/docs/architecture/common/README.md) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.md) · [Hybrid GC & Memory](vm/docs/architecture/common/HYBRID-GC.md) · [ABI & Baseline JIT](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) · [Directory Layout](vm/docs/architecture/common/DIRECTORY-LAYOUT.md) |
| **Quality & Benchmarks** | [Benchmarks (`turbo.10`)](vm/docs/benchmarks/turbo.10/BENCHMARK-turbo.10.md) · [Audit Summary](vm/docs/benchmarks/turbo.10/AUDIT-SUMMARY-turbo.10.md) · [Product Baseline](vm/docs/architecture/common/PRODUCT-BASELINE.md) · [Optimization Fuzzing](vm/docs/architecture/common/OPTIMIZATION-TESTS.md) · [Formatting & Contracts](vm/docs/architecture/common/FORMAT.md) · [Engineering Policy](vm/AGENTS.md) |

---

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
