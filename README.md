# ⚡ QuickJS-Turbo

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Fuzz CI](https://img.shields.io/github/actions/workflow/status/rowanellis-113/quickjs-turbo/optimization.yml?branch=main&label=fuzz)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/optimization.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

**`V8 --jitless` speed in a QuickJS-sized binary.** Zero JIT · `0 RWX` · 100% `quickjs.h` drop-in on [QuickJS-NG](https://github.com/quickjs-ng/quickjs) `0.17.0`.

## Benchmarks

**v0.17.0-turbo.7 · December 1, 2026**

On Linux x86-64, turbo.7 scored **2,375.2** on V8-v7, **0.63% above Node v24.13.0 --jitless** and **1.64× Bellard QuickJS 2026-06-04**. Node led on JetStream-17 body time (115.78 vs 131.37 ms).

| Engine | V8-v7<br>score&nbsp;↑ | micro56<br>ns/op&nbsp;↓ | JetStream-17<br>body&nbsp;ms&nbsp;↓ | V8-v7&nbsp;RSS<br>peak&nbsp;MiB&nbsp;↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.7) | 2,375.2 | 39.06 | 131.37 | 156.7 |
| `Node v24.13.0 --jitless` | 2,360.3 | 38.25 | 115.78 | 463.5 |
| Bellard QuickJS 2026-06-04 | 1,448.8 | 55.64 | 190.25 | 146.1 |
| QuickJS-NG 0.17.0 | 1,143.8 | 63.12 | 223.19 | 154.6 |

**Default build across platforms**

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,375.2 | 39.06 | 131.37 | 156.7 |
| Linux ARM64 | 1,336.4 | 69.40 | 219.46 | 157.5 |
| Windows x64 · MSVC /MT | 2,166.2 | 43.64 | 146.11 | 185.6 |
| Windows x64 · MinGW | 2,320.2 | 41.54 | 135.58 | 185.9 |

[turbo.7 workload results, density mode and executable hashes](vm/docs/benchmarks/turbo.7/BENCHMARK-turbo.7.md) · [Interactive charts and engine comparisons](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

---

## Why QuickJS-Turbo?

- **Zero JIT & `0 RWX` by Design** — Ahead-of-time assembly VMs with DWARF CFI, Win64 SEH unwind, and Linux CET-IBT landing pads.
- **Native Register VM, CVM & Property ICs** — Register-pinned dispatch (`x86-64`, `Win64`, `ARM64`), zero-spill native coroutine executors, Tier-5 VA constructors, fused loops, and adaptive Property ICs.
- **Fast Builtins & Deterministic Hybrid GC** — Zero-JIT RegExp, 256-bit BigInt, fast JSON/dtoa/atod, and generational partial cycle GC.
- **100% `quickjs.h` Drop-In ABI** — Unmodified QuickJS-NG `0.17.0` C headers and v29 bytecode (txiki.js v26.11.0). RegExp literals with 255–65,535 capture groups require a turbo.7-capable reader. Includes optional `quickjs-turbo.h` density & slab-purge APIs (`JS_PurgePropertyIC`).
- **Chrome DevTools Inspector** — Set breakpoints, record CPU profiles, and stream heap snapshots. The inspector is off by default. Build with `-DQJS_DEBUGGER=ON`, then run `qjs --inspect-brk script.js` and attach Chrome DevTools.

![Chrome DevTools attached to QuickJS-Turbo: a breakpoint in orders.js shows subtotal 100 and tax 20, Watch evaluates their sum to 120, and the Performance and Memory panels show the CPU profile and heap snapshot.](vm/docs/architecture/common/assets/cdp-inspector.gif)

[Try the CDP debugger walkthrough](vm/docs/architecture/common/CDP-DEBUGGING.md)

---

## Multi-platform support

- **Linux x86-64** · `LINUX_X86_64` · GCC 13/14+ (glibc or musl)\
  Native ELF VM and CVM with Tier-5 constructors, PIE, CFI and CET `endbr64`.
- **Windows x86-64** · `WIN_X86_64` · MSVC, clang-cl or MinGW\
  Unified assembly VM and CVM with SEH unwinding. MinGW uses native PE TLS. MSVC `/MT` executables import only `KERNEL32.dll`.
- **Linux ARM64** · `LINUX_AARCH64` · GCC 13/14+ (glibc or musl)\
  Native ELF VM with 161 native opcodes, zero-spill CVM and Tier-5 constructors.
- **macOS x86-64** · `MACOS_X86_64` · Apple Clang 15+\
  Native Mach-O assembly VM and CVM with PIE, full DWARF CFI and Clang spill tuning.
- **macOS ARM64 and sanitizer builds** · `PORTABLE` · Clang, GCC or MSVC\
  `AUTO` selects the C backend for Apple Silicon, sanitizers (ASan, UBSan, TSan and MSan) and fuzzing. CI cross-compiles the ARM64 SDK. Native Apple Silicon runtime validation is pending.

## Quick Start

**Prebuilt SDKs** (`libqjs`, `qjs`, `qjsc` for Linux `x86-64`/`ARM64`, Windows `MSVC`/`MinGW`, macOS): download from **[GitHub Releases](https://github.com/rowanellis-113/quickjs-turbo/releases)**.

### Build from Source

Requires CMake `3.20+`, Ninja, Python `3.9+` *(3.10+ for format tools)*, and GCC `13+` / MSVC / MinGW / Clang.

```sh
# Linux x86-64
bash vm/tools/x86/linux/build/product-linux.sh build/linux out/sdk

# Linux ARM64
bash vm/tools/arm64/build/product-linux-aarch64.sh build/arm64 out/sdk

# macOS x86-64 (native Mach-O VM)
bash vm/tools/x86/macos/build/product-macos.sh build/macos-x86_64 out/sdk

# Windows x86-64 (MSVC / clang-cl / MinGW) or macOS ARM64 (PORTABLE)
cmake -S vm -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build/release --parallel
```

### Embed in CMake & C

```cmake
# Vendor via add_subdirectory(vendor/quickjs-turbo/vm) or find_package(quickjs-turbo CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE quickjs-turbo::qjs)
```

```c
#include "quickjs.h"
#include "quickjs-turbo.h"

QJSTurboOptions opts;
QJS_TurboOptionsInit(&opts);
opts.own_bytecode_tail = QJS_TURBO_OFF; /* PIC-only: zero tail copy overhead */
opts.property_ic_warmup = 16;           /* Lazy IC allocation after 16 hits  */
QJS_SetTurboDefaults(&opts);

JSRuntime *rt = JS_NewRuntime();
/* ... when worker is idle: */
JS_PurgePropertyIC(rt);                 /* Reclaim all Property IC slabs     */
```

<details>
<summary>Windows static CRT (/MT) &amp; Python-free pregen builds</summary>

- **Windows static CRT (`/MT`, `KERNEL32.dll` only)**: add `-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`.
- **Offline / Python-free builds**: export once with `python3 vm/tools/common/export-pregen.py --source vm --build <build-dir> --output <pregen-dir>`, then configure downstream with `-DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=<pregen-dir>`.

</details>

---

> [!TIP]
> **Building an AI sandbox or plugin runtime?** QuickJS-Turbo is a raw C engine (`quickjs.h`). If you need OS process isolation, CPU/memory quotas, egress control, and Web-standard ESM + `fetch()` out of the box, use **[Capsid](https://github.com/rowanellis-113/capsid)** (*[Docs →](https://rowanellis-113.github.io/capsid/)*) — built on QuickJS-Turbo.

---

## Documentation

The engine overlays live under [`vm/`](vm/). The 19 pinned QuickJS-NG `0.17.0` source files at the repository root retain their upstream hashes.

- **Guides & Architecture**: [Release guide](docs/docs/quickjs-turbo.md) · [Docs Index](vm/docs/architecture/common/README.txt) · [Build & Embedding](vm/docs/architecture/common/BUILDING.txt) · [Chrome DevTools & CDP Debugging](vm/docs/architecture/common/CDP-DEBUGGING.md) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.txt) · [Hybrid GC](vm/docs/architecture/common/HYBRID-GC.txt) · [ABI Contract & Proposed Opt-In Baseline JIT](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.txt)
- **Benchmarks**: [Current four-platform results](vm/docs/benchmarks/turbo.7/BENCHMARK-turbo.7.md)
- **Policy**: [Measurement & Contribution Rules](vm/AGENTS.md)

## License

MIT — see [`LICENSE`](LICENSE) and [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt). Built on **Fabrice Bellard**, **Charlie Gordon**, and **[QuickJS-NG](https://github.com/quickjs-ng/quickjs)**.
