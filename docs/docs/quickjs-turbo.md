---
sidebar_position: 2.5
sidebar_label: QuickJS-Turbo
---

# QuickJS-Turbo v0.17.0-turbo.9

QuickJS-Turbo ships native interpreter backends for Linux x86-64, Linux ARM64, Android `arm64-v8a` (`ANDROID_ARM64`), Windows x64, Intel macOS, and WebAssembly `wasm32` (`WASM32_TURBO` for WASI & Emscripten), plus portable C builds for other Android ABIs (`armeabi-v7a`, `x86_64`, `x86`) and Apple Silicon. The public C API uses QuickJS-NG 0.17.0 at revision `7b5f588e0f`. [Release SDKs and checksums](https://github.com/rowanellis-113/quickjs-turbo/releases/tag/v0.17.0-turbo.9)

## Build and embed

Build from the `vm` directory with CMake 3.20 or later. Installed SDKs export the CMake target `quickjs-turbo::qjs`. The Chrome DevTools inspector is optional and defaults to off.

```sh
cmake -S vm -B build/turbo -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/turbo
```

[Build and embedding guide](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.9/vm/docs/architecture/common/BUILDING.txt) · [Android NDK guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/common/ANDROID-NDK.md) · [WASM32_TURBO guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [Inspector guide](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.9/vm/docs/architecture/common/CDP-DEBUGGING.md)

## Runtime and performance changes in turbo.9

- **Cross-platform Web Framework & Modern-JS Fast-Path Parity (Waves F1–F11 + L1–L3)**: shape-cached `JSON.stringify` with direct ISO-8601 `Date` serialization and single-attempt decline (`10.75×–15.11×` faster on mixed-Date payloads vs `turbo.8`, `3.42×–4.32×` faster than Node `--jitless`), native `#private`/brand/`OP_define_field` O(1) `JS_IC_TRANSITION` & 5-byte `OP_fclosure` fast leaves, pure-ASM `charCodeAt` & `Math.imul`, `new Array(n)`/`Map`/`Set`/`Proxy` & bytecode `for..of` fusion, `Reflect.apply` / `BoundFunction` / `Object.create(null)` quota-gated inline slots, template/rope 128 B/256 B pre-growth, and `JS_TAG_STRING_ROPE` prototype property loads across `WIN_X86_64`, `LINUX_X86_64`, `MACOS_X86_64`, and `LINUX_AARCH64`.
- **JetStream-17 & Web Framework gains**: JetStream-17 body time drops **-2.17% to -4.83%** across all five measured cohorts (`127.30 ms` Linux x86-64, `204.57 ms` Graviton2 ARM64, `137.31 ms` Windows MSVC `/MT`, `127.07 ms` Windows MinGW, `151.05 ms` Intel macOS x86-64). Real-world 6-endpoint Web Framework Orders API throughput rises **+35.39%** on Linux x86-64, **+61.33%** on Windows MSVC `/MT`, and **+52.48%** on Windows MinGW vs `turbo.8`.
- **Capsid Stage 1 embedder hardening & inherited memory reductions**: safe `JS_NewArrayBuffer` / embedder API guards alongside `turbo.8`'s shared immutable source slabs (`-51.5%` to `-58.7%` compile heap), `QJS_REALM_ISOLATION=ON` default, and extended RegExp capture encoding.

## Performance

| Platform | V8-v7 score ↑ | micro56 ns/op ↓ | JetStream-17 body ms ↓ | V8 peak MiB ↓ |
| --- | ---: | ---: | ---: | ---: |
| Linux x86-64 | 2,376.5 | 36.08 | 127.30 | 171.8 |
| Linux ARM64 | 1,364.4 | 57.35 | 204.57 | 172.5 |
| Android `arm64-v8a` *(post-`turbo.9` dev `0c9dce8c`, Graviton2 static Bionic, no Node)* | 1,305.8 | 58.98 | 226.40 | 173.1 |
| Windows x64 MSVC | 2,208.7 | 38.72 | 137.31 | 204.5 |
| Windows x64 MinGW | 2,342.6 | 36.75 | 127.07 | 204.6 |
| macOS x86-64 (i5-7360U) | 2,034.8 | 43.68 | 151.05 | 179.6 |
| WebAssembly `wasm32` *(post-`turbo.9` dev `5771403a+wasm32-turbo`, WASI / Node v24 V8 TurboFan; JetStream-11; 505.4 KiB `-Oz`+gz; linear peak)* | 1,342.4 | 8,673.6 *(total)* | 153.71 *(JS-11)* | 94.2 *(linear)* |

The December 5, 2026 measurements compare six configurations on each host (`turbo.9` default and density, `turbo.8`, stock QuickJS-NG `0.17.0`, Bellard QuickJS `2026-06-04`, and Node `24.13.0 --jitless`). On Windows MSVC, stock NG completed 16 of 17 JetStream cases at its default stack limit; the report includes a separate 2 MiB comparison (Turbo 137.49 ms vs NG 286.50 ms). [Per-workload results, methods and binary hashes](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.9/vm/docs/benchmarks/turbo.9/BENCHMARK-turbo.9.md) · [Audit summary](https://github.com/rowanellis-113/quickjs-turbo/blob/v0.17.0-turbo.9/vm/docs/benchmarks/turbo.9/AUDIT-SUMMARY-turbo.9.md) · [Interactive charts](https://rowanellis-113.github.io/quickjs-turbo/#platforms)

## WebAssembly (`WASM32_TURBO`)

`WASM32_TURBO` (`QJS_TURBO_BACKEND_WASM32_TURBO = 7`, post-`turbo.9` dev) is QuickJS-Turbo's dedicated 32-bit WebAssembly interpreter backend for WASI (`wasm32-wasip1`) and Emscripten (`wasm32-emscripten`) targets.

### Architecture & Controls

- **Zero-shadow-stack Hot-Core Split-Loop**: isolates the hottest ~100 opcodes into a register-pinned `qjs_wasm_hot_loop` (`18,714` WAT lines, `0 $__stack_pointer` refs, `158` direct `call` + `1` `call_indirect`) backed by a single `noinline` `qjs_wasm_cold_step()` and `noinline` Property IC miss helpers.
- **256 KiB BSS In-Loop Arena & Zero-Flag V8 TurboFan OSR**: runs ordinary JS→JS calls in linear-memory arena frames (`_Thread_local` under `__wasm_atomics__`) and uses QuickJS's `interrupt_counter` poll to exit/re-enter `qjs_wasm_hot_loop()`, enabling automatic V8 Liftoff → TurboFan tier-up with zero CLI flags.
- **Compile-time downgrade & zero-Python Pregen**: pass `-DQJS_WASM_TAILCALL=OFF` (CMake) or `-DCMAKE_C_FLAGS="-DQJS_WASM_TAILCALL=0"` (C preprocessor, including zero-Python Pregen bundles) to compile out all `WASM32_TURBO` symbols into `PORTABLE` (`QJS_GetTurboInfo()` reports `C_FALLBACK / 0`).

```sh
# WASI Release CLI + libqjs.a (AUTO selects WASM32_TURBO)
cmake -S . -B build/wasi -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DQJS_BUILD_CLI=ON
cmake --build build/wasi --target qjs_exe --parallel

# Emscripten build
emcmake cmake -S . -B build/em -G Ninja -DCMAKE_BUILD_TYPE=Release

# Compile-time downgrade to PORTABLE (CMake or C macro / zero-Python Pregen)
cmake -S . -B build/wasi-portable -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK/share/cmake/wasi-sdk-p1.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DQJS_WASM_TAILCALL=OFF
```

### Dual-Runtime Benchmarks & Footprint

Same-toolchain comparison (`wasi-sdk-34` Clang `23.1.0 -O3 -DNDEBUG`, 1 MiB WASI stack; sizes via `llvm-strip` → `wasm-opt --all-features -Oz` Binaryen 134 → GNU `gzip 1.12 -n -9`; `micro56` reports `tests/microbench.js` total sum in ns):

| Engine | Node v24 V8-v7 ↑ | Wasmtime 48 V8-v7 ↑ | Node / WT JS-11 ms ↓ | Stripped / `-Oz`+gz ↓ | V8-v7 / `json-parse` Linear Peak ↓ |
| --- | ---: | ---: | ---: | ---: | ---: |
| **QuickJS-Turbo `WASM32_TURBO`** | **1,342.4** | **1,080.2** | **153.71 / 176.09** | **1,521.0 / 505.4 KiB** | **94.19 / 54.25 MiB** |
| QuickJS-Turbo `PORTABLE` | 1,193.7 | 924.3 | 161.98 / 194.58 | 1,442.1 / 491.3 KiB | 93.94 / 54.00 MiB |
| Bellard QuickJS `2026-06-04` | 970.5 | 801.1 | 204.20 / 247.72 | 970.5 / 317.0 KiB\* | 127.44 / 58.00 MiB |
| QuickJS-NG `0.17.0` | 936.4 | 744.6 | 227.50 / 260.34 | 1,151.9 / 380.8 KiB | 94.81 / 76.94 MiB |

- **Speed**: **1.43×–1.48×** vs Stock NG 0.17 · **1.33×–1.41×** vs Bellard `2026-06-04` · **1.12×–1.17×** V8-v7 & **1.05×–1.11×** JetStream-11 vs `PORTABLE`.
- **Size & Memory**: **`+14.1 KiB` (`+2.9%`, `+14,443 B`)** `-Oz`+gz and a constant **`+4` Wasm pages (`+0.25 MiB`)** single-thread linear peak delta vs `PORTABLE` (`0.7%–29.5%` lower linear peak than Stock NG on 7/8 workloads; `typescript-octane` is `+10.1%`).

[WASM32_TURBO architecture guide](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/architecture/wasm/WASM32-TURBO.md) · [Full WASI benchmark report](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.9/wasm32-wasi.md) · [Raw JSON receipt](https://github.com/rowanellis-113/quickjs-turbo/blob/main/vm/docs/benchmarks/turbo.9/wasm32-wasi.json) · [Interactive WASM section](https://rowanellis-113.github.io/quickjs-turbo/#wasm)
