---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.17.0-turbo.13

Native assembly register VMs (no JIT required, `0 RWX` by default) for Linux (`x86-64`, `ARM64`), Android (`arm64-v8a`), Windows (`x64`), macOS (`x86-64`, `ARM64`), and WebAssembly (`WASM32_TURBO`), with automatic `PORTABLE` C fallback. Built on unmodified QuickJS-NG `0.17.0` (`7b5f588e0f`).

[Release SDKs (`v0.17.0-turbo.13`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.13) · [Release Notes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.17.0-turbo.13.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/)

## Quick Start

```sh
# Multi-arch Docker image (linux/amd64 & linux/arm64, built-in Chrome DevTools)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js

# Build from source (CMake 3.20+, Ninja; exports quickjs-turbo::qjs)
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo --parallel
```

[Building](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/BUILDING.md) · [Apple CMake](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/APPLE-CMAKE.md) · [Android NDK](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [WASM32](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [CDP Inspector](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md) · [Docs Index](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/README.md)

## What's New in `v0.17.0-turbo.13`

- **Dual-Delimiter Greedy RegExp & Borrowed Property Null/Branch Fusion (#25)**: Contributed by **@wangcch** and aligned across all 8 targets (`ARM64`, `x86-64`, `WASM32_TURBO`) to speed up narrow RegExp two-delimiter greedy scans and eliminate redundant null checks on borrowed property reads.
- **O(1) IC Invalidation/Eviction, Cold Slab Gating & Compiler/GC Scaling (#26)**: Eliminated quadratic global binding-cell invalidation and prototype-free IC eviction scans, gated cold binding/eval slabs, added minor-GC escalation backoff, and switched TDZ leader planning to binary search.
- **Cold-Root Straightline Bypass, Small-Heap GC Skip & `js_array_find` Fix (#27, #29)**: Fixed `js_array_find` mid-loop interrupt double-free, added `FRAME_ROOT_SL_BIT` direct tail-call bypass across all 6 native backends for zero-loop C→JS reactive closures/getters/helpers, skipped wasted minor-GC probes below 1 MiB old-gen, guarded debugger interrupts in borrowed leaves, and integrated the `nsh_jscall` microbenchmark.
- **2026-12-12 Audit Closures & `QJS_DEBUGGER=OFF` CLI Guidance (#28)**: Hardened `QJS_DebugSetFrameVar` global-scope exception/re-entry isolation, eliminated `cdp_json_get_i64` float-cast UB, guarded heap-snapshot table growth overflows, preserved JSON `-0`, added friendly `-DQJS_DEBUGGER=ON` CLI hints on `QJS_DEBUGGER=OFF` builds, and synced `BUILDING.md` audit checks.

## Performance (`v0.17.0-turbo.12` · `fac9250c`, All 8 Platforms)

| Platform | V8-v7 ↑ | micro56 ns/op ↓ | JetStream-17 ms ↓ | V8 Peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`fac9250c`) | 2,388.2 | 35.35 | 126.41 | 172.1 |
| Linux ARM64 (`fac9250c`) | 1,354.6 | 55.61 | 207.65 | 171.7 |
| Android `arm64-v8a` *(`fac9250c`, NDK r27c, no Node)* | 1,327.4 | 49.92 | 221.07 | 173.3 |
| Windows x64 MSVC `/MT` (`fac9250c`) | 2,245.0 | 38.26 | 133.34 | 204.7 |
| Windows x64 MinGW (`fac9250c`) | 2,395.7 | 35.65 | 123.83 | 205.5 |
| macOS x86-64 (i5-7360U, `d5c5e44f`, `turbo.13`) | 2,106.5 | 44.44 | 146.72 | 185.6 |
| macOS ARM64 (Apple M1, `4f390cbd`, `turbo.13`) | 3,468.0 | 21.40 | 78.46 | 163.3 |
| WebAssembly `wasm32` *(`fac9250c`, Node v24 WASI)* | 1,279.0 | 8,476.0 *(total)* | 162.30 *(JS-11)* | 95.2 *(linear)* |

Measured Dec 11–12, 2026 on pinned CPUs: on `v0.17.0-turbo.13`, Apple M1 (`4f390cbd`) lifts V8-v7 to **3,468.0** (**109.3%** of Node `--jitless`, `RegExp` **+1.63%**), holds micro56 at **21.40 ns/op** (**1.42×** Node), cuts JetStream-17 to **78.46 ms** (**−1.22%** vs `turbo.12`, **100.99%** of Node [8/17], `typescript-octane` **−5.26%**), and trims `nsh_jscall` reactive callbacks **−28.8% to −41.0%** vs `QJS_DISABLE_STRAIGHTLINE_FILTER=1`; Intel macOS x86-64 (`d5c5e44f`) lifts V8-v7 to **2,106.5** (**95.9%** of Node `--jitless`, **2.05×** NG), cuts JetStream-17 to **146.72 ms** (**−1.01%** vs `turbo.12`, **5/17** faster than Node, `pdfjs` **−6.8%**, `typescript-octane` **−4.0%**), and trims `nsh_jscall` reactive callbacks **−13.7% to −20.7%** vs `NO_SL_FILTER` (**−15.1%** vs `turbo.12`, **1.51×** NG); across the `v0.17.0-turbo.12` (`fac9250c`) cohort, Windows MinGW V8-v7 climbs to **2,395.7** (**100.1%** of Node), Linux x86-64 hits **2,388.2** (**101.1%** of Node), and Real-World 100 npm reaches **31.57 ms** native (**1.41×** NG, 100/100 verified).

[Full Report & Hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.12/BENCHMARK-turbo.12.md) · [Audit Summary](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.12/AUDIT-SUMMARY-turbo.12.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## WebAssembly (`WASM32_TURBO`)

Dedicated Hot-Core Split-Loop Wasm interpreter (`0 $__stack_pointer`, 256 KiB arena, `wasi-sdk-34`, `fac9250c`):

| Engine | V8-v7 (Node/WT) ↑ | JS-11 ms (Node/WT) ↓ | `-Oz`+gz ↓ | Linear Peak (V8/JSON) ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,279.0 / 1,042.0** | **162.30 / 180.87** | **513.5 KiB** | **95.25 / 70.88 MiB** |
| PORTABLE | 1,200.0 / 930.0 | 171.52 / 194.93 | 499.4 KiB | 95.00 / 70.62 MiB |
| Bellard 260604 | 923.0 / 796.0 | 217.32 / 247.25 | 316.9 KiB\* | 127.88 / 67.88 MiB |
| QuickJS-NG 0.17 | 924.0 / 755.0 | 232.03 / 261.27 | 381.8 KiB | 94.81 / 80.00 MiB |

- **Speed**: **1.38×–1.44×** vs NG · **1.31×–1.39×** vs Bellard · **1.06×–1.12×** vs `PORTABLE`
- **Footprint**: **`+14.1 KiB` (`+2.8%`)** `-Oz`+gz · **`+4` pages (`+0.25 MiB`)** linear peak vs `PORTABLE`
- **Downgrade**: `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DQJS_WASM_TAILCALL=0` (C macro) → `PORTABLE` (`*` minimal runner)

[Architecture Guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI Report & Hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.12/wasm32-wasi.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/#wasm)
