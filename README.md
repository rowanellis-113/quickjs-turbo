# ⚡ QuickJS-Turbo

[![CI](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/ci.yml)
[![Test262](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml/badge.svg)](https://github.com/rowanellis-113/quickjs-turbo/actions/workflows/test262.yml)
[![Release](https://img.shields.io/github/v/release/rowanellis-113/quickjs-turbo?include_prereleases&label=release)](https://github.com/rowanellis-113/quickjs-turbo/releases)
[![Benchmarks](https://img.shields.io/badge/benchmarks-perf--site-f59e0b)](https://rowanellis-113.github.io/quickjs-turbo/)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

**`V8 --jitless` speed in a QuickJS-sized binary.** Zero JIT · `0 RWX` · 100% `quickjs.h` drop-in on [QuickJS-NG](https://github.com/quickjs-ng/quickjs) `0.17.0`.

## Benchmarks

**v0.17.0-turbo.6 · Linux x86-64** · AMD Ryzen 3 3300X, CPU 2, fresh processes in alternating forward and reverse order.

On V8-v7, turbo.6 reached **97.6% of Node v24.13.0 --jitless** and **1.69× Bellard QuickJS 2026-06-04**. Turbo completed **6/17** JetStream workloads faster than Node and **16/17** faster than Bellard. Median JetStream peak RSS was **10.1 MiB** for Turbo and **80.0 MiB** for Node.

| Engine | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8-v7 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| QuickJS-Turbo (turbo.6) | 2,342.2 | 39.51 | 132.09 | 156.7 |
| `Node v24.13.0 --jitless` | 2,400.5 | 37.90 | 115.74 | 462.5 |
| Bellard QuickJS 2026-06-04 | 1,384.0 | 60.03 | 196.59 | 146.0 |
| QuickJS-NG 0.17.0 | 1,169.7 | 62.59 | 219.20 | 154.5 |

[turbo.6 benchmark details by workload, including density mode and binary hashes](vm/docs/architecture/x86/linux/BENCHMARK-turbo.6.md)

[Interactive charts and all eight V8-v7 subtests](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

### Multi-platform benchmarks

Each row links to the measured release on that platform. V8-v7 ratios use reference engines measured on the same machine.

| Platform | Measured release | V8-v7 score ↑ | vs NG / Bellard | % of Node `--jitless` | micro56 ns/op ↓ | JetStream-17 body ms ↓ |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: |
| Linux x86-64 | [turbo.6](vm/docs/architecture/x86/linux/BENCHMARK-turbo.6.md) | 2,342.2 | 2.00× / 1.69× | 97.6% | 39.51 | 132.09 |
| Windows x86-64 · MinGW | [turbo.4](vm/docs/architecture/x86/win64/WIN-X86-64.txt) | 2,298.9 | 2.22× / 1.61× | — | 39.76 | 135.72 |
| Windows x86-64 · MSVC `/MT` | [turbo.4](vm/docs/architecture/x86/win64/WIN-X86-64.txt) | 2,178.0 | 2.50× / 1.53× | — | 41.79 | 145.20 |
| Linux ARM64 · Graviton2 | [turbo.4](vm/docs/architecture/arm64/LINUX-AARCH64-HARDWARE.txt) | 1,320.5 | 1.86× / 1.57× | 95.5% | 66.16 | 220.48 |
| macOS x86-64 · Intel | [turbo.5](vm/docs/architecture/x86/macos/MACOS-X86-64.txt) | 2,054.5 | 1.96× / 1.69× | 92.9% | 45.49 | 152.40 |

NG is stock QuickJS-NG 0.17.0. Bellard is QuickJS 2026-06-04. The Linux runs used Node v24.13.0 and macOS used v26.4.0. On ARM64, the separate paired run scored 1,313.85 for Turbo and 1,375.09 for Node. The Windows runs compared Turbo with NG and Bellard.

---

## Why QuickJS-Turbo?

- **Zero JIT & `0 RWX` by Design** — Ahead-of-time assembly VMs with DWARF CFI, Win64 SEH unwind, and Linux CET-IBT landing pads.
- **Native Register VM, CVM & Property ICs** — Register-pinned dispatch (`x86-64`, `Win64`, `ARM64`), zero-spill native coroutine executors, Tier-5 VA constructors, fused loops, and adaptive Property ICs.
- **Fast Builtins & Deterministic Hybrid GC** — Zero-JIT RegExp, 256-bit BigInt, fast JSON/dtoa/atod, and generational partial cycle GC.
- **100% `quickjs.h` Drop-In ABI** — Unmodified QuickJS-NG `0.17.0` (`BC_VERSION 29` / `txiki.js v26.11.0`), with optional `quickjs-turbo.h` density & slab-purge APIs (`JS_PurgePropertyIC`).
- **Chrome DevTools Inspector** — Set breakpoints, record CPU profiles, and stream heap snapshots. The inspector is off by default. Build with `-DQJS_DEBUGGER=ON`, then run `qjs --inspect-brk script.js` and attach Chrome DevTools.

---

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
<summary>Supported targets, static CRT (/MT) &amp; Python-free pregen builds</summary>

| Platform | Backend | Toolchains | Notes |
| :--- | :--- | :--- | :--- |
| **Linux `x86-64`** | `LINUX_X86_64` | GCC 13/14+ (`glibc` / `musl`) | Native ELF VM + CVM, Tier-5 constructors, PIE + CFI + CET `endbr64` |
| **Windows `x86-64`** | `WIN_X86_64` | MSVC / `clang-cl` / MinGW | Unified ASM VM + CVM, native PE TLS (MinGW), SEH unwind, `/MT` `KERNEL32`-only |
| **Linux `ARM64`** | `LINUX_AARCH64` | GCC 13/14+ (`glibc` / `musl`) | Native ELF VM (`161` ops) + zero-spill CVM + Tier-5 constructors |
| **macOS `x86-64`** | `MACOS_X86_64` | Apple Clang 15+ | Native Mach-O ASM VM + CVM, PIE + full DWARF CFI + Clang spill tuning |
| **macOS `ARM64` & Sanitizers** | `PORTABLE` | Clang / GCC / MSVC | `AUTO` fallback + ASan/UBSan/TSan/MSan/Fuzz *(ARM64 SDK cross-compiled on CI; native Apple Silicon runtime tests pending)* |

- **Windows static CRT (`/MT`, `KERNEL32.dll` only)**: add `-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`.
- **Offline / Python-free builds**: export once with `python3 vm/tools/common/export-pregen.py --source vm --build <build-dir> --output <pregen-dir>`, then configure downstream with `-DQJS_USE_PREGEN_ASM=ON -DQJS_PREGEN_DIR=<pregen-dir>`.

</details>

---

> [!TIP]
> **Building an AI sandbox or plugin runtime?** QuickJS-Turbo is a raw C engine (`quickjs.h`). If you need OS process isolation, CPU/memory quotas, egress control, and Web-standard ESM + `fetch()` out of the box, use **[Capsid](https://github.com/rowanellis-113/capsid)** (*[Docs →](https://rowanellis-113.github.io/capsid/)*) — built on QuickJS-Turbo.

---

## Documentation

All optimizations live inside [`vm/`](vm/), keeping upstream QuickJS-NG `0.17.0` byte-for-byte pristine at repo root.

- **Guides & Architecture**: [Docs Index](vm/docs/architecture/common/README.txt) · [Build & Embedding](vm/docs/architecture/common/BUILDING.txt) · [Optimizations](vm/docs/architecture/common/OPTIMIZATIONS.txt) · [Hybrid GC](vm/docs/architecture/common/HYBRID-GC.txt) · [ABI Contract & Proposed Opt-In Baseline JIT](vm/docs/architecture/common/ABI-AND-BASELINE-JIT.txt)
- **Benchmarks**: [Current Linux x86-64 results](vm/docs/architecture/x86/linux/BENCHMARK-turbo.6.md)
- **Policy**: [Measurement & Contribution Rules](vm/AGENTS.md)

## License

MIT — see [`LICENSE`](LICENSE) and [`vm/THIRD_PARTY_NOTICES.txt`](vm/THIRD_PARTY_NOTICES.txt). Built on **Fabrice Bellard**, **Charlie Gordon**, and **[QuickJS-NG](https://github.com/quickjs-ng/quickjs)**.
