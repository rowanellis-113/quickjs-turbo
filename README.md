<div align="center">

# ⚡ QuickJS-Turbo

**`V8 --jitless` speed in a QuickJS-sized binary.**<br>
Zero JIT · `0 RWX` · 100% `quickjs.h` drop-in on [QuickJS-NG](https://github.com/quickjs-ng/quickjs) `0.17.0`

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.8)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

[Interactive Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [Quick Start](#quick-start) · [Release Guide](docs/docs/quickjs-turbo.md) · [Prebuilt SDKs (`v0.17.0-turbo.8`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.8)

</div>

---

## Benchmarks

Same-host Linux x86-64 comparison (**v0.17.0-turbo.8**, Ryzen 3 3300X, GCC 13.3):

| Engine | V8-v7<br>score&nbsp;↑ | micro56<br>ns/op&nbsp;↓ | JetStream-17<br>body&nbsp;ms&nbsp;↓ | V8-v7&nbsp;RSS<br>peak&nbsp;MiB&nbsp;↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.8) | 2,400.8 | 35.70 | 129.88 | 156.3 |
| `Node v24.13.0 --jitless` | 2,355.9 | 38.44 | 115.77 | 463.0 |
| Bellard QuickJS 2026-06-04 | 1,455.3 | 55.78 | 188.54 | 146.0 |
| QuickJS-NG 0.17.0 | 1,160.8 | 62.66 | 220.13 | 154.6 |

**+1.9% faster than Node `--jitless`** on V8-v7 · **1.08× faster** on micro56 · **3× lower peak RSS** · **−51% to −59% bundle compile heap** vs `turbo.7`.

<details>
<summary>All five measured platforms (Linux x86-64 / ARM64, Windows MSVC / MinGW, macOS x86-64)</summary>

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,400.8 | 35.70 | 129.88 | 156.3 |
| Linux ARM64 (Graviton2) | 1,368.6 | 57.62 | 210.49 | 157.5 |
| Windows x64 MSVC `/MT` | 2,208.0 | 39.53 | 142.97 | 185.7 |
| Windows x64 MinGW | 2,335.5 | 37.26 | 133.28 | 185.9 |
| macOS x86-64 (i5-7360U) | 2,092.9 | 43.56 | 152.85 | 173.3 |

</details>

[Full turbo.8 report & hashes](vm/docs/benchmarks/turbo.8/BENCHMARK-turbo.8.md) · [Audit summary (5,203/5,203 CTest)](vm/docs/benchmarks/turbo.8/AUDIT-SUMMARY-turbo.8.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## Highlights

- **Zero JIT, `0 RWX`** — Ahead-of-time native assembly VMs with full DWARF CFI, Win64 SEH, and CET-IBT support.
- **100% `quickjs.h` Drop-In** — Unmodified QuickJS-NG `0.17.0` C API; optional `quickjs-turbo.h` for density & slab purging.
- **Lean Memory** — On Linux x86-64, V8-v7 peak RSS was 156.3 MiB versus 463.0 MiB for Node `--jitless`. [Apple Silicon RSS and compiler heap measurements](vm/docs/benchmarks/turbo.8/macos-arm64-memory.md).
- **Cross-Platform** — Native backends on Linux x86-64/ARM64, Windows x64 (MSVC/MinGW), and macOS x86-64/ARM64; portable C fallback elsewhere.

## Quick Start

Download prebuilt SDKs (`libqjs`, `qjs`, `qjsc`) from **[v0.17.0-turbo.8 Release](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.8)**, or build from source (CMake `3.20+`, Ninja, Python `3.9+`):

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

# macOS ARM64 native build (Python 3.10+)
cmake -S vm -B build/macos-arm64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DQJS_FRAME_BACKEND=MACOS_ARM64
cmake --build build/macos-arm64 --parallel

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

## Platforms

| Platform | Backend | Toolchains |
| --- | --- | --- |
| Linux x86-64 | `LINUX_X86_64` | GCC 13/14+ (`glibc` / `musl`) |
| Linux ARM64 | `LINUX_AARCH64` | GCC 13/14+ (`glibc` / `musl`) |
| Windows x64 | `WIN_X86_64` | MSVC (`/MT` / `/MD`), `clang-cl`, MinGW GCC 13+ |
| macOS x86-64 | `MACOS_X86_64` | Apple Clang 15+ |
| macOS ARM64 | `MACOS_ARM64` | Apple Clang |
| Sanitizers and standalone fuzzing | `PORTABLE` | Clang / GCC / MSVC |

On Apple Silicon, `AUTO` selects `MACOS_ARM64` for compatible builds. [macOS ARM64 build and migration notes](vm/docs/architecture/arm64/MACOS-ARM64-RELEASE.txt).

## Chrome DevTools Inspector

Off by default. Build with `-DQJS_DEBUGGER=ON`, run `qjs --inspect-brk app.js`, and attach Chrome DevTools ([guide](vm/docs/architecture/common/CDP-DEBUGGING.md)).

![Chrome DevTools Inspector](vm/docs/architecture/common/assets/cdp-inspector.gif)

---

> [!TIP]
> Need an AI or untrusted-code JS sandbox with OS isolation, quotas, and `fetch()`? See **[Capsid](https://github.com/rowanellis-113/capsid)** — built on QuickJS-Turbo.

**Docs**: [Release Guide](docs/docs/quickjs-turbo.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.txt) · [Architecture Index](vm/docs/architecture/common/README.txt) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.txt) · [Policy](vm/AGENTS.md)

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
