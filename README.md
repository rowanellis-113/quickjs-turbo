<div align="center">

# ⚡ QuickJS-Turbo

**`V8 --jitless` speed in a QuickJS-sized binary.**<br>
<sub>Focused on performance &amp; developer experience; ECMAScript standards &amp; compatibility track upstream QuickJS-NG directly.</sub>

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Stability](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/stability.yml?branch=main&label=stability)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/stability.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.11)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [Quick Start](#quick-start) · [Reproduce Benchmarks](#reproduce-benchmarks) · [Docs](docs/docs/quickjs-turbo.md) · [SDKs (`v0.17.0-turbo.11`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.11)

</div>

---

## Benchmarks

Same-host release comparison against `Node --jitless`, Bellard QuickJS, and stock QuickJS-NG.

<a href="https://rowanellis-113.github.io/quickjs-turbo/#platforms">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="vm/docs/architecture/common/assets/bench-native-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="vm/docs/architecture/common/assets/bench-native-light.svg" />
    <img alt="QuickJS-Turbo v0.17.0-turbo.11 Linux x86-64 Benchmarks" src="vm/docs/architecture/common/assets/bench-native-dark.svg" width="100%" />
  </picture>
</a>

<details>
<summary>Full benchmark numbers (Linux x86-64, all 8 platforms &amp; whole-bundle compile memory)</summary>

**Linux x86-64 (v0.17.0-turbo.11 · `6508eeea`, Ryzen 3 3300X, GCC 13.3)**

| Engine | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.11) | 2,425.6 | 35.25 | 124.74 | 172.0 |
| `Node v24.13.0 --jitless` | 2,375.1 | 38.45 | 115.65 | 463.5 |
| Bellard QuickJS 2026-06-04 | 1,455.8 | 55.42 | 188.95 | 146.1 |
| QuickJS-NG 0.17.0 | 1,193.7 | 61.38 | 219.78 | 154.6 |

**x86-64 — AMD Ryzen 3 3300X (CPU 2)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 (GCC 13.3) | 2,425.6 | 35.25 | 124.74 | 172.0 | 102.1% |
| Windows x64 MinGW (GCC 13.1) | 2,336.6 | 36.57 | 127.10 | 205.3 | 97.2% |
| Windows x64 MSVC (19.50 `/MT`) | 2,253.0 | 38.29 | 132.83 | 204.6 | 93.8% |

**ARM64 — AWS Graviton2 (CPU 1)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Peer |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 (GCC 13.4) | 1,359.0 | 55.23 | 206.54 | 171.7 | 99.0% Node |
| Android arm64-v8a\* (Bionic) | 1,322.6 | 50.45 | 224.87 | 173.2 | 1.87× NG |

**macOS x86-64 — Intel Core i5-7360U (MacBookPro14,1, `6508eeea`, idle full-clock)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS x86-64 (Clang 15.0) | 2,060.6 | 44.52 | 148.57 | 179.5 | 94.0% |

**macOS ARM64 — Apple M1 (iMac21,2, `turbo.10` `098a4183` baseline)**

| Platform | V8-v7 ↑ | micro56 ↓ | JS-17 ms ↓ | RSS MiB ↓ | vs Node |
| --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 (Clang 14.0) | 3,439.9 | 21.60 | 79.91 | 178.9 | 108.2% |

<sub>\* `6508eeea` static Bionic on Graviton2 (16 KiB `PT_LOAD`, `typescript-octane` peak RSS `136.9 MiB`) · WebAssembly (`wasm32`) numbers are in the WebAssembly section below.</sub>

**Whole-bundle compile heap (Linux x86-64, post-`std.gc()`)**

| Bundle | `turbo.9` ↓ | NG 0.17 | Bellard | vs NG / Bel |
| --- | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | **0.73 MiB** | 1.35 MiB | 1.47 MiB | **−45.8% / −50.4%** |
| `prettier.bundle.js` | **2.45 MiB** | 4.82 MiB | 5.28 MiB | **−49.2% / −53.6%** |
| `typescript-compiler.js` | **2.60 MiB** | 5.66 MiB | 5.97 MiB | **−54.0% / −56.4%** |

</details>

[Full turbo.11 report & hashes](vm/docs/benchmarks/turbo.11/BENCHMARK-turbo.11.md) · [Audit & CI summary](vm/docs/benchmarks/turbo.11/AUDIT-SUMMARY-turbo.11.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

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

**AMD Ryzen 3 3300X (`6508eeea`) · Node v24 / Wasmtime 48 · Size: `-Oz`+gz · Linear peak: V8 / JSON**

| Engine | V8-v7 ↑ | JS-11 ms ↓ | Size KiB ↓ | Linear MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,298.0 / 1,073.0** | **158.30 / 177.23** | **513.0** | **95.25 / 70.88** |
| PORTABLE | 1,197.0 / 951.0 | 165.81 / 192.37 | 499.2 | 95.00 / 70.62 |
| Bellard 260604 | 940.0 / 802.0 | 214.03 / 244.05 | 316.9\* | 127.81 / 67.88 |
| QuickJS-NG 0.17 | 935.0 / 764.0 | 229.22 / 259.49 | 381.8 | 94.81 / 80.00 |

```sh
cmake -S . -B build/wasi -G Ninja -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel
# Disable tail-call hot core: -DQJS_WASM_TAILCALL=OFF (CMake) or -DQJS_WASM_TAILCALL=0 (C macro)
```

</details>

[Architecture & build](vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI report & hashes](vm/docs/benchmarks/turbo.11/wasm32-wasi.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#wasm)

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

**Native (Linux x86-64, GCC 13.3, CPU 2, `6508eeea`) · 100 pure JS/TS npm libraries · 100/100 digest match vs Node oracle · `17.3 MiB` median peak RSS (parity across all 4 engines)**

| Category | N | Turbo ms ↓ | PORTABLE ms ↓ | Bellard ms ↓ | NG ms ↓ | Turbo vs NG ↑ | Turbo vs Bel ↑ |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **48.5** | 47.4 | 67.5 | 88.8 | **1.83×** | **1.39×** |
| Crypto & IDs | 9 | **31.4** | 38.9 | 40.2 | 48.7 | **1.55×** | **1.28×** |
| Web & Routing | 8 | **22.3** | 21.1 | 27.7 | 32.2 | **1.44×** | **1.24×** |
| Binary & Compression | 7 | **34.9** | 41.4 | 39.7 | 49.7 | **1.42×** | **1.14×** |
| Utilities & Algorithms | 8 | **31.6** | 32.4 | 34.9 | 44.0 | **1.39×** | **1.10×** |
| Schema & Validation | 9 | **11.2** | 10.9 | 12.7 | 15.3 | **1.37×** | **1.14×** |
| Parsers & AST | 10 | **90.6** | 95.0 | 102.7 | 120.3 | **1.33×** | **1.13×** |
| Math & Geometry | 8 | **26.6** | 29.1 | 30.2 | 35.2 | **1.33×** | **1.14×** |
| Date & Time | 6 | **13.1** | 12.6 | 15.5 | 17.4 | **1.32×** | **1.18×** |
| Markdown & Templates | 7 | **32.7** | 31.1 | 37.9 | 43.0 | **1.31×** | **1.16×** |
| Data Formats | 10 | **61.3** | 60.5 | 69.3 | 80.5 | **1.31×** | **1.13×** |
| State & Reactivity | 9 | **20.5** | 18.9 | 27.7 | 25.4 | **1.24×** | **1.15×** |
| **Native 100-Lib Geomean** | **100** | **31.3** | 32.0 | 37.7\* | 43.9 | **1.40× (96/100)** | **1.18× (84/99\*)** |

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

**WebAssembly (`wasi-sdk-34 -O3`, CPU 2, `TZ=UTC`, `6508eeea`) · 100/100 digest match vs Node oracle · `22.3 MiB` median WT48 peak RSS**

| Category | N | WT48 Turbo / PORT / Bel / NG (ms ↓) | WT48 vs NG ↑ | Node v24 Turbo / PORT / Bel / NG (ms ↓) | Node vs NG ↑ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Strings, Glob & Search | 9 | **86.1** / 91.7 / 116.9 / 144.1 | **1.67×** | **102.8** / 133.6 / 140.6 / 162.0 | **1.58×** |
| Web & Routing | 8 | **39.2** / 42.2 / 50.1 / 55.1 | **1.41×** | **92.0** / 92.5 / 88.8 / 103.4 | **1.12×** |
| Date & Time | 6 | **21.0** / 22.4 / 26.8 / 28.4 | **1.35×** | **55.8** / 60.2 / 66.2 / 69.7 | **1.25×** |
| Markdown & Templates | 7 | **52.2** / 55.1 / 62.7 / 70.0 | **1.34×** | **102.3** / 126.0 / 115.1 / 134.8 | **1.32×** |
| Data Formats | 10 | **100.3** / 111.0 / 121.8 / 131.9 | **1.31×** | **128.4** / 159.7 / 149.8 / 170.8 | **1.33×** |
| Schema & Validation | 9 | **19.3** / 20.7 / 22.8 / 24.8 | **1.28×** | **46.0** / 63.5 / 57.5 / 63.4 | **1.38×** |
| Crypto & IDs | 9 | **63.2** / 70.7 / 79.9 / 79.6 | **1.26×** | **99.1** / 116.2 / 121.2 / 124.8 | **1.26×** |
| State & Reactivity | 9 | **32.1** / 34.1 / 47.0 / 40.4 | **1.26×** | **78.5** / 87.0 / 95.6 / 90.7 | **1.16×** |
| Parsers & AST | 10 | **149.9** / 169.7 / 183.6 / 184.1 | **1.23×** | **157.3** / 176.1 / 173.3 / 182.8 | **1.16×** |
| Math & Geometry | 8 | **48.1** / 55.3 / 58.7 / 58.7 | **1.22×** | **69.0** / 93.5 / 87.6 / 92.1 | **1.33×** |
| Utilities & Algorithms | 8 | **59.5** / 63.6 / 69.0 / 71.7 | **1.21×** | **76.9** / 109.8 / 100.3 / 110.5 | **1.44×** |
| Binary & Compression | 7 | **71.0** / 82.0 / 83.6 / 81.9 | **1.15×** | **79.1** / 120.1 / 107.1 / 116.3 | **1.47×** |
| **WASM 100-Lib Geomean** | **100** | **54.7** / 59.9 / 68.8\* / 71.4 | **1.30× (94/100)** | **88.1** / 108.8 / 106.2\* / 115.2 | **1.31× (88/100)** |

<sub>\* Bellard QuickJS 260604 completes 99/100 packages (`p-queue` fails with `ReferenceError: 'DOMException' is not defined`). `WASM32_TURBO` beats `PORTABLE` by `1.10×` (`90/100`) on Wasmtime 48 and `1.24×` (`82/100`) on Node v24 WASI, and beats `Bellard` by `1.23×` (`94/99`) / `1.20×` (`78/99`).</sub>

</details>

[Full 100-library report](vm/docs/benchmarks/turbo.11/realworld-npm100.md) · [Benchmark harness](vm/tools/common/bench/realworld-npm100/README.md) · [Reproduce locally](#reproduce-benchmarks) · [Interactive explorer ↗](https://rowanellis-113.github.io/quickjs-turbo/#realworld)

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

> **Tip**: On Linux hosts, pass `-u "$(id -u):$(id -g)"` if your script writes files back into `/work`. To emit C bytecode source via `qjsc`, pass `-c -o` explicitly (`docker run --rm --entrypoint /usr/local/bin/qjsc -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo -c -o /work/app.c /work/app.js`) — the distroless runtime image omits a C compiler toolchain and headers, so invoking `qjsc` without `-c` cannot link a native binary inside the container.

### Prebuilt SDKs &amp; Build from Source

Download prebuilt SDKs (`libqjs`, `qjs`, `qjsc`) from **[v0.17.0-turbo.11 Release](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.11)**, or build from source (CMake `3.20+`, Ninja, Python `3.10+`; zero Python with `QJS_USE_PREGEN_ASM=ON`):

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

Enabled out of the box in the `ghcr.io/rowanellis-113/quickjs-turbo` Docker image (`docker run --rm -p 127.0.0.1:9229:9229 -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo --inspect-brk=0.0.0.0:9229 app.js`), and opt-in for source builds / prebuilt Release SDKs via `-DQJS_DEBUGGER=ON` (`qjs --inspect-brk app.js`, then attach Chrome DevTools; [CDP guide](vm/docs/architecture/common/CDP-DEBUGGING.md) · [WASI / `quickjs-wasi` CDP guide](vm/docs/architecture/wasm/WASM32-TURBO.md#chrome-devtools-protocol-cdp--quickjs-wasi-integration)).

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
| **Getting Started** | [Release Guide](docs/docs/quickjs-turbo.md) · [Production & Security Guide](vm/docs/architecture/common/PRODUCTION.md) · [v0.17.0-turbo.11 Notes](vm/docs/releases/v0.17.0-turbo.11.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.md) · [Chrome DevTools / CDP](vm/docs/architecture/common/CDP-DEBUGGING.md) · [Upstream Manual](docs/docs/intro.md) |
| **Platform Backends** | [Linux x86-64](vm/docs/architecture/x86/linux/LINUX-PORT.md) · [Linux ARM64](vm/docs/architecture/arm64/LINUX-AARCH64-RELEASE.md) · [Windows x64](vm/docs/architecture/x86/win64/WIN-X86-64.md) · [Apple CMake (macOS / iOS)](vm/docs/architecture/common/APPLE-CMAKE.md) · [macOS ARM64](vm/docs/architecture/arm64/MACOS-ARM64-RELEASE.md) · [macOS x86-64](vm/docs/architecture/x86/macos/MACOS-X86-64.md) · [Android NDK](vm/docs/architecture/common/ANDROID-NDK.md) · [WebAssembly (`WASM32_TURBO`)](vm/docs/architecture/wasm/WASM32-TURBO.md) |
| **Architecture & Internals** | [Documentation Index](vm/docs/architecture/common/README.md) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.md) · [Hybrid GC & Memory](vm/docs/architecture/common/HYBRID-GC.md) · [ABI & Baseline JIT](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.md) · [Directory Layout](vm/docs/architecture/common/DIRECTORY-LAYOUT.md) |
| **Quality & Benchmarks** | [Benchmarks (`turbo.11`)](vm/docs/benchmarks/turbo.11/BENCHMARK-turbo.11.md) · [Audit Summary](vm/docs/benchmarks/turbo.11/AUDIT-SUMMARY-turbo.11.md) · [Product Baseline](vm/docs/architecture/common/PRODUCT-BASELINE.md) · [Optimization Fuzzing](vm/docs/architecture/common/OPTIMIZATION-TESTS.md) · [Formatting & Contracts](vm/docs/architecture/common/FORMAT.md) · [Engineering Policy](vm/AGENTS.md) |

---

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
