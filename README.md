<div align="center">

# ⚡ QuickJS-Turbo

**`V8 --jitless` speed in a QuickJS-sized binary.**<br>
Zero JIT · `0 RWX` · 100% `quickjs.h` drop-in on [QuickJS-NG](https://github.com/quickjs-ng/quickjs) `0.17.0`

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.9)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Interactive Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [WebAssembly](#webassembly-wasm32_turbo) · [Quick Start](#quick-start) · [Release Guide](docs/docs/quickjs-turbo.md) · [SDKs (`v0.17.0-turbo.9`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.9)

</div>

---

## Benchmarks

<a href="https://rowanellis-113.github.io/quickjs-turbo/#platforms">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-native-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-native-light.svg" />
    <img alt="QuickJS-Turbo v0.17.0-turbo.9 Linux x86-64 Benchmarks" src="vm/docs/architecture/common/assets/bench-native-dark.svg" width="100%" />
  </picture>
</a>

- **vs QuickJS-NG 0.17**: **2.06×** V8-v7 · **1.75×** micro56 (`36.08` vs `63.03 ns/op`) · **1.76×** JetStream-17 · **10×–15×** mixed-`Date` JSON
- **vs Node `v24 --jitless`**: **+0.7%** V8-v7 · **1.07×** micro56 · **7/17** JetStream-17 · **2.7×** lower RSS (`171.8` vs `463.5 MiB`)
- **Compile memory**: **−45.8% to −54.0%** post-compile heap vs NG 0.17 (**−50.4% to −56.4%** vs Bellard)

<details>
<summary>Full benchmark numbers (Linux x86-64, all 7 platforms &amp; whole-bundle compile memory)</summary>

**Linux x86-64 (v0.17.0-turbo.9, Ryzen 3 3300X, GCC 13.3)**

| Engine | V8-v7 ↑ | micro56 ns/op ↓ | JetStream-17 ms ↓ | V8 RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.9) | 2,376.5 | 36.08 | 127.30 | 171.8 |
| `Node v24.13.0 --jitless` | 2,359.9 | 38.55 | 116.93 | 463.5 |
| Bellard QuickJS 2026-06-04 | 1,454.2 | 55.92 | 190.55 | 146.0 |
| QuickJS-NG 0.17.0 | 1,152.2 | 63.03 | 223.86 | 154.6 |

**All 7 measured platforms**

| Platform | V8-v7 ↑ | micro56 ns/op ↓ | JetStream-17 ms ↓ | V8 RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,376.5 | 36.08 | 127.30 | 171.8 |
| Linux ARM64 | 1,364.4 | 57.35 | 204.57 | 172.5 |
| Android `arm64-v8a` *(dev `0c9dce8c`, Bionic)* | 1,305.8 | 58.98 | 226.40 | 173.1 |
| Windows x64 MSVC | 2,208.7 | 38.72 | 137.31 | 204.5 |
| Windows x64 MinGW | 2,342.6 | 36.75 | 127.07 | 204.6 |
| macOS x86-64 | 2,034.8 | 43.68 | 151.05 | 179.6 |
| WebAssembly `wasm32` *(WASI / Node v24)* | 1,342.4 | 8,673.6 *(total)* | 153.71 *(JS-11)* | 94.2 *(linear)* |

**Whole-bundle compile heap (Linux x86-64, post-`std.gc()`)**

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bellard |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` (253 KiB) | **0.73 MiB** | 1.35 MiB | 1.47 MiB | **−45.8% / −50.4%** |
| `prettier.bundle.js` (597 KiB) | **2.45 MiB** | 4.82 MiB | 5.28 MiB | **−49.2% / −53.6%** |
| `typescript-compiler.js` (1.2 MiB) | **2.60 MiB** | 5.66 MiB | 5.97 MiB | **−54.0% / −56.4%** |

</details>

[Full turbo.9 report & hashes](vm/docs/benchmarks/turbo.9/BENCHMARK-turbo.9.md) · [Audit summary (21/21 CI + Test262)](vm/docs/benchmarks/turbo.9/AUDIT-SUMMARY-turbo.9.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## WebAssembly (`WASM32_TURBO`)

<a href="https://rowanellis-113.github.io/quickjs-turbo/#wasm">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-wasm-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-wasm-light.svg" />
    <img alt="QuickJS-Turbo WASM32_TURBO WebAssembly Benchmarks" src="vm/docs/architecture/common/assets/bench-wasm-dark.svg" width="100%" />
  </picture>
</a>

- **Design**: zero-shadow-stack Hot-Core Split-Loop (`0 $__stack_pointer`, `158+1` calls) + 256 KiB BSS arena + zero-flag V8 TurboFan OSR
- **Speed & Size**: **1.43×–1.48×** vs NG · **1.12×–1.17×** V8-v7 vs `PORTABLE` · only **`+14.1 KiB` (`+2.9%`)** `-Oz`+gz
- **Controls**: compile-time downgrade via `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DQJS_WASM_TAILCALL=0` (C macro / zero-Python Pregen)

<details>
<summary>Full WebAssembly numbers &amp; WASI build commands</summary>

| Engine | V8-v7 (Node/WT) ↑ | JS-11 ms (Node/WT) ↓ | `-Oz`+gz ↓ | Linear Peak (V8/JSON) ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,342.4 / 1,080.2** | **153.71 / 176.09** | **505.4 KiB** | **94.19 / 54.25 MiB** |
| PORTABLE | 1,193.7 / 924.3 | 161.98 / 194.58 | 491.3 KiB | 93.94 / 54.00 MiB |
| Bellard 260604 | 970.5 / 801.1 | 204.20 / 247.72 | 317.0 KiB\* | 127.44 / 58.00 MiB |
| QuickJS-NG 0.17 | 936.4 / 744.6 | 227.50 / 260.34 | 380.8 KiB | 94.81 / 76.94 MiB |

```sh
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel
```

</details>

[Architecture & build](vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI report & hashes](vm/docs/benchmarks/turbo.9/wasm32-wasi.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

## Highlights

- **Zero JIT, `0 RWX`** — Ahead-of-time native assembly VMs with full DWARF CFI, Win64 SEH, and CET-IBT support.
- **100% `quickjs.h` Drop-In** — Unmodified QuickJS-NG `0.17.0` C API; optional `quickjs-turbo.h` for density & slab purging.
- **Lean Memory** — Shared source slabs with atomic GC shrink and hybrid RC/cycle GC keep memory ~3× below Node.
- **Platforms** — **Native ASM VM**: Linux (`x86-64`, `ARM64`), Android (`arm64-v8a`), Windows (`MSVC`, `MinGW`), macOS (`x86-64`) · **WebAssembly**: `WASM32_TURBO` (WASI / Emscripten) · **Portable C**: Apple Silicon, remaining Android ABIs & sanitizers (`AUTO` fallback).

## Quick Start

Download prebuilt SDKs (`libqjs`, `qjs`, `qjsc`) from **[v0.17.0-turbo.9 Release](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.9)**, or build from source (CMake `3.20+`, Ninja, Python `3.9+`):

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

Off by default. Build with `-DQJS_DEBUGGER=ON`, run `qjs --inspect-brk app.js`, and attach Chrome DevTools ([guide](vm/docs/architecture/common/CDP-DEBUGGING.md)).

![Chrome DevTools Inspector](vm/docs/architecture/common/assets/cdp-inspector.gif)

---

> [!TIP]
> Need an AI or untrusted-code JS sandbox with OS isolation, quotas, and `fetch()`? See **[Capsid](https://github.com/rowanellis-113/capsid)** — built on QuickJS-Turbo.

**Docs**: [Release Guide](docs/docs/quickjs-turbo.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.txt) · [WASM32_TURBO](vm/docs/architecture/wasm/WASM32-TURBO.md) · [Architecture Index](vm/docs/architecture/common/README.txt) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.txt) · [Policy](vm/AGENTS.md)

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
