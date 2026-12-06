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

[Interactive Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [WebAssembly (`WASM32_TURBO`)](#webassembly-wasm32_turbo) · [Quick Start](#quick-start) · [Release Guide](docs/docs/quickjs-turbo.md) · [Prebuilt SDKs (`v0.17.0-turbo.9`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.9)

</div>

---

## Benchmarks

Same-host Linux x86-64 comparison (**v0.17.0-turbo.9**, Ryzen 3 3300X, GCC 13.3):

| Engine | V8-v7<br>score&nbsp;↑ | micro56<br>ns/op&nbsp;↓ | JetStream-17<br>body&nbsp;ms&nbsp;↓ | V8-v7&nbsp;RSS<br>peak&nbsp;MiB&nbsp;↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.9) | 2,376.5 | 36.08 | 127.30 | 171.8 |
| `Node v24.13.0 --jitless` | 2,359.9 | 38.55 | 116.93 | 463.5 |
| Bellard QuickJS 2026-06-04 | 1,454.2 | 55.92 | 190.55 | 146.0 |
| QuickJS-NG 0.17.0 | 1,152.2 | 63.03 | 223.86 | 154.6 |

- **vs QuickJS-NG 0.17**: **2.06×** V8-v7 · **1.75×** micro56 · **1.76×** JetStream-17
- **Web & JSON (vs NG)**: **1.73×–2.62×** Orders QPS · **10×–15×** mixed-`Date` JSON
- **vs Node `--jitless`**: **+0.7%** V8-v7 · **1.07×** micro56 · **7/17** JetStream-17 · **2.7×** lower RSS
- **Compile memory**: **−45.8% to −54.0%** heap vs NG 0.17 (**−50.4% to −56.4%** vs Bellard)

<details>
<summary>All seven measured platforms (Linux x86-64 / ARM64, Android arm64-v8a, Windows MSVC / MinGW, macOS x86-64, WebAssembly wasm32)</summary>

| Platform | V8-v7<br>score&nbsp;↑ | micro56<br>ns/op&nbsp;↓ | JetStream-17<br>body&nbsp;ms&nbsp;↓ | V8&nbsp;RSS<br>peak&nbsp;MiB&nbsp;↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,376.5 | 36.08 | 127.30 | 171.8 |
| Linux ARM64 | 1,364.4 | 57.35 | 204.57 | 172.5 |
| Android `arm64-v8a` *(post-`turbo.9` dev `0c9dce8c`, Graviton2 static Bionic)* | 1,305.8 | 58.98 | 226.40 | 173.1 |
| Windows x64 MSVC | 2,208.7 | 38.72 | 137.31 | 204.5 |
| Windows x64 MinGW | 2,342.6 | 36.75 | 127.07 | 204.6 |
| macOS x86-64 | 2,034.8 | 43.68 | 151.05 | 179.6 |
| WebAssembly `wasm32` *(post-`turbo.9` dev `5771403a+wasm32-turbo`, WASI / Node v24 V8 TurboFan; JetStream-11; linear peak)* | 1,342.4 | 8,673.6 *(total)* | 153.71 *(JS-11)* | 94.2 *(linear)* |

</details>

### Whole-Bundle Compile Memory (Linux x86-64)

Post-compile heap (`new Function(src)` + `std.gc()`, Ryzen 3 3300X, CPU 2; `RssAnon` −34% to −51% vs NG · [raw data](vm/docs/benchmarks/turbo.9/compiler-memory-bundles.json)):

| Bundle | `turbo.9`&nbsp;↓ | NG&nbsp;0.17 | Bellard | vs&nbsp;NG&nbsp;/&nbsp;Bellard |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` (253 KiB) | **0.73 MiB** | 1.35 MiB | 1.47 MiB | **−45.8% / −50.4%** |
| `prettier.bundle.js` (597 KiB) | **2.45 MiB** | 4.82 MiB | 5.28 MiB | **−49.2% / −53.6%** |
| `typescript-compiler.js` (1.2 MiB) | **2.60 MiB** | 5.66 MiB | 5.97 MiB | **−54.0% / −56.4%** |

[Full turbo.9 report & hashes](vm/docs/benchmarks/turbo.9/BENCHMARK-turbo.9.md) · [Audit summary (21/21 CI + Test262)](vm/docs/benchmarks/turbo.9/AUDIT-SUMMARY-turbo.9.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## WebAssembly (`WASM32_TURBO`)

`WASM32_TURBO` (`QJS_TURBO_BACKEND_WASM32_TURBO = 7`, post-`turbo.9` dev) is a dedicated 32-bit WebAssembly interpreter backend targeting WASI (`wasm32-wasip1`) and Emscripten (`wasm32-emscripten`) with zero shadow-stack spills and zero runtime JIT codegen:

- **Hot-Core Split-Loop**: isolates the hottest ~100 opcodes into a register-pinned `qjs_wasm_hot_loop` (`18,714` WAT lines, **`0 $__stack_pointer` refs**, `158` direct `call` + `1` `call_indirect`) with a single `noinline` `qjs_wasm_cold_step()` and `noinline` Property IC miss helpers.
- **256 KiB BSS In-Loop Arena & Zero-Flag V8 TurboFan OSR**: executes ordinary JS→JS calls in linear-memory arena frames (`_Thread_local` under `__wasm_atomics__`) and piggybacks on `interrupt_counter` to exit/re-enter `qjs_wasm_hot_loop()`, triggering automatic V8 Liftoff → TurboFan tier-up with zero CLI flags.
- **Dual-Layer Compile-Time Downgrade & Zero-Python Pregen**: pass `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DCMAKE_C_FLAGS="-DQJS_WASM_TAILCALL=0"` (C preprocessor, including zero-Python Pregen bundles) to compile out all `WASM32_TURBO` symbols into pure `PORTABLE` (`QJS_GetTurboInfo()` reports `C_FALLBACK / 0`).

Same-toolchain 4-engine × 2-runtime comparison (`wasi-sdk-34` Clang `23.1.0 -O3 -DNDEBUG`, 1 MiB WASI stack; sizes via `llvm-strip` → `wasm-opt --all-features -Oz` Binaryen 134 → GNU `gzip 1.12 -n -9`):

| Engine | Node v24 V8-v7&nbsp;↑ | Wasmtime 48 V8-v7&nbsp;↑ | Node / WT JS-11&nbsp;ms&nbsp;↓ | Stripped / `-Oz`+gz&nbsp;↓ | V8-v7 / `json-parse` Linear Peak&nbsp;↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| **QuickJS-Turbo `WASM32_TURBO`** | **1,342.4** | **1,080.2** | **153.71 / 176.09** | **1,521.0 / 505.4 KiB** | **94.19 / 54.25 MiB** |
| QuickJS-Turbo `PORTABLE` | 1,193.7 | 924.3 | 161.98 / 194.58 | 1,442.1 / 491.3 KiB | 93.94 / 54.00 MiB |
| Bellard QuickJS `2026-06-04` | 970.5 | 801.1 | 204.20 / 247.72 | 970.5 / 317.0 KiB\* | 127.44 / 58.00 MiB |
| QuickJS-NG `0.17.0` | 936.4 | 744.6 | 227.50 / 260.34 | 1,151.9 / 380.8 KiB | 94.81 / 76.94 MiB |

- **Speed**: **1.43×–1.48×** vs Stock NG 0.17 · **1.33×–1.41×** vs Bellard `2026-06-04` · **1.12×–1.17×** V8-v7 & **1.05×–1.11×** JetStream-11 vs `PORTABLE` on both Node v24 (V8 TurboFan) and Wasmtime 48 (Cranelift).
- **Footprint**: only **`+14.1 KiB` (`+2.9%`, `+14,443 B`)** after `wasm-opt --all-features -Oz` + GNU `gzip 1.12 -n -9` and a constant **`+4` Wasm pages (`+0.25 MiB`)** single-thread linear peak delta (256 KiB BSS frame arena; thread-local per thread under atomics) vs `PORTABLE`, while using **0.7%–29.5% less linear memory** than Stock NG on 7/8 workloads (`typescript-octane` is `+10.1%`; `*` Bellard links a minimal WASI runner without `quickjs-libc`/`repl`).

```sh
# WASI Release CLI + libqjs.a (AUTO selects WASM32_TURBO)
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel

# Compile-time downgrade to PORTABLE (CMake or C preprocessor / zero-Python Pregen)
cmake -S . -B build/wasi-portable -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_WASM_TAILCALL=OFF
```

[Architecture & downgrade guide](vm/docs/architecture/wasm/WASM32-TURBO.md) · [Full WASI benchmark report](vm/docs/benchmarks/turbo.9/wasm32-wasi.md) · [Raw JSON receipt](vm/docs/benchmarks/turbo.9/wasm32-wasi.json) · [Interactive WASM section ↗](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

## Highlights

- **Zero JIT, `0 RWX`** — Ahead-of-time native assembly VMs with full DWARF CFI, Win64 SEH, and CET-IBT support.
- **100% `quickjs.h` Drop-In** — Unmodified QuickJS-NG `0.17.0` C API; optional `quickjs-turbo.h` for density & slab purging.
- **Lean Memory** — Shared source slabs with atomic GC shrink and hybrid RC/cycle GC keep memory ~3× below Node.
- **Cross-Platform** — Native backends on Linux x86-64/ARM64, Android `arm64-v8a`, Windows x64 (MSVC/MinGW), Intel macOS, and WebAssembly `wasm32` (`WASM32_TURBO` for WASI & Emscripten); portable C fallback elsewhere.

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
<summary>Platform wrappers, static CRT (/MT), density API &amp; offline builds</summary>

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

# WebAssembly WASI (WASM32_TURBO; add -DQJS_WASM_TAILCALL=OFF to downgrade to PORTABLE)
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel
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

## Platforms

| Platform | Backend | Toolchains |
| --- | --- | --- |
| Linux x86-64 | `LINUX_X86_64` | GCC 13/14+ (`glibc` / `musl`) |
| Linux ARM64 | `LINUX_AARCH64` | GCC 13/14+ (`glibc` / `musl`) |
| Android `arm64-v8a` | `ANDROID_ARM64` | Android NDK r26+/r27+ Clang + Bionic (`16 KB` aligned, zero `x18`) |
| Windows x64 | `WIN_X86_64` | MSVC (`/MT` / `/MD`), `clang-cl`, MinGW GCC 13+ |
| macOS x86-64 | `MACOS_X86_64` | Apple Clang 15+ |
| WebAssembly `wasm32` (WASI / Emscripten) | `WASM32_TURBO` | `wasi-sdk` (Clang + WASI) / Emscripten (`-DQJS_WASM_TAILCALL=OFF` → `PORTABLE`) |
| Android `armeabi-v7a`/`x86_64`/`x86`, macOS ARM64 & Sanitizers | `PORTABLE` | Clang / GCC / MSVC (`AUTO` fallback) |

## Chrome DevTools Inspector

Off by default. Build with `-DQJS_DEBUGGER=ON`, run `qjs --inspect-brk app.js`, and attach Chrome DevTools ([guide](vm/docs/architecture/common/CDP-DEBUGGING.md)).

![Chrome DevTools Inspector](vm/docs/architecture/common/assets/cdp-inspector.gif)

---

> [!TIP]
> Need an AI or untrusted-code JS sandbox with OS isolation, quotas, and `fetch()`? See **[Capsid](https://github.com/rowanellis-113/capsid)** — built on QuickJS-Turbo.

**Docs**: [Release Guide](docs/docs/quickjs-turbo.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.txt) · [WASM32_TURBO](vm/docs/architecture/wasm/WASM32-TURBO.md) · [Architecture Index](vm/docs/architecture/common/README.txt) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.txt) · [Policy](vm/AGENTS.md)

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
