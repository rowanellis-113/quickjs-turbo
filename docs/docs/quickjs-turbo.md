---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.18.0-turbo.2

Native assembly register VMs (no JIT required, `0 RWX` by default) for Linux (`x86-64`, `ARM64`), Android (`arm64-v8a`), Windows (`x64`), macOS (`x86-64`, `ARM64`), and WebAssembly (`WASM32_TURBO`), with automatic `PORTABLE` C fallback. Built on unmodified QuickJS-NG `0.18.0` (`d7215b0ad3`).

[Release SDKs (`v0.18.0-turbo.2`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.18.0-turbo.2) · [Release Notes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.18.0-turbo.2.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/)

## Quick Start

```sh
# Multi-arch Docker image (linux/amd64 & linux/arm64, built-in Chrome DevTools)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js

# Build from source (CMake 3.20+, Ninja; exports quickjs-turbo::qjs)
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo --parallel
```

[Building](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/BUILDING.md) · [Apple CMake](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/APPLE-CMAKE.md) · [Android NDK](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [WASM32](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [CDP Inspector](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md) · [Docs Index](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/README.md)

## What's New in `v0.18.0-turbo.2`

- **Hybrid GC Wave G1 (#37)**: 512 KiB / 256 KiB Zeno-safe threshold floors with `JS_SetMemoryLimit` clamping, Property IC prune epoch gating, inline closure/`VAR_REF` walking, and batched cycle teardown (`EarleyBoyer` **+3.83%**, `closure_varref_cycles` **-11.36%**, `small_heap_cyclic_churn` **-14.58%** on Linux x86-64).
- **Opt-in GUI Frame-Budget GC Scheduler · Wave G1.5 (#38)**: Four additive C APIs (`QJS_GCSchedulerConfigInit`, `QJS_SetGCScheduler`, `QJS_SetGCFrameMode`, `QJS_RunGCIdle`) with zero default-OFF overhead; cuts 54k-node UI subtree unmount P50 **377×** (`7,161 → 19 µs`) and 150k-node resident frame P99 **28.2×** (`15,424 → 547 µs`).
- **2026-12-15 Audit Closures & CMake Export Parity (`QJT-1215-01..04`, #39)**: Fixed `QJS_DebugRegexMatch` `lre_get_alloc_count` buffer sizing, added `*ConfigVersion.cmake` and transitive `Threads::Threads` to CMake exports (`quickjs-turbo` & `qjs`), tightened Hybrid GC `(after + 32 KiB, 1.5 * after]` limit clamping and Arena debug-hook deduplication, synced `0.18.0` doc pins, and wired Wave G1/G1.5 into all 6 multi-platform sanitizer CI suites.

### Previous Milestone (`v0.18.0-turbo.1`)

- **Official QuickJS-NG `v0.18.0` Base Alignment (`d7215b0ad3`)**: Aligns pinned upstream headers, `JS_GetVersion()` (`"0.18.0"`), CDP `/json/version` (`quickjs-turbo/0.18.0`), and all 515 source/ABI SHA-256 receipts onto the official QuickJS-NG `v0.18.0` tag with zero VM/opcode/ASM delta.
- **Post-`turbo.13` Audit & CDP Hardening (#32, #33, #34, #35)**: Reclaims lazy `fast_cache_slots` in `JS_PurgePropertyIC`, fixes `QJS_PROPERTY_IC_WARMUP` negative wrap and `property_ic_warmup < -1` validation, adds real-world embedder benchmark documentation, and closes all 2026-12-14 CDP audit findings (side-effect-free `Console.messageAdded` / `Symbol` formatting without phantom `Debugger.paused`, `uint64_t` handle/callFrameId overflow guards, idempotent `Runtime.enable`/`Console.enable` replay isolation, unified `CdpStrBuf` OOM guards, and fail-closed interrupt method parsing).

### Previous Milestone (`v0.17.0-turbo.13`)

- **Dual-Delimiter Greedy RegExp & Borrowed Property Null/Branch Fusion (#25)**: Contributed by **@wangcch** and aligned across all 8 targets (`ARM64`, `x86-64`, `WASM32_TURBO`) to speed up narrow RegExp two-delimiter greedy scans and eliminate redundant null checks on borrowed property reads.
- **O(1) IC Invalidation/Eviction, Cold Slab Gating & Compiler/GC Scaling (#26)**: Eliminated quadratic global binding-cell invalidation and prototype-free IC eviction scans, gated cold binding/eval slabs, added minor-GC escalation backoff, and switched TDZ leader planning to binary search.
- **Cold-Root Straightline Bypass, Small-Heap GC Skip & `js_array_find` Fix (#27, #29)**: Fixed `js_array_find` mid-loop interrupt double-free, added `FRAME_ROOT_SL_BIT` direct tail-call bypass across all 6 native backends for zero-loop C→JS reactive closures/getters/helpers, skipped wasted minor-GC probes below 1 MiB old-gen, guarded debugger interrupts in borrowed leaves, and integrated the `nsh_jscall` microbenchmark.
- **2026-12-12 Audit Closures & `QJS_DEBUGGER=OFF` CLI Guidance (#28)**: Hardened `QJS_DebugSetFrameVar` global-scope exception/re-entry isolation, eliminated `cdp_json_get_i64` float-cast UB, guarded heap-snapshot table growth overflows, preserved JSON `-0`, added friendly `-DQJS_DEBUGGER=ON` CLI hints on `QJS_DEBUGGER=OFF` builds, and synced `BUILDING.md` audit checks.
- **Linux `manylinux_2_28`, `-fPIC` (+ ARM64 PIC TLS) & Standalone `musl` SDKs (#31)**: Upgraded Linux glibc SDKs to `manylinux_2_28` (`GLIBC <= 2.28`), enabled `-fPIC` by default (including PIC/TLSDESC-safe `LINUX_AARCH64` fast-VM TLS storage verified via `.so` `dlopen()` + host TLS canary), and added standalone Alpine `musl` SDK archives for `x86_64` and `aarch64`.

## Performance (`v0.18.0-turbo.1` · `fedd99a0`, All 8 Platforms)

| Platform | V8-v7 ↑ | micro56 ns/op ↓ | JetStream-17 ms ↓ | V8 Peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`fedd99a0`) | 2,414.4 | 35.20 | 124.64 | 172.0 |
| Linux ARM64 (`fedd99a0`) | 1,384.0 | 55.99 | 204.76 | 171.7 |
| Android `arm64-v8a` *(`fedd99a0`, NDK r27c, no Node)* | 1,335.3 | 51.47 | 224.40 | 173.2 |
| Windows x64 MSVC `/MT` (`fedd99a0`) | 2,215.6 | 38.33 | 135.15 | 204.6 |
| Windows x64 MinGW (`fedd99a0`) | 2,376.9 | 35.69 | 125.88 | 205.3 |
| macOS x86-64 (`fedd99a0`, i5-7360U) | 2,108.4 | 44.57 | 145.65 | 186.1 |
| macOS ARM64 (`f2187e99`, Apple M1) | 3,479.1 | 21.38 | 78.38 | 163.4 |
| WebAssembly `wasm32` *(`fedd99a0`, Node v24 WASI)* | 1,270.0 | 8,440.9 *(total)* | 162.19 *(JS-11)* | 95.2 *(linear)* |

Measured Dec 14, 2026 on pinned CPUs across all **8** freshly measured platforms (`fedd99a0` / `f2187e99` on official QuickJS-NG `0.18.0`): Linux x86-64 V8-v7 reaches **2,414.4** (**103.8%** of Node `--jitless`, **2.09×** NG `0.18.0`) and JetStream-17 **124.64 ms**; Linux ARM64 V8-v7 hits **1,384.0** (**100.6%** of Node) and micro56 **55.99 ns/op**; Windows x64 MinGW reaches **2,376.9** (**100.0%** of Node) and JetStream-17 **125.88 ms**; macOS x86-64 reaches **2,108.4** (**96.0%** of Node, **2.06×** NG `0.18.0`) and JetStream-17 **145.65 ms** (**-0.18%** vs `t.13`, `5/17` faster than Node); macOS ARM64 (Apple M1) reaches **3,479.1** (**109.5%** of Node, **1.89×** NG `0.18.0`), micro56 **21.38 ns/op** (**1.42×** Node), JetStream-17 **78.38 ms** (**101.15%** of Node, `8/17` wins, `7.2×` lower median RSS), and `nsh_jscall` **54.03 ns/call** (**1.22×** NG, reactive callbacks **-29.0% to -41.3%** vs `NO_SL_FILTER`); `WASM32_TURBO` hits **1,270.0 / 1,038.0** (Node v24 / Wasmtime 48, `1.37×` NG); and Real-World 100 npm hits **31.64 ms** native (**1.41×** NG, 100/100 verified).

## WebAssembly (`WASM32_TURBO`)

Dedicated Hot-Core Split-Loop Wasm interpreter (`0 $__stack_pointer`, 256 KiB arena, `wasi-sdk-34`, `fedd99a0`):

| Engine | V8-v7 (Node/WT) ↑ | JS-11 ms (Node/WT) ↓ | `-Oz`+gz ↓ | Linear Peak (V8/JSON) ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,270.0 / 1,038.0** | **162.19 / 182.20** | **515.1 KiB** | **95.25 / 70.88 MiB** |
| PORTABLE | 1,180.0 / 924.0 | 169.91 / 194.78 | 500.3 KiB | 95.00 / 70.62 MiB |
| Bellard 260604 | 922.0 / 795.0 | 218.09 / 245.17 | 316.9 KiB\* | 127.88 / 67.88 MiB |
| QuickJS-NG 0.18 | 927.0 / 758.0 | 231.06 / 259.57 | 381.8 KiB | 94.81 / 80.00 MiB |

- **Speed**: **1.37×–1.42×** vs NG · **1.31×–1.38×** vs Bellard · **1.05×–1.12×** vs `PORTABLE`
- **Footprint**: **`+14.8 KiB` (`+3.0%`)** `-Oz`+gz · **`+4` pages (`+0.25 MiB`)** linear peak vs `PORTABLE`
- **Downgrade**: `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DQJS_WASM_TAILCALL=0` (C macro) → `PORTABLE` (`*` minimal runner)

[Architecture Guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI Report & Hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.1/wasm32-wasi.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/#wasm)
