---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.17.0-turbo.12

Native assembly register VMs (no JIT required, `0 RWX` by default) for Linux (`x86-64`, `ARM64`), Android (`arm64-v8a`), Windows (`x64`), macOS (`x86-64`, `ARM64`), and WebAssembly (`WASM32_TURBO`), with automatic `PORTABLE` C fallback. Built on unmodified QuickJS-NG `0.17.0` (`7b5f588e0f`).

[Release SDKs (`v0.17.0-turbo.12`)](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.12) · [Release Notes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/releases/v0.17.0-turbo.12.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/)

## Quick Start

```sh
# Multi-arch Docker image (linux/amd64 & linux/arm64, built-in Chrome DevTools)
docker run --rm -v "${PWD}:/work" ghcr.io/rowanellis-113/quickjs-turbo app.js

# Build from source (CMake 3.20+, Ninja; exports quickjs-turbo::qjs)
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo --parallel
```

[Building](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/BUILDING.md) · [Apple CMake](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/APPLE-CMAKE.md) · [Android NDK](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [WASM32](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [CDP Inspector](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/CDP-DEBUGGING.md) · [Docs Index](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/README.md)

## What's New in `v0.17.0-turbo.12`

- **Prototype `length` Getter Cache & Plain-Object Indexed Get (#21)**: Per-runtime 64-entry prototype `length` getter cache (`#private`, field, constant `int32`), inline non-exotic `JS_CLASS_OBJECT` `OP_get_array_el` / `OP_get_array_el2`, and `js_try_fast_borrowed_leaf` alignment across all 8 platforms — lifting Apple M1 V8-v7 to **3,454.5** (`+1.45%`) and JetStream-17 to **79.43 ms** (`−1.48%`, beating Node `--jitless`), and Intel macOS x86-64 V8-v7 to **2,093.3** (`+0.51%`, `density` **2,104.3**, `95.2%` of Node `--jitless`), micro56 to **44.28 ns/op** (`−0.65%`), and JetStream-17 to **148.54 ms** (`−0.76%`).
- **CDP Server Security & Quality Audit Closures (#23)**: Hardened HTTP/WebSocket server security in `cdp-server.c`, fixed property shadowing and `INT_MAX` bounds in `cdp-remote-object.c` / `cdp-protocol.c`, tightened exception hygiene, and expanded `test_cdp_protocol.c`.
- **Architecture Overview (#22)**: Added the end-to-end "How it works" overview to `README.md`.

## Performance (`v0.17.0-turbo.12` / `turbo.11` Cohort)

| Platform | V8-v7 ↑ | micro56 ns/op ↓ | JetStream-17 ms ↓ | V8 Peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 (`6508eeea`) | 2,425.6 | 35.25 | 124.74 | 172.0 |
| Linux ARM64 (`6508eeea`) | 1,359.0 | 55.23 | 206.54 | 171.7 |
| Android `arm64-v8a` *(`6508eeea`, NDK r27c, no Node)* | 1,322.6 | 50.45 | 224.87 | 173.2 |
| Windows x64 MSVC `/MT` (`6508eeea`) | 2,253.0 | 38.29 | 132.83 | 204.6 |
| Windows x64 MinGW (`6508eeea`) | 2,336.6 | 36.57 | 127.10 | 205.3 |
| macOS x86-64 (i5-7360U, `fac9250c`, `turbo.12`) | 2,093.3 | 44.28 | 148.54 | 188.8 |
| macOS ARM64 (Apple M1, `fac9250c`, `turbo.12`) | 3,454.5 | 21.38 | 79.43 | 163.3 |
| WebAssembly `wasm32` *(`6508eeea`, Node v24 WASI)* | 1,298.0 | 8,341.4 *(total)* | 158.30 *(JS-11)* | 95.2 *(linear)* |

Measured Dec 9–11, 2026 on pinned CPUs: JetStream-17 drops **−0.47% to −3.58%** across all 5 `turbo.10`-paired hosts, Apple M1 (`turbo.12`, `fac9250c`) hits **109.0%** of Node `--jitless` on V8-v7 and **79.43 ms** on JetStream-17 (**100.05%** of Node), Intel macOS (`turbo.12`, `fac9250c`) reaches **2,093.3** on V8-v7 (**95.2%** of Node) and **148.54 ms** on JetStream-17 (**−0.76%** vs `turbo.11`), and Real-World 100 npm reaches **31.34 ms** native (**1.40×** NG, 100/100 verified).

[Full Report & Hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.11/BENCHMARK-turbo.11.md) · [Audit Summary](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.11/AUDIT-SUMMARY-turbo.11.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## WebAssembly (`WASM32_TURBO`)

Dedicated Hot-Core Split-Loop Wasm interpreter (`0 $__stack_pointer`, 256 KiB arena, `wasi-sdk-34`, `6508eeea`):

| Engine | V8-v7 (Node/WT) ↑ | JS-11 ms (Node/WT) ↓ | `-Oz`+gz ↓ | Linear Peak (V8/JSON) ↓ |
| --- | ---: | ---: | ---: | ---: |
| **WASM32_TURBO** | **1,298.0 / 1,073.0** | **158.30 / 177.23** | **513.0 KiB** | **95.25 / 70.88 MiB** |
| PORTABLE | 1,197.0 / 951.0 | 165.81 / 192.37 | 499.2 KiB | 95.00 / 70.62 MiB |
| Bellard 260604 | 940.0 / 802.0 | 214.03 / 244.05 | 316.9 KiB\* | 127.81 / 67.88 MiB |
| QuickJS-NG 0.17 | 935.0 / 764.0 | 229.22 / 259.49 | 381.8 KiB | 94.81 / 80.00 MiB |

- **Speed**: **1.39×–1.46×** vs NG · **1.34×–1.38×** vs Bellard · **1.08×–1.13×** vs `PORTABLE`
- **Footprint**: **`+13.7 KiB` (`+2.8%`)** `-Oz`+gz · **`+4` pages (`+0.25 MiB`)** linear peak vs `PORTABLE`
- **Downgrade**: `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DQJS_WASM_TAILCALL=0` (C macro) → `PORTABLE` (`*` minimal runner)

[Architecture Guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [WASI Report & Hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.11/wasm32-wasi.md) · [Interactive Charts](https://rowanellis-113.github.io/quickjs-turbo/#wasm)
