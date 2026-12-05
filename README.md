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

[Interactive Benchmarks](https://rowanellis-113.github.io/quickjs-turbo/#platforms) · [Quick Start](#quick-start) · [Release Guide](docs/docs/quickjs-turbo.md) · [Prebuilt SDKs (`v0.17.0-turbo.9`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.9)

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

**+0.7% vs Node `--jitless`** on V8-v7 · **1.07× faster** on micro56 · **3.2% faster JetStream-17** vs `turbo.8` (**7/17** faster than Node `--jitless`) · **−45.8% to −54.0% bundle compile heap** vs QuickJS-NG 0.17.0 · **+35% to +61% Web Framework Orders QPS** & **10×–15× faster mixed-Date JSON** vs `turbo.8`.

<details>
<summary>All five measured platforms (Linux x86-64 / ARM64, Windows MSVC / MinGW, macOS x86-64)</summary>

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,376.5 | 36.08 | 127.30 | 171.8 |
| Linux ARM64 | 1,364.4 | 57.35 | 204.57 | 172.5 |
| Windows x64 MSVC | 2,208.7 | 38.72 | 137.31 | 204.5 |
| Windows x64 MinGW | 2,342.6 | 36.75 | 127.07 | 204.6 |
| macOS x86-64 (i5-7360U, t.8 baseline) | 2,092.9 | 43.56 | 152.85 | 173.3 |

</details>

### Whole-Bundle Compile Memory (Linux x86-64)

Post-compile heap (`new Function(src)` + `std.gc()`, Ryzen 3 3300X, CPU 2, 4 alternating blocks; [raw measurements](vm/docs/benchmarks/turbo.9/compiler-memory-bundles.json)):

| Bundle | Source | `turbo.9` Heap ↓ | QuickJS-NG 0.17.0 Heap | Bellard 2026-06-04 Heap | RssAnon (t.9 / NG / Bellard) | Compile ms (t.9 / NG / Bellard) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `acorn.bundle.js` | 252.5 KiB | **766,840 B** (−45.8% NG / −50.4% Bellard) | 1,414,400 B | 1,545,920 B | 1,500 / 2,256 / 2,178 KiB | 18.8 / 19.8 / 22.2 |
| `prettier.bundle.js` | 597.3 KiB | **2,568,544 B** (−49.2% NG / −53.6% Bellard) | 5,052,696 B | 5,537,056 B | 4,220 / 7,768 / 8,280 KiB | 78.0 / 76.5 / 84.8 |
| `typescript-compiler.js` | 1,228.6 KiB | **2,726,872 B** (−54.0% NG / −56.4% Bellard) | 5,932,392 B | 6,259,424 B | 3,992 / 8,160 / 9,228 KiB | 54.2 / 59.3 / 67.5 |

[Full turbo.9 report & hashes](vm/docs/benchmarks/turbo.9/BENCHMARK-turbo.9.md) · [Audit summary (21/21 CI + Test262)](vm/docs/benchmarks/turbo.9/AUDIT-SUMMARY-turbo.9.md) · [Interactive charts ↗](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## Highlights

- **Zero JIT, `0 RWX`** — Ahead-of-time native assembly VMs with full DWARF CFI, Win64 SEH, and CET-IBT support.
- **100% `quickjs.h` Drop-In** — Unmodified QuickJS-NG `0.17.0` C API; optional `quickjs-turbo.h` for density & slab purging.
- **Lean Memory** — Shared source slabs with atomic GC shrink and hybrid RC/cycle GC keep memory ~3× below Node.
- **Cross-Platform** — Native backends on Linux x86-64/ARM64, Windows x64 (MSVC/MinGW), and Intel macOS; portable C fallback elsewhere.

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
| macOS ARM64 & Sanitizers | `PORTABLE` | Clang / GCC / MSVC (`AUTO` fallback) |

## Chrome DevTools Inspector

Off by default. Build with `-DQJS_DEBUGGER=ON`, run `qjs --inspect-brk app.js`, and attach Chrome DevTools ([guide](vm/docs/architecture/common/CDP-DEBUGGING.md)).

![Chrome DevTools Inspector](vm/docs/architecture/common/assets/cdp-inspector.gif)

---

> [!TIP]
> Need an AI or untrusted-code JS sandbox with OS isolation, quotas, and `fetch()`? See **[Capsid](https://github.com/rowanellis-113/capsid)** — built on QuickJS-Turbo.

**Docs**: [Release Guide](docs/docs/quickjs-turbo.md) · [Build & Embed](vm/docs/architecture/common/BUILDING.txt) · [Architecture Index](vm/docs/architecture/common/README.txt) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.txt) · [Policy](vm/AGENTS.md)

**License**: MIT ([`LICENSE`](LICENSE), [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt)) — built on Fabrice Bellard, Charlie Gordon, and [QuickJS-NG](https://github.com/quickjs-ng/quickjs).
